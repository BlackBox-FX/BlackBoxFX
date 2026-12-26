// Celtic Heroes 6.17 (Unity 6000.3.27f2, 32-bit): animation tracks that never change are not worked out every frame.
// The clips hold position, rotation and size for every bone; 9 of 10 size tracks and a good part of the others have the
// same value in every key. The engine works all of them out again each frame, for each clip that is playing, and blends
// them. It also has a mark per track, "which playing clips have this one", and passes over a track without marks. Once
// the engine has written such a track, its marks are taken away here, so it is passed over from then on.
// Nothing else may differ: only tracks that are constant and equal in ALL clips playing now count, and before every
// frame the bone is compared with what the engine wrote. If anything else moved it (another clip, an additive clip, the
// game), the marks go back first and the engine does that track itself again, in the same frame. When other clips start
// the engine sets all marks anew by itself.
// Only this exact engine build; "blending" in rewrites_off (config.txt) turns it off. Included by WorldFx.cpp.
#if defined(__arm__) || defined(__aarch64__)

#include <arm_neon.h>
#include <link.h>

constexpr int kBlending = 1 << 28;
struct Track { uintptr_t a; int32_t kind; uintptr_t b; char *bone; uint32_t c; uint32_t marks; };  // the engine's
static_assert(sizeof(Track) == AT(24, 40) && offsetof(Track, marks) == AT(0x14, 0x24), "Track");
// places in the engine's objects: a character's animation, one playing clip, a bone
constexpr size_t kTracks = AT(0x6c, 0xb0), kTrackCount = AT(0x74, 0xc0), kStates = AT(0x88, 0xe8), kPlaying = AT(0x108, 0x1e8),
                 kByPhysics = AT(0x21, 0x31), kAllStates = AT(0x7c, 0xd0), kStateCurves = sizeof(void *), kStateTime = AT(0xc, 0x14),
                 kStateBlend = AT(0x48, 0x50), kBoneHierarchy = AT(0x18, 0x28), kBonePlace = AT(0x1c, 0x30), kPtr = sizeof(void *);
#include "PoseFx.h"
struct Still { int32_t index; uint32_t marks; char *bone; int32_t place; };  // place: 0 position, 16 rotation, 32 size
struct Value { uint32_t v[4]; };
struct Blend {
    Track *tracks = nullptr;
    int count = 0, playing = 0;
    void *states[kMaxPlaying] = {};
    bool looked = false;
    std::vector<Still> still;
    // the same ones, for the check before every frame: all bones of a skeleton lie in one block, so nothing else is read
    const char *hierarchy = nullptr;
    std::vector<int32_t> at;
    std::vector<Value> value;
    int age = 0;
    uint32_t seen = 0;  // frame
    PoseWork work;      // PoseFx.h
};
std::unordered_map<char *, Blend> gBlends;
void (*orig_Blend)(char *) = nullptr;

