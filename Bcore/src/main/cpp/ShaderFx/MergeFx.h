// Celtic Heroes 6.17: one renderer for a character's armour, clothes and skin instead of one for each piece.
// All corners go into one mesh; every piece stays a part of it with its own material, so textures, colours and shapes
// are the same. The engine then moves the bones, works out the bounds and bends the corners once per character.
// The game's own pieces stay as they are, only switched off. The moment one of them changes (new gear, hidden, fading)
// they are switched on again and the merged one goes; when it is quiet again a new one is made.
// Weapons, shields and pieces that never bend come along when that saves a draw; hiding one only shortens the draw it is in.
// Left out: see-through pieces (their drawing order matters), mounts, pets, and characters shown in menus.
// Included by WorldFx.cpp after RigidFx.h; "merge" in rewrites_off (config.txt) turns it off.
#if defined(__arm__) || defined(__aarch64__)

constexpr int kMerge = 1 << 27;
struct BoneW { float w[4]; int32_t b[4]; };  // UnityEngine.BoneWeight
struct {
    void *kMesh = nullptr, *kObject = nullptr, *kInstance = nullptr, *kWeight = nullptr, *kBone = nullptr, *kMatrix = nullptr, *animationType = nullptr;
    size_t instanceSize = 0, atMesh = 0, atPart = 0, atTransform = 0, primary = 0;
    const void *combine = nullptr, *meshCtor = nullptr, *weights = nullptr, *setWeights = nullptr, *setPoses = nullptr, *readable = nullptr, *subs = nullptr;
    const void *has = nullptr, *colours = nullptr, *id = nullptr, *enable = nullptr, *materials = nullptr, *offscreen = nullptr, *setOffscreen = nullptr;
    const void *objectCtor = nullptr, *setLayer = nullptr, *culling = nullptr, *setCulling = nullptr, *upload = nullptr;
    bool (*isVisible)(void *, const void *) = nullptr;
    const void *filterMesh = nullptr, *getSub = nullptr, *setSub = nullptr, *box = nullptr, *setBox = nullptr, *toLocal = nullptr;
    size_t atCount = 0;       // SubMeshDescriptor.indexCount
    bool ok = false, weapons = false;
} gMg;
#include "PageFx.h"
struct MergedPart { void *piece, *renderer, *material; };
struct Range { alignas(8) uint8_t v[48]; };  // UnityEngine.Rendering.SubMeshDescriptor
// A weapon or another piece the game hides now and then. It is the last one of the draw it shares: hidden, that draw is shorter.
struct Weapon { size_t part; int32_t draw, count; Range whole; bool off; };
struct Merged {
    void *keep = nullptr;  // handle of an array that holds on to everything below
    void *model = nullptr, *skeleton = nullptr, *object = nullptr, *renderer = nullptr, *mesh = nullptr;
    std::vector<MergedPart> parts;
    Joined joined;                 // parts drawn together (PageFx.h)
    std::vector<uint32_t> looks;   // check sums of the materials of those with a page
    std::vector<void *> directMaterials;  // the engine's material of each of joined.direct
    std::vector<Weapon> weapons;
    bool stale = false, old = false;  // old: made before the pages or the direct groups were turned on or off
    bool grouped() const { return !joined.packed.empty() || !joined.direct.empty(); }
    size_t next = 0;
};
struct WaitingModel { void *handle; double when; int tries; };
std::unordered_map<void *, WaitingModel> gMergeWaiting;   // by model
std::unordered_map<void *, Merged *> gMergedPieces;       // by piece
std::vector<Merged *> gMerged;
std::unordered_set<void *> gOnAndOff;  // pieces the game hides now and then (weapons, off-hand)

void mergedLookChanged(void *piece) {  // its material was changed in place: a page has a copy of it
    auto it = gMergedPieces.find(piece);
    if (it != gMergedPieces.end() && !it->second->joined.packed.empty()) it->second->stale = true;
}
void mergeLater(void *model, double wait, int tries) {
    if (!gMg.ok || !model) return;
    auto it = gMergeWaiting.find(model);
    if (it != gMergeWaiting.end()) {
        if (gE.handleTarget(it->second.handle) == model) {
            it->second.when = std::max(it->second.when, nowSec() + wait);
            it->second.tries = std::max(it->second.tries, tries);
            return;
        }
        gE.handleFree(it->second.handle);
        gMergeWaiting.erase(it);
    }
    if (gMergeWaiting.size() < 1000) gMergeWaiting[model] = {gE.weakHandle(model, false), nowSec() + wait, tries};
}

// the engine lists what a skeleton's visibility depends on when this setting changes: let it make that list again
void listAgain(void *model) {
    void *object = at<void *>(model, gMg.primary);
    if (!living(object)) return;
    void *args[] = {gMg.animationType}, *animation = invoke(gRg.component, object, args);
    if (!living(animation)) return;
    int32_t was = valueOf<int32_t>(gMg.culling, animation, 0), always = 0;
    if (was == 0) return;
    setOn(gMg.setCulling, animation, &always);
    setOn(gMg.setCulling, animation, &was);
}
void setEnabled(void *renderer, bool on) {
    uint8_t v = on;
    if (living(renderer)) setOn(gMg.enable, renderer, &v);
}
void unmerge(size_t index, bool again) {
    Merged *m = gMerged[index];
    gMerged[index] = gMerged.back();
    gMerged.pop_back();
    const bool alive = living(m->skeleton);
    if (alive) for (const MergedPart &p : m->parts) setEnabled(p.renderer, true);
    setEnabled(m->renderer, false);
    for (const MergedPart &p : m->parts) {
        auto it = gMergedPieces.find(p.piece);
        if (it != gMergedPieces.end() && it->second == m) gMergedPieces.erase(it);
    }
    if (living(m->object)) gE.destroy(m->object, nullptr);
    if (living(m->mesh)) gE.destroy(m->mesh, nullptr);
    for (Page *p : m->joined.pages) dropPage(p);
    if (alive) {
        listAgain(m->model);
        if (again) mergeLater(m->model, 4.0, 3);
    }
    gE.handleFree(m->keep);
    delete m;
}

