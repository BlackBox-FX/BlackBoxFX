// Celtic Heroes 6.17: the game's own systems done again with less work and the same result on screen.
// Each part is found by name and left to the game if anything is missing; rewrites_off=models,effects,... in
// config.txt turns parts off (next game launch). Included by WorldFx.cpp; everything runs on the game's main thread.
#if defined(__arm__) || defined(__aarch64__)

struct V2 { float x, y; };
struct V3 { float x, y, z; };
struct V4 { float x, y, z, w; };
inline bool same(const V4 &a, const V4 &b) { return memcmp(&a, &b, sizeof(V4)) == 0; }
struct TouchData { int32_t finger; uint8_t rest[64]; };  // UnityEngine.Touch, 68 bytes
static_assert(sizeof(TouchData) == 68, "Touch");

bool sameCode(void *code, size_t size, uint32_t want, size_t size64, uint32_t want64);  // CpuRewriteFx.h

enum Rewrite { kModels = 1, kEffects = 2, kBones = 4, kLabels = 8, kMaterials = 16, kScenery = 32, kCleanup = 64,
               kTouch = 128, kEntities = 256, kSkills = 512, kCompass = 1024, kWater = 2048, kLoading = 4096 };
bool wanted(int part) { return !(config().rewritesOff.load() & part); }

// ---- engine calls, straight to the engine's own functions
struct Engine {
    size_t cached = 0;  // Object.m_CachedPtr: 0 = destroyed
    void *(*transformOf)(void *, const void *) = nullptr;      // GameObject.transform
    void *(*componentTransform)(void *, const void *) = nullptr;
    V3 (*position)(void *, const void *) = nullptr;
    V4 (*rotation)(void *, const void *) = nullptr;
    V3 (*localPosition)(void *, const void *) = nullptr;
    void (*setLocalPosition)(void *, V3, const void *) = nullptr;
    V4 (*localRotation)(void *, const void *) = nullptr;
    void (*setLocalRotation)(void *, V4, const void *) = nullptr;
    V3 (*localScale)(void *, const void *) = nullptr;
    void (*setLocalScale)(void *, V3, const void *) = nullptr;
    V3 (*localEuler)(void *, const void *) = nullptr;
    void (*setLocalEuler)(void *, V3, const void *) = nullptr;
    void (*setParent)(void *, void *, const void *) = nullptr;
    void *(*parentOf)(void *, const void *) = nullptr;
    void (*setActive)(void *, bool, const void *) = nullptr;
    bool (*activeInHierarchy)(void *, const void *) = nullptr;
    V3 (*toScreen)(void *, V3, const void *) = nullptr;
    void (*destroy)(void *, const void *) = nullptr;
    void *kGameObject = nullptr, *kMaterial = nullptr;
    const void *childComponents = nullptr;                     // GameObject.GetComponentsInChildren(Type, bool)
    void *componentType = nullptr;                             // typeof(Component)
    void (*barrier)(void *, void **, void *) = nullptr;
    void *(*handleTarget)(void *) = nullptr;
    void (*handleFree)(void *) = nullptr;
    void *(*weakHandle)(void *, bool) = nullptr;
    void *(*icall)(const char *) = nullptr;
    void *(*arrayNew)(void *, uintptr_t) = nullptr;
    bool ok = false;
};
Engine gE;

bool living(void *o) { return o && at<void *>(o, gE.cached); }
void setRef(void *object, size_t off, void *value) { gE.barrier(object, &at<void *>(object, off), value); }
void *typeOf(void *k) { return k ? gA.type_get_object(gA.class_get_type(k)) : nullptr; }

const void *methodTaking(void *k, const char *name, std::initializer_list<const char *> params) {
    void *it = nullptr;
    while (const void *m = k ? gA.class_get_methods(k, &it) : nullptr) {
        if (strcmp(gA.method_get_name(m), name) != 0 || gA.method_get_param_count(m) != params.size()) continue;
        uint32_t i = 0;
        bool fits = true;
        for (const char *p : params) fits = fits && typeName(gA.method_get_param(m, i++)) == p;
        if (fits) return m;
    }
    return nullptr;
}
void *codeOf(const void *m) { return m ? *reinterpret_cast<void *const *>(m) : nullptr; }
void *codeOf(void *k, const char *name, int params) { return k ? codeOf(findMethod(k, name, params)) : nullptr; }
template<typename F>
bool take(F &f, void *k, const char *name, int params) {
    f = reinterpret_cast<F>(codeOf(k, name, params));
    return f != nullptr;
}

bool findEngine() {
    void *h = xdl_open("libil2cpp.so", XDL_DEFAULT);
    if (!h) return false;
    bool ok = load(h, "il2cpp_gc_wbarrier_set_field", gE.barrier) && load(h, "il2cpp_gchandle_get_target", gE.handleTarget) &&
              load(h, "il2cpp_gchandle_free", gE.handleFree) && load(h, "il2cpp_gchandle_new_weakref", gE.weakHandle) &&
              load(h, "il2cpp_resolve_icall", gE.icall) && load(h, "il2cpp_array_new", gE.arrayNew) &&
              gA.gchandle_new && gA.object_new && gA.object_get_class && gA.class_get_type && gA.type_get_object;
    xdl_close(h);
    const char *core = "UnityEngine.CoreModule.dll", *ns = "UnityEngine";
    void *obj = findClassIn(core, ns, "Object"), *tr = findClassIn(core, ns, "Transform"), *cam = findClassIn(core, ns, "Camera");
    void *component = findClassIn(core, ns, "Component");
    gE.kGameObject = findClassIn(core, ns, "GameObject");
    gE.kMaterial = findClassIn(core, ns, "Material");
    ok = ok && obj && tr && cam && component && gE.kGameObject && gE.kMaterial;
    if (!ok) return false;
    gE.cached = instOff(obj, "m_CachedPtr");
    gE.componentType = typeOf(component);
    gE.childComponents = methodTaking(gE.kGameObject, "GetComponentsInChildren", {"System.Type", "System.Boolean"});
    gE.toScreen = reinterpret_cast<decltype(gE.toScreen)>(codeOf(methodTaking(cam, "WorldToScreenPoint", {"UnityEngine.Vector3"})));
    gE.destroy = reinterpret_cast<decltype(gE.destroy)>(codeOf(methodTaking(obj, "Destroy", {"UnityEngine.Object"})));
    gE.ok = gE.cached && gE.componentType && gE.childComponents && gE.toScreen && gE.destroy &&
            take(gE.transformOf, gE.kGameObject, "get_transform", 0) && take(gE.componentTransform, component, "get_transform", 0) &&
            take(gE.position, tr, "get_position", 0) && take(gE.rotation, tr, "get_rotation", 0) &&
            take(gE.localPosition, tr, "get_localPosition", 0) && take(gE.setLocalPosition, tr, "set_localPosition", 1) &&
            take(gE.localRotation, tr, "get_localRotation", 0) && take(gE.setLocalRotation, tr, "set_localRotation", 1) &&
            take(gE.localScale, tr, "get_localScale", 0) && take(gE.setLocalScale, tr, "set_localScale", 1) &&
            take(gE.localEuler, tr, "get_localEulerAngles", 0) && take(gE.setLocalEuler, tr, "set_localEulerAngles", 1) &&
            take(gE.setParent, tr, "set_parent", 1) && take(gE.parentOf, tr, "get_parent", 0) && take(gE.setActive, gE.kGameObject, "SetActive", 1) &&
            take(gE.activeInHierarchy, gE.kGameObject, "get_activeInHierarchy", 0);
    return gE.ok;
}

bool sameText(void *a, void *b) {
    if (a == b) return true;
    if (!a || !b) return false;
    const int n = at<int32_t>(a, kStrLength);
    return n == at<int32_t>(b, kStrLength) && memcmp(&at<char>(a, kStrChars), &at<char>(b, kStrChars), (size_t) n * 2) == 0;
}

struct List {  // System.Collections.Generic.List<reference>
    void *items = nullptr;
    int size = 0, version = 0;
    explicit List(void *list) {
        if (!list) return;
        items = at<void *>(list, kObjFirst);
        size = items ? std::min(at<int32_t>(list, kListSize), at<int32_t>(items, kArrLength)) : 0;
        version = at<int32_t>(list, kListSize + 4);
    }
    void *operator[](int i) const { return at<void *>(items, kArrData + i * sizeof(void *)); }
};
size_t slotFor(const void *a, uint32_t b, size_t slots) { return (((uintptr_t) a >> 3) * 2654435761u ^ b * 40503u) >> 7 & (slots - 1); }

// ---- 1. a character's pieces: the ones that didn't change are carried over, not built again ----------------------
// CMD5_Model.LoadModelWithOwnID already keeps the skeleton, but builds every piece anew (template, textures, material,
// object, bones) and drops the old ones after. Here the new piece takes over what a matching old piece has.
struct {
    size_t model, slot, mesh, material, asset, file, noLonger, canDestroy, meshDone, finished, resources, tint, primary, transparent,
           object, shadows, renderer, priority, data, textures, hidden, alwaysHidden, effect;
    size_t components, skeleton, dName, dTint, dSkin, dHair, dTexture, dSlot, dShader, dAsset;
    bool ok;
} oP = {};
void (*orig_PieceCtor)(void *, void *, void *, void *, void *, int, const void *) = nullptr;
void movePiece(void *from, void *to);
void rigidLater(void *piece, double wait, int tries);  // RigidFx.h
bool isRigid(void *piece);
void mergeLater(void *model, double wait, int tries);
void mergedLookChanged(void *piece);  // MergeFx.h
bool hangsUnder(void *transform, void *top);
void forgetPiece(void *piece);