const char *hierarchyOf(const char *bone) { return *(char *const *) (bone + kBoneHierarchy); }
const char *valuesIn(const char *hierarchy) { return *(char *const *) (hierarchy + 0x18); }  // position, rotation, size: 16 bytes each
int32_t placeOf(const Still &s) { return *(const int32_t *) (s.bone + kBonePlace) * 48 + s.place; }
bool equal(const void *a, const void *b) {
    const uint32x4_t d = veorq_u32(vld1q_u32((const uint32_t *) a), vld1q_u32((const uint32_t *) b));
    const uint32x2_t o = vorr_u32(vget_low_u32(d), vget_high_u32(d));
    return vget_lane_u64(vreinterpret_u64_u32(o), 0) == 0;
}
uint32_t marksOf(char *animation, int playing, int track) {  // as the engine does it (0x5480b4)
    uint32_t marks = 0;
    for (int s = 0; s < playing; s++) {
        const char *state = *(char **) (animation + kStates + s * kPtr);
        if ((*(void ***) (state + kStateCurves))[track]) marks |= 1u << s;
    }
    return marks;
}
// is every key of the curve this value, with nothing going up or down in between?
bool constant(const char *curve, int n, float *value, bool &first) {
    const char *keys = *(char *const *) (curve + (n == 4 ? 0x98 : 0x78));
    const int count = *(const int32_t *) (curve + (n == 4 ? AT(0xa0, 0xa8) : AT(0x80, 0x88)));
    const size_t step = n == 4 ? 88 : 68;
    if (!keys || count < 1 || count > 100000) return false;
    if (first) memcpy(value, keys + 4, n * sizeof(float));
    first = false;
    for (int k = 0; k < count; k++) {
        const auto *f = (const float *) (keys + k * step + 4);  // value, slope in, slope out
        for (int i = 0; i < n; i++) if (!(std::fabs(f[i] - value[i]) <= 1e-6f)) return false;
        if (count > 1) for (int i = n; i < 3 * n; i++) if (f[i] != 0) return false;
    }
    return true;
}
void lookAt(char *animation, Blend &b) {
    b.still.clear();
    b.at.clear();
    b.value.clear();
    b.hierarchy = nullptr;
    b.age = 0;
    for (int t = 0; t < b.count; t++) {
        Track &k = b.tracks[t];
        if (k.kind < 1 || k.kind > 3 || !k.marks || !k.bone) continue;
        const int n = k.kind == 2 ? 4 : 3;
        float value[4];
        bool first = true, still = true;
        for (int s = 0; s < b.playing && still; s++) {
            if (!(k.marks & 1u << s)) continue;
            const char *state = *(char **) (animation + kStates + s * kPtr), *curve = (*(char ***) (state + kStateCurves))[t];
            still = curve && constant(curve, n, value, first);
        }
        if (!still || first) continue;
        // the setters: kind 1 writes the position, 2 the rotation, 3 the size
        const Still s = {t, k.marks, k.bone, k.kind == 1 ? 0 : k.kind == 2 ? 16 : 32};
        const char *hierarchy = hierarchyOf(k.bone);
        if (!b.hierarchy) b.hierarchy = hierarchy;
        if (hierarchy != b.hierarchy) continue;
        Value v;
        memcpy(v.v, valuesIn(hierarchy) + placeOf(s), sizeof v.v);
        k.marks = 0;
        b.still.push_back(s);
        b.at.push_back(placeOf(s));
        b.value.push_back(v);
    }
}

void my_Blend(char *animation) {
    Track *tracks = *(Track **) (animation + kTracks);
    const int count = *(int32_t *) (animation + kTrackCount), playing = *(int32_t *) (animation + kPlaying);
    if (!tracks || count <= 0 || count > 4096 || playing <= 0 || playing > 32 || (!gBlends.count(animation) && gBlends.size() >= 4000)) {
        finishPoses();
        return orig_Blend(animation);
    }
    auto found = gBlends.find(animation);
    if (found == gBlends.end()) {  // not seen before, or another one used to be here: make sure of the marks
        found = gBlends.emplace(animation, Blend()).first;
        for (int t = 0; t < count; t++) if (!tracks[t].marks) tracks[t].marks = marksOf(animation, playing, t);
    }
    Blend &b = found->second;
    b.seen = gGameFrame;
    if (b.work.waiting) finishPoses();  // a second time in one step
    bool same = b.looked && b.tracks == tracks && b.count == count && b.playing == playing;
    for (int s = 0; same && s < std::min(playing, kMaxPlaying); s++) same = b.states[s] == *(void **) (animation + kStates + s * kPtr);
    if (same && !b.still.empty()) {  // the engine sets all marks at once, so two of them tell
        const Still &x = b.still.front(), &y = b.still.back();
        same = tracks[x.index].marks == 0 && tracks[x.index].bone == x.bone && tracks[y.index].marks == 0 && tracks[y.index].bone == y.bone;
    }
    if (same) {
        const auto giveBack = [&](size_t i) {  // something else moved it: the engine's again
            tracks[b.still[i].index].marks = b.still[i].marks;
            b.still.erase(b.still.begin() + (long) i);
            b.at.erase(b.at.begin() + (long) i);
            b.value.erase(b.value.begin() + (long) i);
            b.work.planned = false;
        };
        // bones get another place when something is hung on the skeleton or taken off it: look again now and then, and
        // at once when the skeleton is in another block
        if (!b.still.empty() && (++b.age % 16 == 0 || hierarchyOf(b.still.front().bone) != b.hierarchy)) {
            b.hierarchy = hierarchyOf(b.still.front().bone);
            for (size_t i = b.still.size(); i-- > 0;) {
                if (hierarchyOf(b.still[i].bone) != b.hierarchy) giveBack(i);
                else b.at[i] = placeOf(b.still[i]);
            }
        }
        if (!b.still.empty()) {
            const char *values = valuesIn(b.hierarchy);
            for (size_t i = b.still.size(); i-- > 0;) {
                if (equal(values + b.at[i], &b.value[i])) continue;
                b.at[i] = placeOf(b.still[i]);
                if (!equal(values + b.at[i], &b.value[i])) giveBack(i);
            }
        }
        if (!spreadPose(animation, b.work, tracks, count, playing, orig_Blend)) {
            finishPoses();
            orig_Blend(animation);
        }
    } else {
        finishPoses();
        b.work.planned = false;
        for (int t = 0; t < count; t++) if (!tracks[t].marks) tracks[t].marks = marksOf(animation, playing, t);
        orig_Blend(animation);
        b.tracks = tracks;
        b.count = count;
        b.playing = playing;
        for (int s = 0; s < kMaxPlaying; s++) b.states[s] = s < playing ? *(void **) (animation + kStates + s * kPtr) : nullptr;
        lookAt(animation, b);
        b.looked = true;
    }
}

