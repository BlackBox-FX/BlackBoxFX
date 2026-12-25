// Celtic Heroes 6.17: weapons, shields, helmets and other pieces that never bend. The game draws them as bent
// (skinned) meshes although all their corners follow one bone. Here such a piece becomes a plain mesh hanging on that
// bone, at the exact place the mesh itself stores: same corners, material, shadows and movement, no bending work.
// RigidPieces.inc lists the meshes; the place is checked against the mesh and the skeleton before anything is changed.
// Included by WorldFx.cpp after GameRewriteFx.h; "rigid" in rewrites_off (config.txt) turns it off.
#if defined(__arm__) || defined(__aarch64__)

constexpr int kRigid = 1 << 24;
struct RigidMesh { uint32_t name; int32_t corners, poses, bone; V3 place; V4 turn; V3 size; };
constexpr RigidMesh kRigidMeshes[] = {
#include "RigidPieces.inc"
};
struct M4 { float v[16]; };  // UnityEngine.Matrix4x4, column after column
M4 operator*(const M4 &a, const M4 &b) {
    M4 r;
    for (int c = 0; c < 4; c++) for (int i = 0; i < 4; i++) {
        r.v[c * 4 + i] = 0;
        for (int k = 0; k < 4; k++) r.v[c * 4 + i] += a.v[k * 4 + i] * b.v[c * 4 + k];
    }
    return r;
}
struct WaitingPiece { void *handle; double when; int tries; };
struct {
    void *skinned = nullptr, *plain = nullptr, *skinnedType = nullptr, *plainType = nullptr, *filterType = nullptr;
    const void *mesh = nullptr, *setMesh = nullptr, *bones = nullptr, *setBones = nullptr, *filterMesh = nullptr, *material = nullptr, *setMaterial = nullptr;
    const void *setShadows = nullptr, *setReceive = nullptr, *queue = nullptr, *shader = nullptr, *name = nullptr;
    const void *corners = nullptr, *poses = nullptr, *world = nullptr, *add = nullptr, *destroyNow = nullptr;
    const void *layer = nullptr, *component = nullptr;
    void *modifierType = nullptr;  // LayerModifier draws the piece a second time and holds on to its renderer
    int inspection = -1;           // the layer of characters shown in menus
    bool ok = false;
} gRg;
std::vector<WaitingPiece> gRigidWaiting;

void rigidLater(void *piece, double wait, int tries) {
    if (gRg.ok && gRigidWaiting.size() < 4000) gRigidWaiting.push_back({gE.weakHandle(piece, false), nowSec() + wait, tries});
}
bool isRigid(void *piece) {
    void *r = at<void *>(piece, oP.renderer);
    return gRg.ok && living(r) && gA.object_get_class(r) == gRg.plain;
}
bool hangsUnder(void *transform, void *top) {
    for (int i = 0; i < 64 && living(transform); i++) {
        if (at<void *>(transform, gE.cached) == at<void *>(top, gE.cached)) return true;
        transform = gE.parentOf(transform, nullptr);
    }
    return false;
}

template<typename T>
T valueOf(const void *method, void *object, T otherwise) {
    void *box = invoke(method, object);
    return box ? at<T>(box, kObjFirst) : otherwise;
}
const RigidMesh *rigidMesh(void *mesh) {
    void *text = living(mesh) ? invoke(gRg.name, mesh) : nullptr;
    if (!text) return nullptr;
    const std::string s = monoString(text);
    const uint32_t key = (uint32_t) crc32(0, (const Bytef *) s.data(), (uInt) s.size());
    const RigidMesh *end = std::end(kRigidMeshes), *m = std::lower_bound(std::begin(kRigidMeshes), end, key,
                                                                       [](const RigidMesh &a, uint32_t k) { return a.name < k; });
    if (m == end || m->name != key) return nullptr;
    const int corners = valueOf<int32_t>(gRg.corners, mesh, -1);
    for (; m != end && m->name == key; ++m) if (m->corners == corners) return m;
    return nullptr;
}
bool rigidShader(const std::string &s) {  // these only ever place the corners, whatever units the mesh is in
    if (s.find("Wind") != std::string::npos || s.find("SpecialFX") != std::string::npos) return false;
    for (const char *p : {"Legacy Shaders/Diffuse", "Legacy Shaders/Transparent/Cutout/", "Custom/Diffuse Decal Colour", "Custom/Cutout With Blend",
                          "Custom/Transparent/Cutout/Diffuse", "Custom/Transparent-Cutout-Diffuse", "Transparent/Cutout/Diffuse"})
        if (s.compare(0, strlen(p), p) == 0) return true;
    return false;
}
void *addTo(void *object, void *type) {
    void *args[] = {type};
    return invoke(gRg.add, object, args);
}
void setOn(const void *method, void *object, void *value) {
    void *args[] = {value};
    invoke(method, object, args);
}