bool setMaterials(const std::vector<MergedPart> &parts, void *renderer) {
    void *array = gE.arrayNew(gE.kMaterial, parts.size());
    if (!array) return false;
    for (size_t i = 0; i < parts.size(); i++) {
        void *used = invoke(gRg.material, parts[i].renderer);
        if (!living(used) || valueOf<int32_t>(gRg.queue, used, 9999) > 2500) return false;
        setRef(array, kArrData + i * sizeof(void *), used);
    }
    setOn(gMg.materials, renderer, array);
    return true;
}

void showWeapon(Merged *m, Weapon &w, bool on) {
    Range r = w.whole;
    if (!on) at<int32_t>(r.v, gMg.atCount) -= w.count;
    int32_t flags = 1 | 2 | 8;  // nothing to check, and the bounds stay
    void *args[] = {&w.draw, &r, &flags};
    invoke(gMg.setSub, m->mesh, args);
    w.off = !on;
}

struct Candidate {
    void *piece, *renderer, *mesh, *bones, *poses, *material;
    int corners, slots, first, firstSlot;
    bool coloured;
    void *filter;    // of a piece that never bends (RigidFx.h), and the only bone it hangs on
    int only;
    bool weapon;
    void *itsMesh() const { return filter ? invoke(gMg.filterMesh, filter) : invoke(gRg.mesh, renderer); }
};
template<typename T>
bool near(const T &a, const T &b, float by) {
    const auto *x = reinterpret_cast<const float *>(&a), *y = reinterpret_cast<const float *>(&b);
    for (size_t i = 0; i < sizeof(T) / sizeof(float); i++) if (!(std::fabs(x[i] - y[i]) <= by)) return false;
    return true;
}

// Putting one character together takes up to 45 ms, so it is done in steps, a few milliseconds of them a frame. Until the
// last step the game's own pieces are drawn; if one of them changes in between, the work is thrown away and starts again later.
enum MergeStep { kDoCollect, kDoMatch, kDoCombine, kDoColours, kDoWeights, kDoBones, kDoSetBones, kDoJoin, kDoUpload, kDoObject, kDoShow, kMergeSteps };
constexpr const char *kStepNames[] = {"collecting", "matching", "combining", "colours", "weights", "bones", "setting bones", "textures", "upload", "new object", "showing"};
constexpr double kMergeBudget = 0.0025;  // seconds a frame; a step that takes longer is the only one of its frame
double gStepWorst[kMergeSteps] = {};
struct MergeJob {
    enum Result { kMore, kDone, kAgain };
    struct Slot { void *bone; const M4 *pose; };
    void *hold = nullptr, *handle = nullptr;  // everything made or looked at here is held by this array
    size_t held = 0, room = 0;
    void *model = nullptr, *skeleton = nullptr, *mesh = nullptr, *weights = nullptr, *bones = nullptr, *poses = nullptr, *object = nullptr, *renderer = nullptr;
    size_t loose = 0, looseEnd = 0;  // held only while working
    int step = kDoCollect, tries = 0, listed = 0;
    std::vector<Candidate> c;
    V3 place = {}, size = {};
    V4 turn = {};
    int32_t layer = -1, shadows = -1;
    int corners = 0, slots = 0;
    size_t n = 0;
    bool counted = true;
    int mode = 0;
    std::vector<Slot> kept;
    std::vector<int> to;
    std::vector<void *> looks;
    JoinJob join;
    bool joined = false;
    std::vector<Look> seen;  // for the weapons
    void *textures = nullptr;
    size_t matched = 0;

    void *keep(void *o) {
        if (held < room) setRef(hold, kArrData + held++ * sizeof(void *), o);
        return o;
    }
    void drop() {  // nothing of it is shown
        join.leave();
        if (living(object)) gE.destroy(object, nullptr);
        if (living(mesh)) gE.destroy(mesh, nullptr);
        if (handle) gE.handleFree(handle);
        handle = nullptr;
    }
    Result fail(const char *why) {
        gMg.ok = false;
        return kDone;
    }
    bool unchanged() const {
        if (!living(skeleton) || List(at<void *>(model, oP.components)).size != listed) return false;  // or a piece came or went
        for (const Candidate &x : c) {
            if (at<uint8_t>(x.piece, oP.noLonger) || !at<uint8_t>(x.piece, oP.finished) || at<uint8_t>(x.piece, oP.hidden) || at<uint8_t>(x.piece, oP.alwaysHidden) ||
                at<uint8_t>(x.piece, oP.transparent) || at<void *>(x.piece, oP.renderer) != x.renderer || !living(x.renderer) || !living(x.mesh) || gMergedPieces.count(x.piece)) return false;
        }
        return true;
    }
    Result run() {
        if (step > kDoCollect && !unchanged()) return kAgain;
        if (step > kDoCombine && !living(mesh)) return kAgain;  // nothing shows it yet: the game's cleanup of unused assets may take it
        switch (step) {
            case kDoCollect: return collect();
            case kDoMatch: return match();
            case kDoCombine: return combine();
            case kDoColours: return colours();
            case kDoWeights: return readWeights();
            case kDoBones: return mapBones();
            case kDoSetBones: return setBones();
            case kDoJoin: return joinSome();
            case kDoUpload: { uint8_t no = 0; setOn(gMg.upload, mesh, &no); return next(); }
            case kDoObject: return makeObject();
            default: return show();
        }
    }
    Result next() { step++; return kMore; }