void tickBlending() {
    static double clean = 0;
    if (orig_Blend && due(clean, 5.0)) {  // characters that left: their buffers go
        for (auto it = gBlends.begin(); it != gBlends.end();) {
            if (!it->second.work.waiting && gGameFrame - it->second.seen > 600) it = gBlends.erase(it);
            else ++it;
        }
    }
}

int unityAt(dl_phdr_info *info, size_t, void *base) {
    const char *name = info->dlpi_name ? strrchr(info->dlpi_name, '/') : nullptr;
    if (!name || strcmp(name, "/libunity.so") != 0) return 0;
    *(uintptr_t *) base = info->dlpi_addr;
    return 1;
}
void hookBlending() {
    {
        uintptr_t unity = 0;
        xdl_iterate_phdr(unityAt, &unity, XDL_DEFAULT);
        if (unity) installJoined(unity);
        if (unity && config().rewritesOff.load() != -1) { installJobs(unity); installRest(unity); }
    }
    if (config().rewritesOff.load() == -1 || !wanted(kBlending)) return;
    struct { uint32_t at, size, crc; } const code[] = {  // blending, marks, both kinds of curves, the three setters' insides
#if defined(__aarch64__)
        {0x93d1d4, 0x608, 0x64d80b58}, {0x93d0a8, 0x12c, 0x80f3c735}, {0xd5c33c, 0x278, 0x385c5472}, {0xd5c164, 0x1d8, 0x9d26f2ff}, {0x75cd20, 0xe4, 0x4c79098a}, {0x75ce40, 0x100, 0xf82d6f72}};
    constexpr uint32_t kBlendCode = 0x93d1d4;
#else
        {0x5481ac, 0x4c4, 0xb5972734}, {0x5480b4, 0xf8, 0x3dae2c5c}, {0x8a3c3c, 0x60, 0xae134f98}, {0x8a3a28, 0x60, 0xad686545},
        {0x3d161c, 0x40, 0x1ae2fab7}, {0x3d8318, 0x80, 0xf1e3b0ed}};
    constexpr uint32_t kBlendCode = 0x5481ac + 1;
#endif
    uintptr_t base = 0;
    xdl_iterate_phdr(unityAt, &base, XDL_DEFAULT);
    bool ok = base != 0;
    for (const auto &c : code) ok = ok && (uint32_t) crc32(0, (const Bytef *) (base + c.at), c.size) == c.crc;
    ok = ok && hookFunction((void *) (base + kBlendCode), (void *) my_Blend, (void **) &orig_Blend, "animation blending");
    if (ok) hookPoses(base);
}

#else
void hookBlending() {}
void tickBlending() {}
#endif