bool sameLook(void *a, void *b) {
    return at<int32_t>(a, oP.dSlot) == at<int32_t>(b, oP.dSlot) && at<void *>(a, oP.dAsset) == at<void *>(b, oP.dAsset) &&
           same(at<V4>(a, oP.dTint), at<V4>(b, oP.dTint)) && same(at<V4>(a, oP.dSkin), at<V4>(b, oP.dSkin)) &&
           same(at<V4>(a, oP.dHair), at<V4>(b, oP.dHair)) && sameText(at<void *>(a, oP.dName), at<void *>(b, oP.dName)) &&
           sameText(at<void *>(a, oP.dTexture), at<void *>(b, oP.dTexture));
}

void *oldPiece(void *model, void *resources, void *data) {
    List all(at<void *>(model, oP.components));
    for (int i = 0; i < all.size; i++) {
        void *p = all[i];
        if (!p || !at<uint8_t>(p, oP.canDestroy) || at<uint8_t>(p, oP.noLonger) || !at<uint8_t>(p, oP.meshDone) ||
            !at<uint8_t>(p, oP.finished) || at<uint8_t>(p, oP.alwaysHidden) || !at<uint8_t>(p, oP.shadows)) continue;
        if (at<void *>(p, oP.resources) != resources || !at<void *>(p, oP.mesh) || !at<void *>(p, oP.textures) ||
            !living(at<void *>(p, oP.object)) || !living(at<void *>(p, oP.renderer)) || !living(at<void *>(p, oP.material))) continue;
        void *parent = gE.parentOf(gE.transformOf(at<void *>(p, oP.object), nullptr), nullptr), *skeleton = at<void *>(model, oP.skeleton);
        if (!living(parent) || !living(skeleton)) continue;
        if (isRigid(p) ? !hangsUnder(parent, skeleton) : at<void *>(parent, gE.cached) != at<void *>(skeleton, gE.cached)) continue;  // other bones
        void *was = at<void *>(p, oP.data);
        if (was && at<void *>(was, oP.dShader) && sameLook(was, data)) return p;
    }
    return nullptr;
}

void my_PieceCtor(void *self, void *model, void *resources, void *data, void *rig, int priority, const void *method) {
    forgetPiece(self);  // a new object where a collected one was
    void *old = model && data ? oldPiece(model, resources, data) : nullptr;
    void *none = nullptr;
    if (old) {  // the old piece is told to let go of its textures: give it an empty list of its own first
        void *k = gA.object_get_class(at<void *>(old, oP.textures));
        const void *ctor = findMethod(k, ".ctor", 0);
        none = ctor ? gA.object_new(k) : nullptr;
        if (none) invoke(ctor, none);
    }
    if (!none) {
        return orig_PieceCtor(self, model, resources, data, rig, priority, method);
    }
    void *was = at<void *>(old, oP.data);
    setRef(data, oP.dShader, at<void *>(was, oP.dShader));
    setRef(self, oP.model, model);
    setRef(self, oP.resources, resources);
    setRef(self, oP.data, data);
    setRef(self, oP.file, at<void *>(data, oP.dName));
    setRef(self, oP.asset, at<void *>(data, oP.dAsset));
    at<int32_t>(self, oP.slot) = at<int32_t>(data, oP.dSlot);
    at<int32_t>(self, oP.priority) = priority;
    for (size_t o : {oP.mesh, oP.material, oP.object, oP.renderer, oP.textures}) setRef(self, o, at<void *>(old, o));
    at<V4>(self, oP.tint) = at<V4>(old, oP.tint);
    at<V4>(self, oP.primary) = at<V4>(old, oP.primary);
    for (size_t o : {oP.transparent, oP.hidden, oP.effect, oP.shadows, oP.meshDone, oP.finished}) at<uint8_t>(self, o) = at<uint8_t>(old, o);
    movePiece(old, self);
    for (size_t o : {oP.mesh, oP.material, oP.object, oP.renderer}) at<void *>(old, o) = nullptr;
    setRef(old, oP.textures, none);
    if (!isRigid(self)) rigidLater(self, 0.3, 3);
    mergeLater(model, 4.0, 5);
}

bool findPieces() {
    void *p = findClass("ModelComponent"), *d = findClass("CMeshData"), *m = findClass("CMD5_Model");
    bool ok = p && d && m;
    auto get = [&](size_t &o, void *k, const char *name) { o = instOff(k, name); if (!o) { ok = false; } };
    if (!ok) return false;
    get(oP.model, p, "m_model"); get(oP.slot, p, "m_slotType"); get(oP.mesh, p, "m_meshTemplate"); get(oP.material, p, "m_material");
    get(oP.asset, p, "m_materialAsset"); get(oP.file, p, "m_filename"); get(oP.noLonger, p, "m_noLongerRequired");
    get(oP.canDestroy, p, "m_canDestroy"); get(oP.meshDone, p, "m_meshDone"); get(oP.finished, p, "m_finishedDownload");
    get(oP.resources, p, "m_resourceManager"); get(oP.tint, p, "m_tintColour"); get(oP.primary, p, "m_primaryColour");
    get(oP.transparent, p, "m_transparent"); get(oP.object, p, "m_gameObject"); get(oP.shadows, p, "m_hasShadows");
    get(oP.renderer, p, "m_renderer"); get(oP.priority, p, "m_priority"); get(oP.data, p, "m_MeshData");
    get(oP.textures, p, "m_TextureResources"); get(oP.hidden, p, "m_hidden"); get(oP.alwaysHidden, p, "m_alwaysHidden");
    get(oP.effect, p, "effectMesh"); get(oP.components, m, "m_modelComponents"); get(oP.skeleton, m, "m_primaryObjectTransform");
    get(oP.dName, d, "m_meshname"); get(oP.dTint, d, "componentTint"); get(oP.dSkin, d, "skinTint"); get(oP.dHair, d, "hairTint");
    get(oP.dTexture, d, "skinTexture"); get(oP.dSlot, d, "m_slot"); get(oP.dShader, d, "m_ShaderSpecification"); get(oP.dAsset, d, "m_materialAsset");
    return oP.ok = ok;
}

// ---- 5. character materials: pieces that look exactly alike use one material ------------------------------------
// The game makes one per piece and never frees it before the next big clean-up. A piece gets its own back the moment
// its colour or fading is about to change.
struct SharedMaterial { void *handle; uint64_t key; int users; };
struct PieceState { SharedMaterial *shared = nullptr; V4 colour = {}; bool coloured = false; };
std::unordered_map<void *, PieceState> gPieces;
std::unordered_multimap<uint64_t, SharedMaterial *> gMaterials;
struct Later { void *handle; double when; };
std::vector<Later> gShareLater;
int (*gMaterialCrc)(void *) = nullptr;
void *(*gGetSharedMaterial)(void *, const void *) = nullptr;
void (*gSetSharedMaterial)(void *, void *, const void *) = nullptr;
const void *gCopyMaterial = nullptr;
size_t oTextureResource = 0;
bool gShareMaterials = false;

void dropMaterial(SharedMaterial *s, bool destroy) {
    auto range = gMaterials.equal_range(s->key);
    for (auto it = range.first; it != range.second; ++it)
        if (it->second == s) { gMaterials.erase(it); break; }
    void *m = gE.handleTarget(s->handle);
    if (destroy && living(m)) gE.destroy(m, nullptr);
    gE.handleFree(s->handle);
    delete s;
}
void movePiece(void *from, void *to) {
    auto it = gPieces.find(from);
    if (it == gPieces.end()) return;
    PieceState s = it->second;
    gPieces.erase(it);
    gPieces[to] = s;
}
void forgetPiece(void *piece) {
    auto it = gPieces.find(piece);
    if (it == gPieces.end()) return;
    SharedMaterial *s = it->second.shared;
    gPieces.erase(it);
    if (s && --s->users <= 0) dropMaterial(s, true);
}
void shareLater(void *piece, double wait) {
    if (gShareMaterials && gShareLater.size() < 2000) gShareLater.push_back({gE.weakHandle(piece, false), nowSec() + wait});
}
void ownMaterial(void *piece) {  // its material is about to change
    auto it = gPieces.find(piece);
    if (it == gPieces.end() || !it->second.shared) return;
    SharedMaterial *s = it->second.shared;
    it->second.shared = nullptr;
    if (s->users <= 1) return dropMaterial(s, false);  // nobody else uses it: change it in place
    --s->users;
    void *was = at<void *>(piece, oP.material), *renderer = at<void *>(piece, oP.renderer);
    if (!living(was)) return;
    void *copy = gA.object_new(gE.kMaterial), *args[] = {was};
    invoke(gCopyMaterial, copy, args);
    if (!living(copy)) { ++s->users; it->second.shared = s; return; }
    setRef(piece, oP.material, copy);
    if (living(renderer)) gSetSharedMaterial(renderer, copy, nullptr);
}
void shareMaterial(void *piece) {
    void *m = at<void *>(piece, oP.material), *r = at<void *>(piece, oP.renderer);
    if (at<uint8_t>(piece, oP.noLonger) || !at<uint8_t>(piece, oP.finished) || !living(m) || !living(r)) return;
    PieceState &state = gPieces[piece];
    if (state.shared) return;
    void *used = gGetSharedMaterial(r, nullptr);
    if (!living(used) || at<void *>(used, gE.cached) != at<void *>(m, gE.cached)) return;  // drawn with something else
    uint64_t key = (uint32_t) gMaterialCrc(at<void *>(m, gE.cached));
    auto mix = [&](uint64_t v) { key = (key ^ v) * 1099511628211ull; };
    mix(at<uint8_t>(piece, oP.transparent));
    List textures(at<void *>(piece, oP.textures));
    for (int i = 0; i < textures.size; i++) if (textures[i]) mix((uintptr_t) at<void *>(textures[i], oTextureResource));
    auto range = gMaterials.equal_range(key);
    for (auto it = range.first; it != range.second; ++it) {
        SharedMaterial *s = it->second;
        void *other = gE.handleTarget(s->handle);
        if (!living(other)) continue;
        gSetSharedMaterial(r, other, nullptr);
        setRef(piece, oP.material, other);
        ++s->users;
        state.shared = s;
        if (other != m) gE.destroy(m, nullptr);
        return;
    }
    auto *s = new SharedMaterial{gA.gchandle_new(m, false), key, 1};
    gMaterials.emplace(key, s);
    state.shared = s;
}
void tickMaterials() {
    const double now = nowSec();
    int done = 0;
    for (size_t i = 0; i < gShareLater.size() && done < 12;) {
        if (gShareLater[i].when > now) { i++; continue; }
        void *piece = gE.handleTarget(gShareLater[i].handle);
        gE.handleFree(gShareLater[i].handle);
        gShareLater[i] = gShareLater.back();
        gShareLater.pop_back();
        if (piece) shareMaterial(piece);
        done++;
    }
}