// 0 = finished with this piece, 1 = ask again later
int makeRigid(void *piece) {
    void *object = at<void *>(piece, oP.object), *old = at<void *>(piece, oP.renderer), *model = at<void *>(piece, oP.model);
    if (at<uint8_t>(piece, oP.noLonger) || !model || !living(object) || !living(old) || gA.object_get_class(old) != gRg.skinned) return 0;
    void *mesh = invoke(gRg.mesh, old), *bones = invoke(gRg.bones, old), *material = invoke(gRg.material, old);
    const RigidMesh *m = rigidMesh(mesh);
    if (!m) return 0;
    if (!living(material) || !bones || m->bone >= at<int32_t>(bones, kArrLength)) return 0;
    void *bone = at<void *>(bones, kArrData + m->bone * sizeof(void *)), *skeleton = at<void *>(model, oP.skeleton);
    if (!living(bone) || !living(skeleton) || !hangsUnder(bone, skeleton)) return 0;
    void *shader = invoke(gRg.shader, material), *shaderName = living(shader) ? invoke(gRg.name, shader) : nullptr;
    if (!shaderName || !rigidShader(monoString(shaderName)) || valueOf<int32_t>(gRg.queue, material, 9999) > 2500) return 0;
    void *modifier[] = {gRg.modifierType};
    if (valueOf<int32_t>(gRg.layer, object, gRg.inspection) == gRg.inspection || living(invoke(gRg.component, object, modifier))) return 0;
    // the engine watches bent pieces to see whether a character is animated: at least one has to stay
    List all(at<void *>(model, oP.components));
    bool another = false;
    for (int i = 0; i < all.size && !another; i++) {
        void *p = all[i], *r = p && p != piece ? at<void *>(p, oP.renderer) : nullptr;
        if (!living(r) || at<uint8_t>(p, oP.noLonger) || at<uint8_t>(p, oP.alwaysHidden) || gA.object_get_class(r) != gRg.skinned) continue;
        another = !rigidMesh(invoke(gRg.mesh, r));
    }
    if (!another) return 1;
    // the place the engine would bend it to, against the place it gets
    void *poses = invoke(gRg.poses, mesh), *boneWorld = invoke(gRg.world, bone);
    if (!poses || !boneWorld || at<int32_t>(poses, kArrLength) != m->poses) return 0;
    const M4 want = at<M4>(boneWorld, kObjFirst) * at<M4>(poses, kArrData + m->bone * sizeof(M4));
    const float *w = want.v;
    const float volume = w[0] * (w[5] * w[10] - w[6] * w[9]) - w[4] * (w[1] * w[10] - w[2] * w[9]) + w[8] * (w[1] * w[6] - w[2] * w[5]);
    if (!(volume > 0)) { return 0; }  // mirrored: the plain mesh would be drawn inside out
    void *t = gE.transformOf(object, nullptr), *parent = gE.parentOf(t, nullptr);
    const V3 place = gE.localPosition(t, nullptr), size = gE.localScale(t, nullptr);
    const V4 turn = gE.localRotation(t, nullptr);
    auto put = [&](void *on, V3 p, V4 r, V3 s) {
        gE.setParent(t, on, nullptr);
        gE.setLocalPosition(t, p, nullptr);
        gE.setLocalRotation(t, r, nullptr);
        gE.setLocalScale(t, s, nullptr);
    };
    put(bone, m->place, m->turn, m->size);
    void *gotBox = invoke(gRg.world, t);
    bool right = gotBox != nullptr;
    if (right) {
        const float *g = at<M4>(gotBox, kObjFirst).v;
        float scale = 0;
        for (int i = 0; i < 12; i++) scale = std::max(scale, std::fabs(w[i]));
        for (int i = 0; i < 12; i++) right = right && std::fabs(g[i] - w[i]) <= scale * 0.002f;
        for (int i = 12; i < 15; i++) right = right && std::fabs(g[i] - w[i]) <= 0.003f;  // 3 mm
    }
    if (!right) { put(parent, place, turn, size); return 0; }

    int32_t shadows = at<uint8_t>(piece, oP.shadows) ? 1 : 0;  // as ModelComponent.CheckModel and set_HasShadows do it
    uint8_t receive = 0;
    void *filter = addTo(object, gRg.filterType);
    if (!living(filter)) { put(parent, place, turn, size); gRg.ok = false; return 0; }
    setOn(gRg.filterMesh, filter, mesh);
    setOn(gRg.destroyNow, nullptr, old);
    void *fresh = addTo(object, gRg.plainType);
    if (!living(fresh)) {  // back to the game's own way
        put(parent, place, turn, size);
        fresh = addTo(object, gRg.skinnedType);
        gRg.ok = false;
        if (living(fresh)) { setOn(gRg.setMesh, fresh, mesh); setOn(gRg.setBones, fresh, bones); }
    }
    if (living(fresh)) {
        setOn(gRg.setMaterial, fresh, material);
        setOn(gRg.setShadows, fresh, &shadows);
        setOn(gRg.setReceive, fresh, &receive);
    }
    setRef(piece, oP.renderer, fresh);
    return 0;
}