    Result collect() {
        skeleton = at<void *>(model, oP.skeleton);
        List all(at<void *>(model, oP.components));
        if (!living(skeleton) || all.size < 2 || all.size > 64) return kDone;
        listed = all.size;
        room = 14 + (size_t) all.size * 8;
        hold = gE.arrayNew(gMg.kObject, room);
        handle = hold ? gA.gchandle_new(hold, false) : nullptr;
        if (!handle) return kDone;
        keep(model);
        for (int i = 0; i < all.size; i++) {
            void *p = all[i];
            if (!p || at<uint8_t>(p, oP.noLonger)) continue;
            if (gMergedPieces.count(p)) return kDone;
            if (!at<uint8_t>(p, oP.finished)) return kAgain;
            void *thing = at<void *>(p, oP.object);
            if (living(thing) && living(at<void *>(p, oP.renderer)) && !at<uint8_t>(p, oP.hidden) && !at<uint8_t>(p, oP.alwaysHidden) &&
                valueOf<int32_t>(gRg.layer, thing, gRg.inspection) == gRg.inspection) return kDone;
        }
        for (int i = 0; i < all.size; i++) if (all[i] && !gOnAndOff.count(all[i]) && !isRigid(all[i])) take(all[i], false);
        const size_t bent = c.size();
        if (bent && gMg.weapons && pagesWanted()) for (int i = 0; i < all.size; i++) if (all[i] && (gOnAndOff.count(all[i]) || isRigid(all[i]))) take(all[i], true);
        if (bent == 0 || c.size() < 2) return kDone;
        if (c.size() > bent) {
            textures = keep(gE.arrayNew(gMg.kObject, c.size() * 3));
            if (!textures) return kDone;
        }
        return next();
    }
    void take(void *p, bool weapon) {
        if (at<uint8_t>(p, oP.noLonger)) return;
        void *thing = at<void *>(p, oP.object), *r = at<void *>(p, oP.renderer), *material = at<void *>(p, oP.material);
        if (at<uint8_t>(p, oP.hidden) || at<uint8_t>(p, oP.alwaysHidden) || at<uint8_t>(p, oP.transparent) || !living(thing) || !living(r) || !living(material)) return;
        const bool stiff = weapon && isRigid(p);
        if (!stiff && gA.object_get_class(r) != gRg.skinned) return;
        void *used = invoke(gRg.material, r), *shader = living(used) ? invoke(gRg.shader, used) : nullptr;
        if (!living(shader)) return;
        if (valueOf<int32_t>(gRg.queue, used, 9999) > 2500) return;
        if (!rigidShader(monoString(invoke(gRg.name, shader)))) return;
        void *filter = nullptr;
        if (stiff) {
            void *type[] = {gRg.filterType};
            filter = invoke(gRg.component, thing, type);
            if (!living(filter)) return;
        }
        void *itsMesh = filter ? invoke(gMg.filterMesh, filter) : invoke(gRg.mesh, r);
        if (!living(itsMesh) || !valueOf<uint8_t>(gMg.readable, itsMesh, 0) || valueOf<int32_t>(gMg.subs, itsMesh, 0) != 1) return;
        void *modifier[] = {gRg.modifierType};
        const int32_t itsLayer = valueOf<int32_t>(gRg.layer, thing, gRg.inspection), itsShadows = at<uint8_t>(p, oP.shadows) ? 1 : 0;
        if (living(invoke(gRg.component, thing, modifier))) return;
        void *t = gE.transformOf(thing, nullptr), *parent = gE.parentOf(t, nullptr);
        if (!living(parent)) return;
        void *itsBones = nullptr, *itsPoses = invoke(gRg.poses, itsMesh);
        int only = -1, some = 0;
        if (stiff) {  // it hangs on its bone; all the others of its mesh move nothing
            const RigidMesh *m = rigidMesh(itsMesh);
            some = itsPoses ? at<int32_t>(itsPoses, kArrLength) : 0;
            if (!m || some != m->poses || itsLayer != layer || itsShadows != shadows || !hangsUnder(parent, skeleton)) return;
            itsBones = gE.arrayNew(gMg.kBone, some);
            if (!itsBones) return;
            for (int b = 0; b < some; b++) setRef(itsBones, kArrData + b * sizeof(void *), parent);
            only = m->bone;
        } else {
            if (at<void *>(parent, gE.cached) != at<void *>(skeleton, gE.cached)) return;
            const V3 itsPlace = gE.localPosition(t, nullptr), itsSize = gE.localScale(t, nullptr);
            const V4 itsTurn = gE.localRotation(t, nullptr);
            if (layer < 0) { layer = itsLayer; shadows = itsShadows; place = itsPlace; size = itsSize; turn = itsTurn; }
            if (itsLayer != layer || itsShadows != shadows || !near(itsPlace, place, 1e-4f) || !near(itsSize, size, 1e-4f) || !near(itsTurn, turn, 1e-4f)) return;
            itsBones = invoke(gRg.bones, r);
            some = itsBones ? at<int32_t>(itsBones, kArrLength) : 0;
        }
        if (!itsPoses || some < 1 || at<int32_t>(itsPoses, kArrLength) != some) return;
        for (int b = 0; b < some; b++) if (!living(at<void *>(itsBones, kArrData + b * sizeof(void *)))) return;
        int32_t colour = 3;  // VertexAttribute.Color
        void *asked[] = {&colour}, *has = invoke(gMg.has, itsMesh, asked);
        c.push_back({p, r, itsMesh, itsBones, itsPoses, material, valueOf<int32_t>(gRg.corners, itsMesh, 0), some, 0, 0, has && at<uint8_t>(has, kObjFirst), filter, only, weapon});
        keep(p); keep(r); keep(itsMesh); keep(itsBones); keep(itsPoses); keep(filter);
    }
    // A weapon comes along only if it can be drawn together with another piece, one for each such draw.
    Result match() {
        if (textures) {
            if (matched < c.size()) {
                seen.emplace_back();
                void *used = invoke(gRg.material, c[matched].renderer);
                if (!living(used) || !lookOf(used, seen.back(), textures, (int) matched * 3)) seen.back().same.clear();
                matched++;
                return kMore;
            }
            std::vector<Candidate> with;
            std::vector<std::string> looksTaken;
            for (size_t i = 0; i < c.size(); i++) {
                const std::string &same = seen[i].same;
                if (c[i].weapon) {
                    bool another = false;
                    for (size_t k = 0; k < c.size() && !same.empty(); k++) another = another || (!c[k].weapon && seen[k].same == same);
                    if (!another || std::find(looksTaken.begin(), looksTaken.end(), same) != looksTaken.end()) continue;
                    looksTaken.push_back(same);
                }
                with.push_back(c[i]);
            }
            c.swap(with);
            seen.clear();
        }
        for (; n < c.size() && corners + c[n].corners < 65000; n++) {
            c[n].first = corners;
            c[n].firstSlot = slots;
            corners += c[n].corners;
            slots += c[n].slots;
        }
        c.resize(n);
        if (n < 2) return kDone;
        return next();
    }
    Result combine() {
        mesh = keep(gA.object_new(gMg.kMesh));
        invoke(gMg.meshCtor, mesh);
        void *instances = gE.arrayNew(gMg.kInstance, n);
        if (!living(mesh) || !instances) return fail("no new mesh");
        for (size_t i = 0; i < n; i++) {
            const size_t o = kArrData + i * gMg.instanceSize;
            at<int32_t>(instances, o + gMg.atMesh) = valueOf<int32_t>(gMg.id, c[i].mesh, 0);
            at<int32_t>(instances, o + gMg.atPart) = 0;
            for (int d = 0; d < 4; d++) at<float>(instances, o + gMg.atTransform + d * 5 * sizeof(float)) = 1;
        }
        uint8_t no = 0;
        void *args[] = {instances, &no, &no, &no};
        invoke(gMg.combine, mesh, args);
        if (valueOf<int32_t>(gRg.corners, mesh, 0) != corners || valueOf<int32_t>(gMg.subs, mesh, 0) != (int) n) return fail("the engine's mesh has other corners");
        return next();
    }
    Result colours() {  // a piece without colours of its own is drawn as white: so it has to be in the merged one
        bool mixed = false;
        for (const Candidate &x : c) mixed = mixed || x.coloured != c[0].coloured;
        if (!mixed) return next();
        void *all = invoke(gMg.colours, mesh);
        if (!all || at<int32_t>(all, kArrLength) != corners) return fail("no colours");
        for (const Candidate &x : c) if (!x.coloured)
            for (int v = 0; v < x.corners; v++) if (at<uint32_t>(all, kArrData + (x.first + v) * 4) != 0xffffffffu) return fail("other colours");
        return next();
    }
    Result readWeights() {
        loose = held;
        weights = keep(invoke(gMg.weights, mesh));
        if (!weights || at<int32_t>(weights, kArrLength) != corners) return fail("no bone weights");
        return next();
    }
    Result mapBones() {  // the same bone in several pieces becomes one
        auto *w = &at<BoneW>(weights, kArrData);
        bool plain = true, full = true;  // are the engine's bone numbers those of the whole mesh or of each piece?
        for (const Candidate &x : c) for (int v = x.first; v < x.first + x.corners; v++) {
            float sum = 0;
            for (int k = 0; k < 4; k++) {
                if (w[v].w[k] <= 0) continue;
                sum += w[v].w[k];
                const int b = w[v].b[k];
                counted = counted && b >= x.firstSlot && b < x.firstSlot + x.slots;
                plain = plain && b >= 0 && b < x.slots;
            }
            full = full && sum > 0.97f && sum < 1.03f;
        }
        if (!full || (!counted && !plain)) return fail("bone weights not understood");
        to.resize((size_t) slots);
        for (const Candidate &x : c) for (int b = 0; b < x.slots; b++) {
            if (x.only >= 0 && b != x.only) continue;  // filled in below
            void *bone = at<void *>(x.bones, kArrData + b * sizeof(void *));
            const M4 *pose = &at<M4>(x.poses, kArrData + b * sizeof(M4));
            float scale = 0;
            for (float f : pose->v) scale = std::max(scale, std::fabs(f));
            size_t s = 0;
            while (s < kept.size() && !(at<void *>(kept[s].bone, gE.cached) == at<void *>(bone, gE.cached) && near(*kept[s].pose, *pose, scale * 1e-5f))) s++;
            if (s == kept.size()) kept.push_back({bone, pose});
            to[(size_t) (x.firstSlot + b)] = (int) s;
        }
        for (const Candidate &x : c) if (x.only >= 0) for (int b = 0; b < x.slots; b++) to[(size_t) (x.firstSlot + b)] = to[(size_t) (x.firstSlot + x.only)];
        for (const Candidate &x : c) for (int v = x.first; v < x.first + x.corners; v++) for (int k = 0; k < 4; k++)
            w[v].b[k] = w[v].w[k] > 0 ? to[(size_t) (counted ? w[v].b[k] : w[v].b[k] + x.firstSlot)] : 0;
        bones = keep(gE.arrayNew(gMg.kBone, kept.size()));
        poses = keep(gE.arrayNew(gMg.kMatrix, kept.size()));
        if (!bones || !poses) return fail("no memory");
        for (size_t s = 0; s < kept.size(); s++) {
            setRef(bones, kArrData + s * sizeof(void *), kept[s].bone);
            at<M4>(poses, kArrData + s * sizeof(M4)) = *kept[s].pose;
        }
        looseEnd = held;
        return next();
    }
    Result setBones() {
        setOn(gMg.setPoses, mesh, poses);
        setOn(gMg.setWeights, mesh, weights);
        void *now = invoke(gRg.poses, mesh);
        if (!now || at<int32_t>(now, kArrLength) != (int) kept.size()) return fail("the bones were not taken");
        return next();
    }
    Result joinSome() {
        if (looks.empty()) {
            std::vector<std::pair<int, int>> ranges;
            for (const Candidate &x : c) {
                looks.push_back(keep(invoke(gRg.material, x.renderer)));
                if (!living(looks.back())) return kAgain;
                ranges.push_back({x.first, x.corners});
            }
            mode = joinMode();
            if (!join.begin(mesh, looks, ranges, corners)) return next();
            return kMore;
        }
        const int r = join.step();
        if (r == JoinJob::kMore) return kMore;
        joined = r == JoinJob::kJoined;
        return next();
    }
    // Many stiff pieces are stored a hundred times too big and made small by their bone: the character's box has to have them
    // where and as big as they are drawn, or it is never out of view.
    bool fitBox(void *t) {
        bool stiff = false;
        for (const Candidate &x : c) stiff = stiff || x.only >= 0;
        if (!stiff) return true;
        void *box = invoke(gMg.toLocal, t);
        if (!box) return false;
        const M4 local = at<M4>(box, kObjFirst);
        struct Box { float centre[3], half[3]; } all = {};
        float lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
        for (const Candidate &x : c) {
            void *its = living(x.mesh) ? invoke(gMg.box, x.mesh) : nullptr;
            if (!its) return false;
            Box b = at<Box>(its, kObjFirst);
            if (x.only >= 0) {
                void *bone = invoke(gRg.world, at<void *>(x.bones, kArrData + x.only * sizeof(void *)));
                if (!bone) return false;
                const M4 m = local * at<M4>(bone, kObjFirst) * at<M4>(x.poses, kArrData + x.only * sizeof(M4));
                const Box was = b;
                for (int i = 0; i < 3; i++) {
                    b.centre[i] = m.v[12 + i];
                    b.half[i] = 0;
                    for (int k = 0; k < 3; k++) { b.centre[i] += m.v[k * 4 + i] * was.centre[k]; b.half[i] += std::fabs(m.v[k * 4 + i]) * was.half[k]; }
                }
            }
            for (int i = 0; i < 3; i++) { lo[i] = std::min(lo[i], b.centre[i] - b.half[i]); hi[i] = std::max(hi[i], b.centre[i] + b.half[i]); }
        }
        for (int i = 0; i < 3; i++) {
            if (!(hi[i] >= lo[i] && hi[i] - lo[i] < 1e6f)) return false;
            all.centre[i] = (lo[i] + hi[i]) / 2;
            all.half[i] = (hi[i] - lo[i]) / 2;
        }
        setOn(gMg.setBox, mesh, &all);
        return true;
    }
    Result makeObject() {
        object = keep(gA.object_new(gE.kGameObject));
        invoke(gMg.objectCtor, object);
        if (!living(object)) return fail("no new object");
        void *t = gE.transformOf(object, nullptr);
        gE.setParent(t, skeleton, nullptr);
        gE.setLocalPosition(t, place, nullptr);
        gE.setLocalRotation(t, turn, nullptr);
        gE.setLocalScale(t, size, nullptr);
        if (!fitBox(t)) return kAgain;
        setOn(gMg.setLayer, object, &layer);
        renderer = keep(addTo(object, gRg.skinnedType));
        if (!living(renderer)) return fail("no new renderer");
        setEnabled(renderer, false);
        setOn(gRg.setMesh, renderer, mesh);
        setOn(gRg.setBones, renderer, bones);
        uint8_t no = 0, offscreen = valueOf<uint8_t>(gMg.offscreen, c[0].renderer, 0);
        setOn(gRg.setShadows, renderer, &shadows);
        setOn(gRg.setReceive, renderer, &no);
        setOn(gMg.setOffscreen, renderer, &offscreen);
        return next();
    }
    Result show() {  // all at once: the new one on, the game's own off
        if (!living(object) || !living(renderer) || !living(mesh)) return kAgain;
        for (size_t i = 0; i < n; i++) {
            void *used = invoke(gRg.material, c[i].renderer), *its = c[i].itsMesh();
            if (!living(used) || !living(its) || !living(looks[i]) || at<void *>(used, gE.cached) != at<void *>(looks[i], gE.cached) || at<void *>(its, gE.cached) != at<void *>(c[i].mesh, gE.cached) ||
                valueOf<int32_t>(gRg.layer, at<void *>(c[i].piece, oP.object), -1) != layer) return kAgain;
        }
        if (joined) for (size_t k = 0; k < join.out.packed.size(); k++) if ((uint32_t) gMaterialCrc(at<void *>(looks[join.out.packed[k]], gE.cached)) != join.crcs[join.out.packed[k]]) return kAgain;
        auto *m = new Merged{handle, model, skeleton, object, renderer, mesh, {}};
        for (const Candidate &x : c) m->parts.push_back({x.piece, x.renderer, at<void *>(x.piece, oP.material)});
        bool good = true;
        if (joined) {
            void *array = gE.arrayNew(gE.kMaterial, join.out.materials.size());
            good = array != nullptr;
            for (size_t i = 0; good && i < join.out.materials.size(); i++) setRef(array, kArrData + i * sizeof(void *), join.out.materials[i]);
            if (good) setOn(gMg.materials, renderer, array);
            for (int i : join.out.packed) m->looks.push_back(join.crcs[i]);
            for (int i : join.out.direct) m->directMaterials.push_back(at<void *>(looks[i], gE.cached));
        } else good = setMaterials(m->parts, renderer);
        if (!good) { delete m; return kAgain; }
        if (joined) { m->joined = join.out; join.out = {}; }
        m->old = mode != joinMode();
        for (size_t i = 0; i < n; i++) if (c[i].weapon) {
            Weapon w = {i, (int32_t) i, 0, {}, false};
            if (joined) for (size_t d = 0; d < join.draws.size(); d++) if (join.draws[d].back() == (int) i) w.draw = (int32_t) d;
            int32_t none = 0;
            void *own[] = {&none}, *shared[] = {&w.draw}, *a = invoke(gMg.getSub, c[i].mesh, own), *b = invoke(gMg.getSub, mesh, shared);
            if (!a || !b) { gMg.weapons = false; break; }  // then it is like any other piece, and left out from now on
            memcpy(&w.whole, &at<uint8_t>(b, kObjFirst), sizeof w.whole);
            w.count = at<int32_t>(a, kObjFirst + gMg.atCount);
            if (w.count > 0 && w.count <= at<int32_t>(w.whole.v, gMg.atCount)) m->weapons.push_back(w);
        }
        setEnabled(renderer, true);
        for (const MergedPart &p : m->parts) {
            setEnabled(p.renderer, false);
            gMergedPieces[p.piece] = m;
        }
        listAgain(model);
        gMerged.push_back(m);
        for (size_t i = loose; i < looseEnd; i++) setRef(hold, kArrData + i * sizeof(void *), nullptr);  // weights and poses: the engine has its own
        handle = nullptr;  // now the merged one's
        object = mesh = nullptr;
        return kDone;
    }
};
MergeJob *gMergeJob = nullptr;
void workOnMerge() {
    const double from = nowSec();
    double now = from;
    void *volatile onStack = nullptr;  // the collector looks here, not into the job: until its first step holds the model
    if (!gMergeJob) {
        for (auto it = gMergeWaiting.begin(); it != gMergeWaiting.end(); ++it) {
            if (it->second.when > now) continue;
            const WaitingModel w = it->second;
            gMergeWaiting.erase(it);
            void *model = gE.handleTarget(w.handle);
            gE.handleFree(w.handle);
            if (!model) break;
            gMergeJob = new MergeJob;
            gMergeJob->model = model;
            onStack = model;
            gMergeJob->tries = w.tries;
            break;
        }
        if (!gMergeJob) return;
    }
    while (gMergeJob) {
        const int step = gMergeJob->step;
        const MergeJob::Result r = gMergeJob->run();
        const double after = nowSec();
        gStepWorst[step] = std::max(gStepWorst[step], (after - now) * 1000);
        now = after;
        if (r != MergeJob::kMore) {
            void *model = gMergeJob->model;
            const int tries = gMergeJob->tries;
            gMergeJob->drop();
            delete gMergeJob;
            gMergeJob = nullptr;
            if (r == MergeJob::kAgain) {
                if (tries > 0) mergeLater(model, 2.0, tries - 1);
            }
            break;
        }
        // a step that has been slow before gets a frame of its own
        if (now - from + std::min(gStepWorst[gMergeJob->step], 20.0) / 1000 > kMergeBudget) break;
    }
    (void) onStack;
}