void (*orig_PieceComplete)(void *, const void *) = nullptr;
void my_PieceComplete(void *self, const void *method) {
    const bool before = at<uint8_t>(self, oP.finished);
    orig_PieceComplete(self, method);
    if (!before && at<uint8_t>(self, oP.finished)) { shareLater(self, 1.0); rigidLater(self, 0.3, 3); mergeLater(at<void *>(self, oP.model), 4.0, 5); }
}
void (*orig_PieceDestroy)(void *, const void *) = nullptr;
void my_PieceDestroy(void *self, const void *method) {
    orig_PieceDestroy(self, method);
    forgetPiece(self);
}
void (*orig_PieceTransparent)(void *, bool, const void *) = nullptr;
void my_PieceTransparent(void *self, bool on, const void *method) {
    if ((at<uint8_t>(self, oP.transparent) != 0) == on) return;  // as the game
    ownMaterial(self);
    auto it = gPieces.find(self);
    if (it != gPieces.end()) it->second.coloured = false;
    orig_PieceTransparent(self, on, method);
    mergedLookChanged(self);
}
void (*orig_PieceColour)(void *, const void *) = nullptr;
void my_PieceColour(void *self, const void *method) {
    const V4 &a = at<V4>(self, oP.tint), &b = at<V4>(self, oP.primary);
    const V4 now = {a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w};
    PieceState &s = gPieces[self];
    if (s.coloured && same(s.colour, now)) return;
    ownMaterial(self);
    orig_PieceColour(self, method);
    mergedLookChanged(self);
    PieceState &after = gPieces[self];
    after.colour = now;
    after.coloured = true;
    if (at<uint8_t>(self, oP.finished)) shareLater(self, 2.0);
}

// ---- 2. spell effects: finished ones are put away and used again -------------------------------------------------
// Only the visible object is kept, and only if it is made of parts known to start over cleanly.
struct CloneInfo { void *prefab; V4 tint; float scale; bool vfx, reused; int group; };  // group: whose spell (ParticleGroup)
struct Idle { void *handle, *native, *prefab; double since; };
struct Kind { bool ok, vfx, trails; int reused; double last; };  // how often it was used again, and when it was last wanted
std::unordered_map<void *, CloneInfo> gClones;
std::unordered_map<void *, Kind> gKinds;
std::vector<Idle> gIdle;
void *gSpell = nullptr;  // the spell effect being made or updated
void *gSpellCaster = nullptr;    // its caster, while it has not noted that itself
std::vector<void *> gSpellMade;  // the objects it got meanwhile
void hideSpell(void *spell);  // HideFx.h
bool gWatchNew = false;         // scenery particles are off: new objects may bring some
void newObject(void *from, void *made);
struct { size_t colour, emitter, targetedObject, projectileObject, emitterObject; } oS = {};
const void *gTrailClear = nullptr;
constexpr size_t kIdleEach = 4, kIdleAll = 24;
size_t idleAll() { static const size_t most = lowMemoryDevice() ? kIdleAll : 2 * kIdleAll; return most; }

struct InSpell {
    void *before;
    explicit InSpell(void *spell, void *caster = nullptr) : before(gSpell) { gSpell = spell; gSpellCaster = caster; gSpellMade.clear(); }
    ~InSpell() {  // only now the game has noted who cast it
        if (!gSpellMade.empty()) hideSpell(gSpell);
        gSpellMade.clear();
        gSpell = before;
    }
};
void *componentsOf(void *object) {
    bool inactive = true;
    void *args[] = {gE.componentType, &inactive};
    return invoke(gE.childComponents, object, args);
}
Kind kindOf(void *prefab, void *clone) {
    auto it = gKinds.find(prefab);
    if (it != gKinds.end()) return it->second;
    static const char *known[] = {"Transform", "Animation", "MeshFilter", "MeshRenderer", "SkinnedMeshRenderer", "ParticleSystem",
                                  "ParticleSystemRenderer", "TrailRenderer", "VfxColorInitializer"};
    Kind kind = {true, false, false, 0, nowSec()};
    void *all = componentsOf(clone);
    if (!all) kind.ok = false;
    for (uint32_t i = 0; all && i < at<uint32_t>(all, kArrLength); i++) {
        void *c = at<void *>(all, kArrData + i * sizeof(void *));
        const char *name = c ? gA.class_get_name(gA.object_get_class(c)) : "missing script";
        bool fits = false;
        for (const char *k : known) fits = fits || strcmp(k, name) == 0;
        if (!fits) { kind.ok = false; break; }
        if (strcmp(name, "VfxColorInitializer") == 0) kind.vfx = true;
        if (strcmp(name, "TrailRenderer") == 0) kind.trails = true;
    }
    return gKinds[prefab] = kind;
}
void dropIdle(size_t i, bool destroy) {
    void *o = gE.handleTarget(gIdle[i].handle);
    if (destroy && living(o)) gE.destroy(o, nullptr);
    gClones.erase(gIdle[i].native);
    gE.handleFree(gIdle[i].handle);
    gIdle.erase(gIdle.begin() + i);
}
// Effects used again and again are kept: up to twice as many of a kind, and for five minutes instead of one.
bool oftenUsed(void *prefab) {
    auto it = gKinds.find(prefab);
    return it != gKinds.end() && it->second.reused >= 3;
}
size_t leastWanted() {  // the one to let go: the kind that was wanted longest ago, rarely used ones first
    size_t worst = 0;
    double when = 1e300;
    for (size_t i = 0; i < gIdle.size(); i++) {
        auto it = gKinds.find(gIdle[i].prefab);
        const double last = (it != gKinds.end() ? it->second.last : 0) + (oftenUsed(gIdle[i].prefab) ? 240 : 0);
        if (last < when) { when = last; worst = i; }
    }
    return worst;
}
void emptyEffects() {  // zone change or big clean-up: what the effects were made from may go now
    while (!gIdle.empty()) dropIdle(gIdle.size() - 1, true);
    gKinds.clear();
    gClones.clear();
}
bool putAway(void *object) {
    if (!living(object)) return false;
    void *native = at<void *>(object, gE.cached);
    auto it = gClones.find(native);
    if (it == gClones.end()) return false;
    const Kind kind = kindOf(it->second.prefab, object);
    size_t alike = 0;
    for (const Idle &i : gIdle) alike += i.prefab == it->second.prefab;
    if (!kind.ok || !(it->second.scale > 0.0001f) || alike >= (oftenUsed(it->second.prefab) ? 2 * kIdleEach : kIdleEach)) { gClones.erase(it); return false; }
    if (gIdle.size() >= idleAll()) dropIdle(leastWanted(), true);
    it = gClones.find(native);
    if (it == gClones.end()) return false;
    it->second.vfx = kind.vfx;
    gE.setActive(object, false, nullptr);  // stops and empties its particles
    gE.setParent(gE.transformOf(object, nullptr), nullptr, nullptr);
    gIdle.push_back({gA.gchandle_new(object, false), native, it->second.prefab, nowSec()});
    return true;
}
void *(*orig_Clone)(void *, const void *) = nullptr;
void *my_Clone(void *original, const void *method) {
    if (!gSpell || !living(original) || gA.object_get_class(original) != gE.kGameObject) {
        void *o = orig_Clone(original, method);
        if (gWatchNew && !gSpell) newObject(original, o);
        return o;
    }
    void *prefab = at<void *>(original, gE.cached);
    const V4 tint = at<V4>(gSpell, oS.colour);
    auto kind = gKinds.find(prefab);
    if (kind != gKinds.end()) kind->second.last = nowSec();
    for (size_t i = gIdle.size(); i-- > 0;) {
        if (gIdle[i].prefab != prefab) continue;
        void *o = gE.handleTarget(gIdle[i].handle);
        auto c = gClones.find(gIdle[i].native);
        if (!living(o) || c == gClones.end()) { dropIdle(i, false); continue; }
        if (c->second.vfx && !same(c->second.tint, tint)) continue;  // its colours are multiplied in: only the same again
        gE.handleFree(gIdle[i].handle);
        gIdle.erase(gIdle.begin() + i);
        c->second.reused = true;
        void *to = gE.transformOf(o, nullptr), *from = gE.transformOf(original, nullptr);
        gE.setLocalPosition(to, gE.localPosition(from, nullptr), nullptr);
        gE.setLocalRotation(to, gE.localRotation(from, nullptr), nullptr);
        gE.setLocalScale(to, gE.localScale(from, nullptr), nullptr);
        gE.setActive(o, true, nullptr);
        if (kind != gKinds.end()) kind->second.reused++;
        if (gTrailClear && (kind == gKinds.end() || kind->second.trails)) {
            void *all = componentsOf(o);
            for (uint32_t n = 0; all && n < at<uint32_t>(all, kArrLength); n++) {
                void *part = at<void *>(all, kArrData + n * sizeof(void *));
                if (part && strcmp(gA.class_get_name(gA.object_get_class(part)), "TrailRenderer") == 0) invoke(gTrailClear, part);
            }
        }
        gSpellMade.push_back(o);
        return o;
    }
    void *made = orig_Clone(original, method);
    if (living(made)) {
        if (gClones.size() > 4000) gClones.clear();
        gClones[at<void *>(made, gE.cached)] = {prefab, {}, 1, false, false, kParticlesMobSpells};
        gSpellMade.push_back(made);
    }
    return made;
}
CloneInfo *cloneInfo(void *object) {
    if (!living(object)) return nullptr;
    auto it = gClones.find(at<void *>(object, gE.cached));
    return it == gClones.end() ? nullptr : &it->second;
}
void (*orig_EffectScale)(void *, void *, float, const void *) = nullptr;
void my_EffectScale(void *self, void *object, float scale, const void *method) {
    CloneInfo *c = gSpell ? cloneInfo(object) : nullptr;
    if (c && c->reused) {  // the sizes are multiplied: only what is different from last time
        const float ratio = scale / c->scale;
        gE.setLocalScale(gE.transformOf(object, nullptr), {1, 1, 1}, nullptr);
        if (fabsf(ratio - 1) > 1e-5f) orig_EffectScale(self, object, ratio, method);
    } else orig_EffectScale(self, object, scale, method);
    if (c) c->scale = scale;
}
void (*orig_EffectTint)(void *, V4, const void *) = nullptr;
void my_EffectTint(void *self, V4 tint, const void *method) {
    CloneInfo *c = gSpell && self ? cloneInfo(at<void *>(self, oS.emitterObject)) : nullptr;
    if (c && c->reused && c->vfx && same(c->tint, tint)) return;
    orig_EffectTint(self, tint, method);
    if (c) c->tint = tint;
}
void putAwaySpell(void *self, size_t objectAt) {
    if (putAway(at<void *>(self, objectAt))) at<void *>(self, objectAt) = nullptr;
    void *emitter = at<void *>(self, oS.emitter);
    if (emitter && putAway(at<void *>(emitter, oS.emitterObject))) {
        at<void *>(emitter, oS.emitterObject) = nullptr;
        at<void *>(self, oS.emitter) = nullptr;
    }
}
void (*orig_TargetedDestroy)(void *, const void *) = nullptr;
void my_TargetedDestroy(void *self, const void *method) { putAwaySpell(self, oS.targetedObject); orig_TargetedDestroy(self, method); }
void (*orig_ProjectileDestroy)(void *, const void *) = nullptr;
void my_ProjectileDestroy(void *self, const void *method) { putAwaySpell(self, oS.projectileObject); orig_ProjectileDestroy(self, method); }
void (*orig_TargetedCtor)(void *, void *, void *, V4, int, int, void *, void *, void *, const void *) = nullptr;
void my_TargetedCtor(void *self, void *game, void *part, V4 colour, int type, int id, void *a, void *b, void *c, const void *method) {
    InSpell in(self, a);
    orig_TargetedCtor(self, game, part, colour, type, id, a, b, c, method);
}
bool (*orig_TargetedUpdate)(void *, const void *) = nullptr;
bool my_TargetedUpdate(void *self, const void *method) { InSpell in(self); return orig_TargetedUpdate(self, method); }
void (*orig_Projectile1)(void *, void *, V4, void *, void *, int, int, void *, float, const void *) = nullptr;  // a spell's
void my_Projectile1(void *self, void *game, V4 colour, void *part, void *to, int type, int id, void *caster, float speed, const void *method) {
    InSpell in(self, caster);
    orig_Projectile1(self, game, colour, part, to, type, id, caster, speed, method);
}
void (*orig_Projectile2)(void *, void *, void *, void *, int, int, void *, float, const void *) = nullptr;  // a normal attack's
void my_Projectile2(void *self, void *game, void *missile, void *to, int type, int id, void *caster, float speed, const void *method) {
    InSpell in(self, caster);
    orig_Projectile2(self, game, missile, to, type, id, caster, speed, method);
}