void tickRigid() {
    if (!gRg.ok) return;
    const double now = nowSec();
    int done = 0;
    for (size_t i = 0; i < gRigidWaiting.size() && done < 6;) {
        WaitingPiece w = gRigidWaiting[i];
        if (w.when > now) { i++; continue; }
        gRigidWaiting[i] = gRigidWaiting.back();
        gRigidWaiting.pop_back();
        void *piece = gE.handleTarget(w.handle);
        gE.handleFree(w.handle);
        done++;
        if (piece && makeRigid(piece) && w.tries > 0) rigidLater(piece, 1.5, w.tries - 1);
        if (!gRg.ok) return;
    }
}

void hookRigid() {
    if (config().rewritesOff.load() == -1 || !wanted(kRigid) || !gE.ok) return;
    const char *core = "UnityEngine.CoreModule.dll", *ns = "UnityEngine";
    void *obj = findClassIn(core, ns, "Object"), *rr = findClassIn(core, ns, "Renderer"), *f = findClassIn(core, ns, "MeshFilter");
    void *mesh = findClassIn(core, ns, "Mesh"), *t = findClassIn(core, ns, "Transform");
    gRg.skinned = findClassIn(core, ns, "SkinnedMeshRenderer");
    gRg.plain = findClassIn(core, ns, "MeshRenderer");
    bool ok = obj && rr && f && mesh && t && gRg.skinned && gRg.plain && gShareMaterials && oP.ok;  // told about finished pieces by the materials part
    auto need = [&](const void *&m, void *k, const char *name, int params) {
        m = ok ? findMethod(k, name, params) : nullptr;
        if (ok && !m) { ok = false; }
    };
    need(gRg.mesh, gRg.skinned, "get_sharedMesh", 0); need(gRg.setMesh, gRg.skinned, "set_sharedMesh", 1);
    need(gRg.bones, gRg.skinned, "get_bones", 0); need(gRg.setBones, gRg.skinned, "set_bones", 1);
    need(gRg.filterMesh, f, "set_sharedMesh", 1); need(gRg.material, rr, "get_sharedMaterial", 0); need(gRg.setMaterial, rr, "set_sharedMaterial", 1);
    need(gRg.setShadows, rr, "set_shadowCastingMode", 1);
    need(gRg.setReceive, rr, "set_receiveShadows", 1);
    need(gRg.queue, gE.kMaterial, "get_renderQueue", 0); need(gRg.shader, gE.kMaterial, "get_shader", 0); need(gRg.name, obj, "get_name", 0);
    need(gRg.corners, mesh, "get_vertexCount", 0); need(gRg.poses, mesh, "get_bindposes", 0); need(gRg.world, t, "get_localToWorldMatrix", 0);
    if (ok) {
        gRg.add = methodTaking(gE.kGameObject, "AddComponent", {"System.Type"});
        gRg.destroyNow = methodTaking(obj, "DestroyImmediate", {"UnityEngine.Object"});
        gRg.layer = findMethod(gE.kGameObject, "get_layer", 0);
        gRg.component = methodTaking(gE.kGameObject, "GetComponent", {"System.Type"});
        gRg.modifierType = typeOf(findClass("LayerModifier"));
        void *(*newText)(const char *) = nullptr;
        if (void *h = xdl_open("libil2cpp.so", XDL_DEFAULT)) load(h, "il2cpp_string_new", newText);
        void *args[] = {newText ? newText("CharacterInspection") : nullptr};
        void *number = args[0] ? invoke(findMethod(findClassIn(core, ns, "LayerMask"), "NameToLayer", 1), nullptr, args) : nullptr;
        if (number) gRg.inspection = at<int32_t>(number, kObjFirst);
        gRg.skinnedType = typeOf(gRg.skinned);
        gRg.plainType = typeOf(gRg.plain);
        gRg.filterType = typeOf(f);
        ok = gRg.add && gRg.destroyNow && gRg.layer && gRg.component && gRg.modifierType && gRg.inspection > 0 && gRg.skinnedType && gRg.plainType && gRg.filterType;
    }
    gRg.ok = ok;
}

#else
void hookRigid() {}
void tickRigid() {}
#endif