bool (*orig_PieceVisible)(void *, const void *) = nullptr;
bool my_PieceVisible(void *self, const void *method) {
    auto it = gMergedPieces.find(self);
    if (it == gMergedPieces.end()) return orig_PieceVisible(self, method);
    return living(it->second->renderer) && gMg.isVisible(it->second->renderer, nullptr);
}

// CMD5_Model.checkIsVisible asks every piece in turn; merged ones all give the same answer, and nothing changes within a frame
struct SeenModel { uint32_t frame; void *items; int size, version; };
std::unordered_map<void *, SeenModel> gSeenModels;
size_t oModelVisible = 0;
void (*orig_ModelVisible)(void *, const void *) = nullptr;
void my_ModelVisible(void *self, const void *method) {
    List all(at<void *>(self, oP.components));
    if (!all.items) return orig_ModelVisible(self, method);
    if (gSeenModels.size() > 3000) gSeenModels.clear();
    SeenModel &s = gSeenModels[self];
    if (s.frame == gGameFrame && s.items == all.items && s.size == all.size && s.version == all.version) return;
    s = {(uint32_t) gGameFrame, all.items, all.size, all.version};
    bool visible = false;
    const Merged *asked = nullptr;
    for (int i = 0; i < all.size && !visible; i++) {
        void *p = all[i], *r = p ? at<void *>(p, oP.renderer) : nullptr;
        if (!p) continue;
        auto it = gMergedPieces.empty() ? gMergedPieces.end() : gMergedPieces.find(p);
        if (it != gMergedPieces.end()) {
            if (it->second == asked) continue;
            asked = it->second;
            r = asked->renderer;
        }
        visible = living(r) && gMg.isVisible(r, nullptr);
    }
    at<uint8_t>(self, oModelVisible) = visible;
}