// ---- 3. bones that spells are attached to: remembered instead of searched ----------------------------------------
struct BoneAt { void *controller, *items; int version, bone, index; };
BoneAt gBones[512] = {};
struct { size_t bones, id, transform; } oB = {};

void *boneFor(void *controller, int bone) {
    List all(at<void *>(controller, oB.bones));
    if (!all.size) return nullptr;
    BoneAt &b = gBones[slotFor(controller, (uint32_t) bone, 512)];
    auto usable = [&](int i) -> void * {
        void *info = all[i], *t = info && at<int32_t>(info, oB.id) == bone ? at<void *>(info, oB.transform) : nullptr;
        return living(t) ? t : nullptr;
    };
    if (b.controller == controller && b.items == all.items && b.version == all.version && b.bone == bone && b.index < all.size)
        if (void *t = usable(b.index)) return t;
    for (int i = 0; i < all.size; i++)
        if (void *t = usable(i)) { b = {controller, all.items, all.version, bone, i}; return t; }
    return nullptr;
}
V3 (*orig_BonePos)(void *, int, V3, const void *) = nullptr;
V3 my_BonePos(void *self, int bone, V3 offset, const void *method) {
    void *t = bone >= 0 ? boneFor(self, bone) : nullptr;
    if (!t) return orig_BonePos(self, bone, offset, method);
    const V3 p = gE.position(t, nullptr);
    return {p.x + offset.x, p.y + offset.y, p.z + offset.z};
}
V4 (*orig_BoneTurn)(void *, int, const void *) = nullptr;
V4 my_BoneTurn(void *self, int bone, const void *method) {
    void *t = bone >= 0 ? boneFor(self, bone) : nullptr;
    return t ? gE.rotation(t, nullptr) : orig_BoneTurn(self, bone, method);
}

// ---- 4. name labels: the camera is read once a frame for all of them, and only real changes are written ----------
struct { size_t object, transform, panel, scale, active, yaw, gameCamera, holder; } oL = {};
struct { uint32_t frame; void *camera; V3 at, forward, holder; bool ok; } gView = {};
struct LabelState { void *model, *transform, *panel, *group; uint32_t frame; V3 angle; float scale, alpha; double written; float yaw, size; uint8_t active; };
LabelState gLabels[1024] = {};
bool (*gConversation)(void *, const void *) = nullptr;
float (*gGetAlpha)(void *, const void *) = nullptr;
void (*gSetAlpha)(void *, float, const void *) = nullptr;
const void *gGetComponent = nullptr;
void *gGroupType = nullptr;
int gViewChecked = 0;  // -1 = our depth is not the camera's: leave the labels to the game
void (*orig_LabelTurn)(void *, void *, const void *) = nullptr;

bool readView(void *game, V3 sample) {
    void *camera = at<void *>(game, oL.gameCamera), *holder = at<void *>(game, oL.holder);
    if (gView.frame == gGameFrame && gView.camera == camera) return gView.ok;
    gView = {gGameFrame, camera, {}, {}, {}, false};
    if (!living(camera) || !living(holder) || gViewChecked < 0) return false;
    void *t = gE.componentTransform(camera, nullptr);
    if (!living(t)) return false;
    gView.at = gE.position(t, nullptr);
    const V4 q = gE.rotation(t, nullptr);
    gView.forward = {2 * (q.x * q.z + q.w * q.y), 2 * (q.y * q.z - q.w * q.x), 1 - 2 * (q.x * q.x + q.y * q.y)};
    gView.holder = gE.localEuler(holder, nullptr);
    if (gViewChecked < 200) {
        const V3 d = {sample.x - gView.at.x, sample.y - gView.at.y, sample.z - gView.at.z};
        const float ours = d.x * gView.forward.x + d.y * gView.forward.y + d.z * gView.forward.z, real = gE.toScreen(camera, sample, nullptr).z;
        if (!(fabsf(ours - real) < 0.05f + 0.002f * fabsf(real))) {
            gViewChecked = -1;
            return false;
        }
        gViewChecked++;
    }
    return gView.ok = true;
}
void my_LabelTurn(void *model, void *game, const void *method) {
    void *label = model ? at<void *>(model, oL.object) : nullptr, *t = model ? at<void *>(model, oL.transform) : nullptr;
    if (!game || !label || !living(t) || gViewChecked < 0) return orig_LabelTurn(model, game, method);
    if (!living(label)) return;
    LabelState &s = gLabels[slotFor(model, 0, 1024)];
    const float yaw = at<float>(model, oL.yaw), size = at<float>(model, oL.scale);
    const uint8_t want = at<uint8_t>(model, oL.active) != 0;
    if (s.model == model && s.transform == t && s.frame == gGameFrame && s.yaw == yaw && s.size == size && s.active == want) return;
    const bool shown = gE.activeInHierarchy(label, nullptr);
    if (gConversation(game, nullptr)) {
        if (shown) gE.setActive(label, false, nullptr);
        s.model = nullptr;
        return;
    }
    const V3 p = gE.position(t, nullptr);
    if (!readView(game, p)) return orig_LabelTurn(model, game, method);
    const float z = (p.x - gView.at.x) * gView.forward.x + (p.y - gView.at.y) * gView.forward.y + (p.z - gView.at.z) * gView.forward.z;
    if (z > 22.5f || z < 1.5f) {
        if (shown) gE.setActive(label, false, nullptr);
        s.model = nullptr;
        return;
    }
    const float alpha = z >= 17.5f ? (z - 17.5f) / -5.0f + 1 : z <= 2.3f ? (2.3f - z) / -0.8f + 1 : 1.0f;
    void *panel = at<void *>(model, oL.panel);
    if (!living(panel)) return orig_LabelTurn(model, game, method);
    const bool known = s.model == model && s.transform == t && s.panel == panel;
    if (!known) {
        s = {};
        void *args[] = {gGroupType};
        s.group = invoke(gGetComponent, panel, args);  // the label keeps it, and so does the panel
        if (!living(s.group)) { s = {}; return orig_LabelTurn(model, game, method); }
        s.model = model; s.transform = t; s.panel = panel;
    } else if (!living(s.group)) { s = {}; return orig_LabelTurn(model, game, method); }
    const float was = gGetAlpha(s.group, nullptr);
    if (was != alpha && (fabsf(was - alpha) > 0.05f || fabsf(alpha - 1) < 0.05f)) gSetAlpha(s.group, alpha, nullptr);
    if ((want != 0) != shown) gE.setActive(label, want != 0, nullptr);
    const V3 angle = {gView.holder.x, gView.holder.y - yaw, 0};
    const float far = std::max(0.0f, std::min(1.0f, (z - 1.5f) / 4.5f)), scale = size * 0.25f + far * (size - size * 0.25f);
    const double now = nowSec();
    const bool again = !known || now - s.written > 1.0;  // the game resets labels in a few places: never rely on it for long
    if (again || fabsf(angle.x - s.angle.x) > 0.02f || fabsf(angle.y - s.angle.y) > 0.02f) {
        gE.setLocalEuler(t, angle, nullptr);
        s.angle = angle;
    }
    if (again || fabsf(scale - s.scale) > 0.001f * fabsf(size)) {
        gE.setLocalScale(t, {scale, scale, 1}, nullptr);
        s.scale = scale;
    }
    if (again) s.written = now;
    s.frame = gGameFrame; s.yaw = yaw; s.size = size; s.active = want;
}
void (*orig_CameraUpdate)(void *, const void *) = nullptr;
void my_CameraUpdate(void *self, const void *method) {
    orig_CameraUpdate(self, method);
    gView.frame = 0;  // the camera moved: read it again
}