Weapon *weaponOf(Merged *m, size_t part) {
    for (Weapon &w : m->weapons) if (w.part == part) return &w;
    return nullptr;
}
void tickMerge() {
    if (orig_PieceVisible == nullptr) return;
    // turned on or off while playing: they are all made anew, one a frame
    static int mode = joinMode();
    if (mode != joinMode()) { mode = joinMode(); for (Merged *m : gMerged) m->old = true; }
    bool redone = false;
    for (size_t i = gMerged.size(); i-- > 0;) {
        Merged *m = gMerged[i];
        bool good = gMg.ok && living(m->skeleton) && living(m->renderer), other = false;
        for (size_t k = 0; good && k < m->parts.size(); k++) {
            const MergedPart &p = m->parts[k];
            if (at<void *>(p.piece, oP.renderer) != p.renderer || !living(p.renderer) || at<uint8_t>(p.piece, oP.noLonger)) good = false;
            else if (Weapon *w = weaponOf(m, k)) {
                const bool off = at<uint8_t>(p.piece, oP.hidden) || at<uint8_t>(p.piece, oP.alwaysHidden);
                if (off != w->off) showWeapon(m, *w, !off);
                if (at<uint8_t>(p.piece, oP.transparent)) good = false;
            } else if (at<uint8_t>(p.piece, oP.hidden) || at<uint8_t>(p.piece, oP.alwaysHidden)) {
                good = false;
                if (gOnAndOff.size() > 2000) gOnAndOff.clear();
                gOnAndOff.insert(p.piece);
            }
            else if (at<uint8_t>(p.piece, oP.transparent)) good = false;
            other = other || at<void *>(p.piece, oP.material) != p.material;
        }
        if (good && m->grouped()) {
            if (m->old && !redone) { good = false; redone = true; }
            else if (m->stale || other) good = false;
            else if ((gGameFrame + i) % 4 == 0) {  // whatever else may change a material: one part of every character is looked at every fourth frame
                const size_t k = m->next++ % (m->looks.size() + m->joined.direct.size());
                if (k < m->looks.size()) {
                    void *used = invoke(gRg.material, m->parts[m->joined.packed[k]].renderer);
                    if (!living(used) || (uint32_t) gMaterialCrc(at<void *>(used, gE.cached)) != m->looks[k]) good = false;
                } else {  // no copy of it anywhere, so it may change, but it has to be the one that is drawn
                    const std::vector<int> &direct = m->joined.direct;
                    const size_t d = k - m->looks.size();
                    void *used = invoke(gRg.material, m->parts[direct[d]].renderer);
                    if (!living(used) || at<void *>(used, gE.cached) != m->directMaterials[d]) good = false;
                }
            }
        } else if (good && m->old && !redone) { good = false; redone = true; }
        if (good && other) {
            good = setMaterials(m->parts, m->renderer);
            for (MergedPart &p : m->parts) p.material = at<void *>(p.piece, oP.material);
        }
        if (!good) unmerge(i, gMg.ok);
    }
    if (gMg.ok) workOnMerge();
    else if (gMergeJob) { gMergeJob->drop(); delete gMergeJob; gMergeJob = nullptr; }
    static double next = nowSec() + 60;
    if (due(next, 60.0)) for (double &w : gStepWorst) w = 0;  // what was slow once may not be any more
}