// ---- 6. scenery: many copies of one object are drawn from one shared buffer --------------------------------------
// The engine's own static batching, run once per zone on things that repeat, never move and don't sway. (Hardware
// instancing needs shader versions that a build only contains if the developers used it.)
struct {
    void *kRenderer, *rendererType;
    void *(*find)(void *);
    const void *combine, *filterMesh, *mesh, *vertices, *readable, *materials, *shader, *name, *goOf, *lossy, *parent, *getComponents;
    void *filterType;
    void *waiting; std::vector<V4> where; std::vector<V3> at_; void *zone; double when; int step;
} gSc = {};

void *boxed(const void *m, void *o) { return living(o) ? invoke(m, o) : nullptr; }
bool plainParts(void *object, bool self) {
    void *args[] = {gE.componentType}, *all = invoke(gSc.getComponents, object, args);
    if (!all) return false;
    for (uint32_t i = 0; i < at<uint32_t>(all, kArrLength); i++) {
        void *c = at<void *>(all, kArrData + i * sizeof(void *));
        const char *n = c ? gA.class_get_name(gA.object_get_class(c)) : "";
        if (self) {
            const size_t len = strlen(n);
            if (strcmp(n, "Transform") && strcmp(n, "MeshFilter") && strcmp(n, "MeshRenderer") && !(len > 8 && !strcmp(n + len - 8, "Collider"))) return false;
        } else if (!strcmp(n, "Animation") || !strcmp(n, "Animator") || !strcmp(n, "Rigidbody")) return false;
    }
    return true;
}
bool stillShader(const std::string &name) {  // these don't depend on where a vertex is inside its object
    // the game's own solid surfaces; its wind, foliage, water, terrain and see-through ones stay as they are
    for (const char *n : {"OTM/Diffuse", "OTM/Diffuse Simple", "OTM/MatCap/Textured", "Custom/Transparent/Cutout/Diffuse Masked",
                          "OTM/Transparent/Cutout Simple"}) if (name == n) return true;
    return name.compare(0, 15, "Legacy Shaders/") == 0 || name.compare(0, 7, "Mobile/") == 0 || name.compare(0, 6, "Unlit/") == 0 || name == "Standard";
}
void letGoScenery() {
    if (gSc.waiting) gE.handleFree(gSc.waiting);
    gSc.waiting = nullptr;
    gSc.where.clear();
    gSc.at_.clear();
}
void pickScenery() {
    void *all = gSc.find(gSc.rendererType);
    struct Found { void *object, *transform; };
    std::map<std::pair<void *, void *>, std::vector<Found>> groups;
    std::map<void *, int> sizes;
    std::map<void *, bool> shaders, parents;
    for (uint32_t i = 0; all && i < at<uint32_t>(all, kArrLength); i++) {
        void *r = at<void *>(all, kArrData + i * sizeof(void *));
        void *object = living(r) ? invoke(gSc.goOf, r) : nullptr;
        if (!living(object) || !gE.activeInHierarchy(object, nullptr)) continue;
        void *mats = boxed(gSc.materials, r), *mat = mats && at<uint32_t>(mats, kArrLength) == 1 ? at<void *>(mats, kArrData) : nullptr;
        if (!living(mat)) continue;
        void *args[] = {gSc.filterType}, *filter = invoke(gGetComponent, r, args), *mesh = boxed(gSc.filterMesh, filter);
        if (!living(mesh)) continue;
        void *nm = at<void *>(mesh, gE.cached), *nmat = at<void *>(mat, gE.cached);
        if (!sizes.count(nm)) {
            void *can = boxed(gSc.readable, mesh), *v = boxed(gSc.vertices, mesh);
            sizes[nm] = can && at<uint8_t>(can, kObjFirst) && v ? at<int32_t>(v, kObjFirst) : -1;
            if (monoString(invoke(gSc.name, mesh)).compare(0, 13, "Combined Mesh") == 0) sizes[nm] = -2;  // the engine's own name for these
        }
        if (!shaders.count(nmat)) {
            void *s = boxed(gSc.shader, mat);
            const std::string name = living(s) ? monoString(invoke(gSc.name, s)) : "";
            shaders[nmat] = stillShader(name);
        }
        if (sizes[nm] < 0 || !shaders[nmat]) continue;
        groups[{nm, nmat}].push_back({object, gE.transformOf(object, nullptr)});
    }
    std::vector<Found> chosen;
    int vertices = 0;
    const int most = lowMemoryDevice() ? 60000 : 250000;
    for (auto &g : groups) {
        if (g.second.size() < 5) continue;
        for (const Found &f : g.second) {
            if (vertices + sizes[g.first.first] > most) break;
            void *big = boxed(gSc.lossy, f.transform);
            const V3 scale = big ? at<V3>(big, kObjFirst) : V3{0, 0, 0};
            if (!(scale.x * scale.y * scale.z > 0) || !plainParts(f.object, true)) continue;
            bool still = true;
            void *up = boxed(gSc.parent, f.transform);
            for (int d = 0; still && d < 12 && living(up); d++, up = boxed(gSc.parent, up)) {
                void *n = at<void *>(up, gE.cached);
                if (!parents.count(n)) parents[n] = plainParts(invoke(gSc.goOf, up), false);
                still = parents[n];
            }
            if (!still) continue;
            chosen.push_back(f);
            vertices += sizes[g.first.first];
        }
    }
    if (chosen.size() < 5) return;
    void *array = gE.arrayNew(gE.kGameObject, chosen.size());
    if (!array) return;
    gSc.waiting = gA.gchandle_new(array, false);
    for (size_t i = 0; i < chosen.size(); i++) {
        setRef(array, kArrData + i * sizeof(void *), chosen[i].object);
        gSc.at_.push_back(gE.position(chosen[i].transform, nullptr));
        gSc.where.push_back(gE.rotation(chosen[i].transform, nullptr));
    }
}
void combineScenery() {
    void *array = gSc.waiting ? gE.handleTarget(gSc.waiting) : nullptr;
    const uint32_t n = array ? at<uint32_t>(array, kArrLength) : 0;
    bool still = n > 0;
    for (uint32_t i = 0; still && i < n; i++) {
        void *o = at<void *>(array, kArrData + i * sizeof(void *)), *t = living(o) ? gE.transformOf(o, nullptr) : nullptr;
        if (!living(t)) { still = false; break; }
        const V3 p = gE.position(t, nullptr);
        still = memcmp(&p, &gSc.at_[i], sizeof p) == 0 && same(gE.rotation(t, nullptr), gSc.where[i]);
    }
    if (still) {
        void *args[] = {array, nullptr}, *exc = nullptr;
        gA.runtime_invoke(gSc.combine, nullptr, args, &exc);
    }
    letGoScenery();
}
void tickScenery() {
    static double next = 0;
    if (!gSc.combine || !due(next, 1.0)) return;
    void *game = staticObj(fGInst), *camera = game ? at<void *>(game, oL.gameCamera) : nullptr;
    void *zone = living(camera) ? at<void *>(camera, gE.cached) : nullptr;
    static const void *player = findMethod(gKG, "get_ThePlayer", 0);
    if (!zone || !player || !invoke(player, nullptr)) { gSc.zone = nullptr; letGoScenery(); return; }
    if (gSc.zone != zone) { gSc.zone = zone; gSc.when = nowSec() + 12; gSc.step = 0; letGoScenery(); return; }
    if (gSc.step > 1 || nowSec() < gSc.when) return;
    if (gSc.step++ == 0) { pickScenery(); gSc.when = nowSec() + 4; } else combineScenery();
}
bool findScenery() {
    const char *core = "UnityEngine.CoreModule.dll", *ns = "UnityEngine";
    void *r = findClassIn(core, ns, "MeshRenderer"), *f = findClassIn(core, ns, "MeshFilter"), *m = findClassIn(core, ns, "Mesh");
    void *rr = findClassIn(core, ns, "Renderer"), *t = findClassIn(core, ns, "Transform"), *b = findClassIn(core, ns, "StaticBatchingHelper");
    if (!b) b = findClassIn(core, "UnityEngineInternal", "StaticBatchingHelper");
    if (!r || !f || !m || !rr || !t || !b) return false;
    gSc.rendererType = typeOf(r);
    gSc.filterType = typeOf(f);
    gSc.find = (void *(*)(void *)) gE.icall("UnityEngine.ResourcesAPIInternal::FindObjectsOfTypeAll");
    gSc.filterMesh = findMethod(f, "get_sharedMesh", 0);
    gSc.vertices = findMethod(m, "get_vertexCount", 0);
    gSc.readable = findMethod(m, "get_isReadable", 0);
    gSc.materials = findMethod(rr, "get_sharedMaterials", 0);
    gSc.shader = findMethod(gE.kMaterial, "get_shader", 0);
    gSc.name = findMethod(findClassIn(core, ns, "Object"), "get_name", 0);
    gSc.goOf = findMethod(findClassIn(core, ns, "Component"), "get_gameObject", 0);
    gSc.lossy = findMethod(t, "get_lossyScale", 0);
    gSc.parent = findMethod(t, "get_parent", 0);
    gSc.getComponents = methodTaking(gE.kGameObject, "GetComponents", {"System.Type"});
    const void *combine = methodTaking(b, "CombineMeshes", {"UnityEngine.GameObject[]", "UnityEngine.GameObject"});
    const bool ok = gSc.find && gSc.filterMesh && gSc.vertices && gSc.readable && gSc.materials && gSc.shader && gSc.name &&
                    gSc.goOf && gSc.lossy && gSc.parent && gSc.getComponents && gGetComponent && combine;
    if (ok) gSc.combine = combine;
    return ok;
}