void hookMerge() {
    if (config().rewritesOff.load() == -1 || !wanted(kMerge) || !gRg.ok) return;
    const char *core = "UnityEngine.CoreModule.dll", *ns = "UnityEngine";
    void *obj = findClassIn(core, ns, "Object"), *rr = findClassIn(core, ns, "Renderer"), *piece = findClass("ModelComponent"), *model = findClass("CMD5_Model");
    void *animation = findClassIn("UnityEngine.AnimationModule.dll", ns, "Animation");
    gMg.kMesh = findClassIn(core, ns, "Mesh");
    gMg.kObject = findClassIn("mscorlib.dll", "System", "Object");
    gMg.kInstance = findClassIn(core, ns, "CombineInstance");
    gMg.kWeight = findClassIn(core, ns, "BoneWeight");
    gMg.kBone = findClassIn(core, ns, "Transform");
    gMg.kMatrix = findClassIn(core, ns, "Matrix4x4");
    bool ok = obj && rr && piece && model && animation && gMg.kMesh && gMg.kObject && gMg.kInstance && gMg.kWeight && gMg.kBone && gMg.kMatrix && gA.class_value_size;
    auto need = [&](const void *&m, void *k, const char *name, int params) {
        m = ok ? findMethod(k, name, params) : nullptr;
        if (ok && !m) { ok = false; }
    };
    need(gMg.meshCtor, gMg.kMesh, ".ctor", 0); need(gMg.combine, gMg.kMesh, "CombineMeshes", 4);
    need(gMg.weights, gMg.kMesh, "get_boneWeights", 0); need(gMg.setWeights, gMg.kMesh, "set_boneWeights", 1); need(gMg.setPoses, gMg.kMesh, "set_bindposes", 1);
    need(gMg.readable, gMg.kMesh, "get_isReadable", 0); need(gMg.subs, gMg.kMesh, "get_subMeshCount", 0); need(gMg.has, gMg.kMesh, "HasVertexAttribute", 1);
    need(gMg.colours, gMg.kMesh, "get_colors32", 0); need(gMg.id, obj, "GetInstanceID", 0); need(gMg.enable, rr, "set_enabled", 1);
    need(gMg.materials, rr, "set_sharedMaterials", 1); need(gMg.offscreen, gRg.skinned, "get_updateWhenOffscreen", 0);
    need(gMg.setOffscreen, gRg.skinned, "set_updateWhenOffscreen", 1); need(gMg.objectCtor, gE.kGameObject, ".ctor", 0);
    need(gMg.setLayer, gE.kGameObject, "set_layer", 1); need(gMg.culling, animation, "get_cullingType", 0); need(gMg.setCulling, animation, "set_cullingType", 1); need(gMg.upload, gMg.kMesh, "UploadMeshData", 1);
    if (ok) {
        uint32_t align = 0;
        gMg.instanceSize = (size_t) gA.class_value_size(gMg.kInstance, &align);
        const size_t a = instOff(gMg.kInstance, "m_MeshInstanceID"), b = instOff(gMg.kInstance, "m_SubMeshIndex"), t = instOff(gMg.kInstance, "m_Transform");
        gMg.primary = instOff(model, "m_primaryObject");
        ok = a >= kObjFirst && b == a + 4 && t > b && gMg.instanceSize >= t - kObjFirst + 64 && gMg.primary && gA.class_value_size(gMg.kWeight, &align) == (int) sizeof(BoneW);
        gMg.atMesh = a - kObjFirst; gMg.atPart = b - kObjFirst; gMg.atTransform = t - kObjFirst;
        gMg.animationType = typeOf(animation);
        ok = ok && gMg.animationType && take(gMg.isVisible, rr, "get_isVisible", 0) &&
             hookFunction(codeOf(piece, "get_isVisible", 0), (void *) my_PieceVisible, (void **) &orig_PieceVisible, "ModelComponent.get_isVisible");
    }
    oModelVisible = ok ? instOff(model, "m_visible") : 0;
    if (oModelVisible) hookFunction(codeOf(model, "checkIsVisible", 0), (void *) my_ModelVisible, (void **) &orig_ModelVisible, "CMD5_Model.checkIsVisible");
    gMg.ok = ok;
    if (ok) hookPages();
    void *range = findClassIn(core, "UnityEngine.Rendering", "SubMeshDescriptor"), *filter = findClassIn(core, ns, "MeshFilter");
    if (ok && range && filter) {
        uint32_t align = 0;
        const size_t count = instOff(range, "<indexCount>k__BackingField");
        gMg.filterMesh = findMethod(filter, "get_sharedMesh", 0);
        gMg.getSub = findMethod(gMg.kMesh, "GetSubMesh", 1);
        gMg.setSub = methodTaking(gMg.kMesh, "SetSubMesh", {"System.Int32", "UnityEngine.Rendering.SubMeshDescriptor", "UnityEngine.Rendering.MeshUpdateFlags"});
        gMg.box = findMethod(gMg.kMesh, "get_bounds", 0);
        gMg.setBox = findMethod(gMg.kMesh, "set_bounds", 1);
        gMg.toLocal = findMethod(gMg.kBone, "get_worldToLocalMatrix", 0);
        gMg.atCount = count - kObjFirst;
        gMg.weapons = count > kObjFirst && gMg.atCount + 4 <= sizeof(Range) && gA.class_value_size(range, &align) == (int) sizeof(Range) && gMg.filterMesh && gMg.getSub && gMg.setSub && gMg.box && gMg.setBox && gMg.toLocal;
    }
}

#else
void hookMerge() {}
void tickMerge() {}
#endif