// ---- 7. the clean-up every two minutes: a few things a frame instead of all at once ------------------------------
struct { size_t manager, dicts[5], refs, entries, count; bool ok; int dict, index, pausedAt; bool running, again; } gCl = {};
const void *gDispose = nullptr;
void (*gUnloadUnused)(const void *) = nullptr;
uintptr_t gUpdateGameFrom = 0, gUpdateGameTo = 0, gNextScreenFrom = 0, gNextScreenTo = 0;
struct TextEntry { int32_t hash, next; void *key, *value; };
void (*orig_Cleanup)(void *, const void *) = nullptr;
int gScreenChange = -1;  // the frame in which the game changes screens
void (*orig_ScreenFinished)(void *, int, const void *) = nullptr;
void my_ScreenFinished(void *game, int screen, const void *method) {
    gScreenChange = (int) gGameFrame;
    orig_ScreenFinished(game, screen, method);
    gScreenChange = -1;
}
// The 64-bit game's timer jumps to the cleanup as the last thing UpdateGame does: the return address is then the one
// after the call of UpdateGame.
bool afterCallOf(uintptr_t from, uintptr_t function) {
#if defined(__aarch64__)
    const uint32_t code = *(const uint32_t *) (from - 4);
    return function && (code & 0xfc000000u) == 0x94000000u && from - 4 + (int64_t) ((int32_t) (code << 6) >> 6) * 4 == function;
#else
    return false;
#endif
}
void my_Cleanup(void *game, const void *method) {
    const uintptr_t from = (uintptr_t) __builtin_return_address(0);
    if (gCl.ok && ((from > gUpdateGameFrom && from < gUpdateGameTo) || afterCallOf(from, gUpdateGameFrom) || (from > gNextScreenFrom && from < gNextScreenTo) ||
                   gScreenChange == (int) gGameFrame)) {  // the timer, another screen: nobody is waiting for it
        if (gCl.running) gCl.again = true;  // finish this round first: what comes last has to get its turn too
        else gCl.dict = gCl.index = 0;
        gCl.running = true;
        return;
    }
    gCl.running = gCl.again = false;  // loading a zone: all of it, now
    emptyEffects();
    orig_Cleanup(game, method);
}
void tickCleanup() {
    if (!gCl.running) return;
    void *game = staticObj(fGInst), *manager = game ? at<void *>(game, gCl.manager) : nullptr;
    if (!manager) { gCl.running = false; return; }
    const double until = nowSec() + 0.001;
    int done = 0;
    for (; gCl.dict < 5; gCl.dict++, gCl.index = 0) {
        void *d = at<void *>(manager, gCl.dicts[gCl.dict]);
        void *entries = d ? at<void *>(d, gCl.entries) : nullptr;
        const int n = entries ? std::min(at<int32_t>(d, gCl.count), at<int32_t>(entries, kArrLength)) : 0;
        while (gCl.index < n) {
            if (gCl.index % 128 == 127 && nowSec() > until && gCl.index != gCl.pausedAt) { gCl.pausedAt = gCl.index; return; }
            const TextEntry e = at<TextEntry>(entries, kArrData + (size_t) gCl.index++ * sizeof(TextEntry));
            if (!e.key || !e.value || e.next < -1 || at<int32_t>(e.value, gCl.refs) > 0) continue;
            void *args[] = {e.value, e.key};
            invoke(gDispose, manager, args);
            if (++done >= 3 || nowSec() > until) return;
        }
    }
    if (!gIdle.empty()) { dropIdle(gIdle.size() - 1, true); return; }
    gCl.running = gCl.again;
    gCl.again = false;
    gCl.dict = gCl.index = 0;
    emptyEffects();
    gUnloadUnused(nullptr);  // the last step of the game's own clean-up
}

// ---- 8. touches without making new arrays all the time -----------------------------------------------------------
int (*gTouchCount)(const void *) = nullptr;
int (*gFrameCount)(const void *) = nullptr;
TouchData (*gGetTouch)(int, const void *) = nullptr;
struct { void *handle; int frame; } gTouches[11] = {};
void *(*orig_Touches)(const void *) = nullptr;
void *my_Touches(const void *method) {
    const int n = gTouchCount(nullptr);
    if (n < 0 || n > 10) return orig_Touches(method);
    auto &t = gTouches[n];
    const int frame = gFrameCount(nullptr);
    void *array = t.handle ? gE.handleTarget(t.handle) : nullptr;
    if (!array) {
        array = orig_Touches(method);
        if (!array || at<int32_t>(array, kArrLength) != n) return array;
        t = {gA.gchandle_new(array, false), frame};
    } else if (n && t.frame != frame) {
        for (int i = 0; i < n; i++) at<TouchData>(array, kArrData + i * sizeof(TouchData)) = gGetTouch(i, nullptr);
        t.frame = frame;
    }
    return array;
}
int (*orig_TouchFor)(int, const void *) = nullptr;
int my_TouchFor(int finger, const void *) {
    if (finger == -1) return -1;
    const int n = gTouchCount(nullptr);
    for (int i = 0; i < n; i++) if (gGetTouch(i, nullptr).finger == finger) return i;
    return -1;
}

// ---- 9. characters: a position is unscrambled once, not every time somebody asks ---------------------------------
struct Place { void *character; uint32_t raw[8]; V3 at; };
Place gPlaces[1024] = {};
size_t oPlace = 0;
V3 (*orig_GetPos)(void *, const void *) = nullptr;
V3 my_GetPos(void *self, const void *method) {
    if (!self) return orig_GetPos(self, method);
    Place &p = gPlaces[slotFor(self, 0, 1024)];
    const void *raw = &at<uint8_t>(self, oPlace);
    if (p.character != self || memcmp(p.raw, raw, sizeof p.raw) != 0) {
        const V3 v = orig_GetPos(self, method);  // may scramble it anew
        p.character = self;
        memcpy(p.raw, raw, sizeof p.raw);
        p.at = v;
    }
    return p.at;
}

// ---- 10, 11. skill bar and compass: straight to the entry --------------------------------------------------------
struct SkillAt { void *character, *items; int version, id, index; };
SkillAt gSkills[256] = {};
struct { size_t skills, templ, id; } oK = {};
void *(*orig_SkillFor)(void *, int, const void *) = nullptr;
void *my_SkillFor(void *self, int id, const void *method) {
    void *list = self ? at<void *>(self, oK.skills) : nullptr;
    if (!list) return orig_SkillFor(self, id, method);
    List all(list);
    SkillAt &s = gSkills[slotFor(self, (uint32_t) id, 256)];
    auto idAt = [&](int i, bool &bad) {
        void *t = all[i] ? at<void *>(all[i], oK.templ) : nullptr;
        bad = !t;
        return t ? at<int32_t>(t, oK.id) : 0;
    };
    bool bad = false;
    if (s.character == self && s.items == all.items && s.version == all.version && s.id == id && s.index < all.size && idAt(s.index, bad) == id && !bad)
        return all[s.index];
    for (int i = 0; i < all.size; i++) {
        const int have = idAt(i, bad);
        if (bad) return orig_SkillFor(self, id, method);
        if (have == id) { s = {self, all.items, all.version, id, i}; return all[i]; }
    }
    return nullptr;
}
struct { size_t icons, npc, pc, npcId, pcId; } oC = {};
void *(*orig_IconFor)(void *, int, bool, const void *) = nullptr;
void *my_IconFor(void *self, int id, bool npc, const void *method) {
    void *list = self ? at<void *>(self, oC.icons) : nullptr;
    if (!list) return orig_IconFor(self, id, npc, method);
    List all(list);
    for (int i = 0; i < all.size; i++) {
        void *icon = all[i];
        if (!icon) return orig_IconFor(self, id, npc, method);
        void *who = at<void *>(icon, npc ? oC.npc : oC.pc);
        if (who && at<int32_t>(who, npc ? oC.npcId : oC.pcId) == id) return icon;
    }
    return nullptr;
}

// ---- 12, 14. water and moving textures: a value is only sent when it is a new one --------------------------------
struct Written { void *material, *name; int kind; V4 value; double when; };
Written gWritten[256] = {};
int gQuiet = 0;
bool repeated(void *material, void *name, int kind, const V4 &value) {
    if (!living(material)) return false;
    void *native = at<void *>(material, gE.cached);
    Written &w = gWritten[slotFor(native, (uint32_t) (uintptr_t) name + kind, 256)];
    const double now = nowSec();
    if (w.material == native && w.name == name && w.kind == kind && same(w.value, value) && now - w.when < 1.0) return true;
    w = {native, name, kind, value, now};
    return false;
}
std::unordered_map<void *, int> gNameIds;  // only for the names written into the game's code: those never move
int (*gPropertyId)(void *, const void *) = nullptr;
int nameId(void *name) {
    auto it = gNameIds.find(name);
    return it != gNameIds.end() ? it->second : gNameIds[name] = gPropertyId(name, nullptr);
}
void (*orig_SetVector)(void *, void *, V4, const void *) = nullptr;
void (*gSetVectorId)(void *, int, V4, const void *) = nullptr;
void my_SetVector(void *m, void *name, V4 v, const void *method) {
    if (!gQuiet || !name || !living(m)) return orig_SetVector(m, name, v, method);
    if (!repeated(m, name, 1, v)) gSetVectorId(m, nameId(name), v, nullptr);
}
void (*orig_SetOffset)(void *, void *, V2, const void *) = nullptr;
void my_SetOffset(void *m, void *name, V2 v, const void *method) {
    if (gQuiet && name && repeated(m, name, 2, {v.x, v.y, 0, 0})) return;
    orig_SetOffset(m, name, v, method);
}
void (*orig_SetColour)(void *, V4, const void *) = nullptr;
void my_SetColour(void *m, V4 v, const void *method) {
    if (gQuiet && repeated(m, nullptr, 3, v)) return;
    orig_SetColour(m, v, method);
}
#define QUIET_UPDATE(NAME) \
void (*orig_##NAME)(void *, const void *) = nullptr; \
void my_##NAME(void *self, const void *method) { ++gQuiet; orig_##NAME(self, method); --gQuiet; }
QUIET_UPDATE(Water)
QUIET_UPDATE(Scrolling)

// ---- 13. loading: a request goes into the queue without reading every name in it ---------------------------------
// (The game already joins a request to one for the same file that is still waiting.)
struct { size_t tasks, name, type, disposed; void *kTask; const void *ctor; } gLo = {};
void *(*orig_AddTask)(void *, void *, void *, int, int, const void *) = nullptr;
void *my_AddTask(void *self, void *file, void *type, int priority, int kind, const void *method) {
    void *list = self ? at<void *>(self, gLo.tasks) : nullptr;
    if (!list || !file || !type || priority == 2) return orig_AddTask(self, file, type, priority, kind, method);
    List all(list);
    if (all.size < 8) return orig_AddTask(self, file, type, priority, kind, method);
    const int length = at<int32_t>(file, kStrLength);
    for (int i = 0; i < all.size; i++) {
        void *t = all[i], *name = t ? at<void *>(t, gLo.name) : nullptr;
        if (!t || (name && at<int32_t>(name, kStrLength) == length && !at<uint8_t>(t, gLo.disposed) && at<void *>(t, gLo.type) == type &&
                   sameText(name, file))) return orig_AddTask(self, file, type, priority, kind, method);  // joins it
    }
    static const void *insert = findMethod(gA.object_get_class(list), "Insert", 2);
    void *task = insert ? gA.object_new(gLo.kTask) : nullptr;
    if (!task) return orig_AddTask(self, file, type, priority, kind, method);
    void *args[] = {file, type, &priority, &kind}, *exc = nullptr;
    gA.runtime_invoke(gLo.ctor, task, args, &exc);
    if (exc) return orig_AddTask(self, file, type, priority, kind, method);
    int first = 0;
    void *put[] = {&first, task};
    invoke(insert, list, put);
    return task;
}

// ------------------------------------------------------------------------------------------------------------------
void tickRewrites() {
    if (!gE.ok) return;
    tickCleanup();
    if (gShareMaterials) tickMaterials();
    tickScenery();
    static double nextIdle = 0;
    if (due(nextIdle, 5.0))
        for (size_t i = gIdle.size(); i-- > 0;) if (nowSec() - gIdle[i].since > (oftenUsed(gIdle[i].prefab) ? 300 : 60)) dropIdle(i, true);
}

void hookRewrites() {
    if (config().rewritesOff.load() == -1) return;
    if (!findEngine()) return;
    const char *core = "UnityEngine.CoreModule.dll", *ns = "UnityEngine";
    auto hook = [](void *code, void *mine, void *orig, const char *what) { return code && hookFunction(code, mine, (void **) orig, what); };
    void *kComponent = findClassIn(core, ns, "Component"), *kGroup = findClassIn("UnityEngine.UIModule.dll", ns, "CanvasGroup");
    gGetComponent = methodTaking(kComponent, "GetComponent", {"System.Type"});
    gGroupType = typeOf(kGroup);

    void *kPiece = findClass("ModelComponent");
    const bool pieces = findPieces();
    if (pieces && wanted(kMaterials)) {
        void *kRenderer = findClassIn(core, ns, "Renderer"), *kTexture = findClass("TextureComponent");
        gMaterialCrc = (int (*)(void *)) gE.icall("UnityEngine.Material::ComputeCRC_Injected");
        gCopyMaterial = methodTaking(gE.kMaterial, ".ctor", {"UnityEngine.Material"});
        oTextureResource = instOff(kTexture, "textureResource");
        bool ok = gMaterialCrc && gCopyMaterial && oTextureResource && kRenderer && take(gGetSharedMaterial, kRenderer, "get_sharedMaterial", 0) &&
                  take(gSetSharedMaterial, kRenderer, "set_sharedMaterial", 1);
        // the ones that give a piece its own material back first: without them nothing may be shared
        ok = ok && hook(codeOf(kPiece, "refreshColour", 0), (void *) my_PieceColour, &orig_PieceColour, "ModelComponent.refreshColour") &&
             hook(codeOf(kPiece, "set_Transparent", 1), (void *) my_PieceTransparent, &orig_PieceTransparent, "ModelComponent.set_Transparent") &&
             hook(codeOf(kPiece, "destroy", 0), (void *) my_PieceDestroy, &orig_PieceDestroy, "ModelComponent.destroy") &&
             hook(codeOf(kPiece, "checkComplete", 0), (void *) my_PieceComplete, &orig_PieceComplete, "ModelComponent.checkComplete");
        gShareMaterials = ok;
    }
    if (pieces && (wanted(kModels) || gShareMaterials))  // sharing needs to know about new pieces too
        hook(codeOf(kPiece, ".ctor", 5), (void *) my_PieceCtor, &orig_PieceCtor, "ModelComponent..ctor");

    if (wanted(kEffects)) {
        void *t = findClass("CTargetedSpellEffect"), *p = findClass("CProjectileSpellEffect"), *e = findClass("CEmitter"), *l = findClass("CEmitterList");
        void *obj = findClassIn(core, ns, "Object");
        oS = {instOff(t, "m_col1"), instOff(t, "m_particleEmitter"), instOff(t, "m_spellObject"), instOff(p, "m_spellObject"), instOff(e, "m_EmitterObject")};
        gTrailClear = findMethod(findClassIn(core, ns, "TrailRenderer"), "Clear", 0);
        void *c1 = codeOf(p, ".ctor", 8), *c2 = codeOf(p, ".ctor", 7);
        bool ok = t && p && e && l && obj && gTrailClear && c1 && c2 && oS.colour && oS.colour == instOff(p, "m_col1") && oS.emitter && oS.targetedObject &&
                  oS.projectileObject && oS.emitterObject;
        // scaling and tinting first: a reused effect must not get either twice. Putting away comes last.
        ok = ok && hook(codeOf(l, "setScale", 2), (void *) my_EffectScale, &orig_EffectScale, "CEmitterList.setScale") &&
             hook(codeOf(e, "setTintColor", 1), (void *) my_EffectTint, &orig_EffectTint, "CEmitter.setTintColor") &&
             hook(codeOf(methodTaking(obj, "Internal_CloneSingle", {"UnityEngine.Object"})), (void *) my_Clone, &orig_Clone, "Object.Internal_CloneSingle") &&
             hook(codeOf(t, ".ctor", 8), (void *) my_TargetedCtor, &orig_TargetedCtor, "CTargetedSpellEffect..ctor") &&
             hook(codeOf(t, "update", 0), (void *) my_TargetedUpdate, &orig_TargetedUpdate, "CTargetedSpellEffect.update") &&
             hook(c1, (void *) my_Projectile1, &orig_Projectile1, "CProjectileSpellEffect..ctor") &&
             hook(c2, (void *) my_Projectile2, &orig_Projectile2, "CProjectileSpellEffect..ctor 2") &&
             hook(codeOf(t, "Destroy", 0), (void *) my_TargetedDestroy, &orig_TargetedDestroy, "CTargetedSpellEffect.Destroy") &&
             hook(codeOf(p, "Destroy", 0), (void *) my_ProjectileDestroy, &orig_ProjectileDestroy, "CProjectileSpellEffect.Destroy");
    }
    if (wanted(kBones)) {
        void *c = findClass("CMD5_ModelController"), *b = findClass("CKeyBoneInfo");
        oB = {instOff(c, "m_keyBones"), instOff(b, "m_bone_id"), instOff(b, "m_keyBoneTransform")};
        const bool ok = oB.bones && oB.id && oB.transform;
        if (ok) hook(codeOf(c, "getKeyBonePos", 2), (void *) my_BonePos, &orig_BonePos, "getKeyBonePos");
        if (ok) hook(codeOf(c, "getKeyBoneOrientation", 1), (void *) my_BoneTurn, &orig_BoneTurn, "getKeyBoneOrientation");
    }
    oL.gameCamera = instOff(gKG, "m_gameCamera");
    oL.holder = instOff(gKG, "m_gameCameraHolder");
    if (wanted(kLabels)) {
        void *m = findClass("CMD5_Model");
        oL.object = instOff(m, "m_floatyLabelObject"); oL.transform = instOff(m, "m_floatyLabelObjectTransform");
        oL.panel = instOff(m, "m_floatyLabelPanel"); oL.scale = instOff(m, "m_floatyLabelScale");
        oL.active = instOff(m, "m_floatyLabelActive"); oL.yaw = instOff(m, "m_yangle");
        // the distances above are compiled into the game: check that they are still these
        auto *code = static_cast<const float *>(codeOf(m, "setFloatyLabelAngle", 1));
        const float *k = code ? code + 0x418 / 4 : nullptr;
        bool ok = sizeof(void *) == 8 ? sameCode((void *) code, 0, 0, 0x2f8, 0xe3017e39) : k && k[0] == 22.5f && k[1] == 17.5f && k[2] == -17.5f && k[3] == 2.3f && k[4] == -0.8f && k[5] == 0.05f;
        ok = ok && oL.object && oL.transform && oL.panel && oL.scale && oL.active && oL.yaw && oL.gameCamera && oL.holder && gGetComponent && gGroupType &&
             take(gConversation, gKG, "showingConversation", 0) && take(gGetAlpha, kGroup, "get_alpha", 0) && take(gSetAlpha, kGroup, "set_alpha", 1) &&
             hook(codeOf(gKG, "UpdateCamera", 0), (void *) my_CameraUpdate, &orig_CameraUpdate, "CGame.UpdateCamera") &&
             hook((void *) code, (void *) my_LabelTurn, &orig_LabelTurn, "CMD5_Model.setFloatyLabelAngle");
    }
    if (wanted(kScenery) && oL.gameCamera) findScenery();
    {
        void *r = findClass("CResourceManager"), *b = findClass("CBaseResource"), *loc = findClass("ResourceLocator");
        static const char *names[5] = {"m_RigArray", "m_AnimArray", "m_MeshArray", "m_TextureResources", "m_ParticleTemplateArray"};
        bool ok = r && b && loc;
        for (int i = 0; ok && i < 5; i++) ok = (gCl.dicts[i] = instOff(r, names[i])) != 0;
        void *f = ok ? findField(r, names[0]) : nullptr;
        gCl.manager = instOff(gKG, "m_ResourceManager");
        gCl.refs = instOff(b, "m_RefCount");
        void *dict = findClassIn("mscorlib.dll", "System.Collections.Generic", "Dictionary`2");
        for (const char *n : {"_entries", "entries"}) if (!gCl.entries && dict && findField(dict, n)) gCl.entries = kObjFirst + sizeof(void *);
        for (const char *n : {"_count", "count"}) if (!gCl.count && dict && findField(dict, n)) gCl.count = kObjFirst + 2 * sizeof(void *);
        gDispose = ok ? findMethod(r, "Dispose", 2) : nullptr;
        gUnloadUnused = reinterpret_cast<decltype(gUnloadUnused)>(codeOf(loc, "UnloadUnusedResources", 0));
        gUpdateGameFrom = (uintptr_t) codeOf(gKG, "UpdateGame", 0);
        gUpdateGameTo = (uintptr_t) codeOf(gKG, "UpdateCameraInGamePC", 0);  // the next function
        gCl.ok = wanted(kCleanup) && ok && f && gCl.manager && gCl.refs && gCl.entries && gCl.count && gDispose && gUnloadUnused &&
                 gUpdateGameTo > gUpdateGameFrom && gUpdateGameTo - gUpdateGameFrom < 0x4000;
        void *screens = findClass("GUIManager");
        gNextScreenFrom = (uintptr_t) codeOf(screens, "gotoNextScreen", 0);
        gNextScreenTo = (uintptr_t) codeOf(screens, "IsDailyRewardPopupActive", 0);  // the next function
        if (!gNextScreenFrom || gNextScreenTo < gNextScreenFrom || gNextScreenTo - gNextScreenFrom > 0x5000) gNextScreenFrom = gNextScreenTo = 0;
        if (gCl.ok) hook(codeOf(gKG, "ScreenFinishedLoading", 1), (void *) my_ScreenFinished, &orig_ScreenFinished, "CGame.ScreenFinishedLoading");
        hook(codeOf(gKG, "CleanupAssets", 0), (void *) my_Cleanup, &orig_Cleanup, "CGame.CleanupAssets");
    }
    if (wanted(kTouch)) {
        void *in = findClassIn("UnityEngine.InputLegacyModule.dll", ns, "Input");
        const bool ok = in && take(gTouchCount, in, "get_touchCount", 0) && take(gGetTouch, in, "GetTouch", 1) &&
                        take(gFrameCount, findClassIn(core, ns, "Time"), "get_frameCount", 0);
        if (ok) hook(codeOf(in, "get_touches", 0), (void *) my_Touches, &orig_Touches, "Input.get_touches");
        if (ok) hook(codeOf(findClass("CUtilities"), "getTouchWithFingerID", 1), (void *) my_TouchFor, &orig_TouchFor, "getTouchWithFingerID");
    }
    void *kChar = findClass("CCharacter");
    if (wanted(kEntities)) {
        oPlace = instOff(kChar, "m_position");
        if (oPlace) hook(codeOf(kChar, "GetPos", 0), (void *) my_GetPos, &orig_GetPos, "CCharacter.GetPos");
    }
    if (wanted(kSkills)) {
        void *s = findClass("CSkill"), *f = s ? findField(s, "m_skillTemplate") : nullptr, *t = nullptr;
        const size_t n = gA.image_get_class_count(gGame);
        const std::string type = f ? typeName(gA.field_get_type(f)) : "";
        for (size_t i = 0; i < n && !t; i++) {
            void *k = gA.image_get_class(gGame, i);
            if (k && strcmp(gA.class_get_name(k), "SkillTemplate") == 0 && type == std::string(gA.class_get_namespace(k)) + ".SkillTemplate") t = k;
        }
        oK = {instOff(kChar, "m_Skills"), instOff(s, "m_skillTemplate"), 0};
        void *it = nullptr;
        for (void *k = t; k && !oK.id; k = gA.class_get_parent(k), it = nullptr)  // the number at the place the game compares
            while (void *g = gA.class_get_fields(k, &it))
                if (!(gA.field_get_flags(g) & kFieldStatic) && (size_t) gA.field_get_offset(g) == AT(0x54, 0x70)) oK.id = AT(0x54, 0x70);
        auto *code = static_cast<const uint32_t *>(codeOf(kChar, "getSkillForID", 1));
        const bool ok = code && (sizeof(void *) == 8 ? sameCode((void *) code, 0, 0, 0xb0, 0x7133d5c6) : code[0xa8 / 4] == 0xe5950054) && oK.skills && oK.templ && oK.id;  // ldr r0, [r5, #0x54]
        if (ok) hook((void *) code, (void *) my_SkillFor, &orig_SkillFor, "CCharacter.getSkillForID");
    }
    if (wanted(kCompass)) {
        void *c = findClass("HUDCompass"), *i = findClass("CHUDIconNew");
        auto *code = static_cast<const uint32_t *>(codeOf(c, "GetIconForServerID", 2));
        oC = {instOff(c, "m_compassIconsHUD"), instOff(i, "m_basicNPC"), instOff(i, "m_basicPC"), instOff(findClass("CBasicNPC"), "m_serverID"), AT(0x10, 0x20)};
        const bool ok = code && oC.icons && oC.npc && oC.pc && oC.npcId == AT(0x50, 0x60) &&
                        (sizeof(void *) == 8 ? sameCode((void *) code, 0, 0, 0xc4, 0x264f1539) : code[0xb0 / 4] == 0xe5900050 && code[0xd0 / 4] == 0xe5900010);
        if (ok) hook((void *) code, (void *) my_IconFor, &orig_IconFor, "HUDCompass.GetIconForServerID");
    }
    if (wanted(kWater)) {
        gPropertyId = reinterpret_cast<decltype(gPropertyId)>(codeOf(findClassIn(core, ns, "Shader"), "PropertyToID", 1));
        gSetVectorId = reinterpret_cast<decltype(gSetVectorId)>(codeOf(methodTaking(gE.kMaterial, "SetVector", {"System.Int32", "UnityEngine.Vector4"})));
        bool ok = gPropertyId && gSetVectorId &&
                  hook(codeOf(methodTaking(gE.kMaterial, "SetVector", {"System.String", "UnityEngine.Vector4"})), (void *) my_SetVector, &orig_SetVector, "Material.SetVector") &&
                  hook(codeOf(methodTaking(gE.kMaterial, "SetTextureOffset", {"System.String", "UnityEngine.Vector2"})), (void *) my_SetOffset, &orig_SetOffset, "Material.SetTextureOffset") &&
                  hook(codeOf(gE.kMaterial, "set_color", 1), (void *) my_SetColour, &orig_SetColour, "Material.set_color");
        if (ok) hook(codeOf(findClass("WaterPlusScript"), "Update", 0), (void *) my_Water, &orig_Water, "WaterPlusScript.Update");
        if (ok) hook(codeOf(findClass("ScrollingTexture"), "Update", 0), (void *) my_Scrolling, &orig_Scrolling, "ScrollingTexture.Update");
    }
    if (wanted(kLoading)) {
        void *m = findClass("CBGLoadingTaskManager");
        gLo.kTask = findClass("CBGLoadingTask");
        gLo.tasks = instOff(m, "m_BGLoadingTasks");
        gLo.name = instOff(gLo.kTask, "m_filename");
        gLo.type = instOff(gLo.kTask, "m_objectType");
        gLo.disposed = instOff(gLo.kTask, "<Disposed>k__BackingField");
        gLo.ctor = gLo.kTask ? findMethod(gLo.kTask, ".ctor", 4) : nullptr;
        const bool ok = m && gLo.tasks && gLo.name && gLo.type && gLo.disposed && gLo.ctor;
        if (ok) hook(codeOf(m, "AddTask", 4), (void *) my_AddTask, &orig_AddTask, "CBGLoadingTaskManager.AddTask");
    }
}

#else
void hookRewrites() {}
void tickRewrites() {}
#endif
