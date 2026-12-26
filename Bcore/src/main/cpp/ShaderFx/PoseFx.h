// Celtic Heroes 6.17 (Unity 6000.3.27f2, 32-bit): the characters' poses are worked out on helper threads.
// The engine does one character after the other on the game thread: read every bone's curve for every playing clip, blend,
// write the bones. Here that is three steps:
//   gather    game thread: which curves, at what time, with what weight - copied, nothing is read from the engine later
//   evaluate  helper threads: only reads the clips' keys, writes into the character's own buffers
//   apply     game thread, in the engine's own order; the bones are marked as moved once for each pose
// The engine also remembers "where in the curve was I" inside the clip, which all characters share: those playing the same
// clip push each other out and search again every time. Here each character has its own (the engine's function takes one).
// Every character is still worked out in every frame, with the engine's own curve function. All poses are written before
// an animation event runs game code, before the engine blends anything itself, and before the engine's animation step ends.
// Now and then a pose is worked out both ways and compared; if they differ, this turns itself off.
// Only this exact engine build; "poses" in rewrites_off (config.txt) turns it off, also while playing.
// Included by AnimFx.h, which decides which tracks need no work.

constexpr int kPoses = 1 << 30;
constexpr int kMaxPlaying = 8;
#if defined(__aarch64__)
struct Four { float v[4]; };                   // comes back in s0-s3
struct Three { float v[3]; ~Three() {} };      // not trivial, so it comes back through x8, as the engine does it
typedef Four (*EvaluateFour)(const char *curve, float time, void *cache);
typedef Three (*EvaluateThree)(const char *curve, float time, void *cache);
#else
typedef void (*EvaluateFour)(float *out, const char *curve, uint32_t time, void *cache);  // the time is a float in a core register
typedef EvaluateFour EvaluateThree;
#endif
typedef void (*SetBone)(char *bone, const float *value, uint64_t mask);
typedef void (*Weigh)(void *const *states, int playing, int, float *weights, uint32_t marks);

struct Slot {              // one curve of one clip on one bone
    const char *curve, *keys;
    float weight;
    int32_t state;
    int32_t cache[19];     // the engine's: key, from, to, polynomial (15 words for positions and sizes, 19 for rotations)
};
struct Pose { int32_t track, kind, first, n; uint32_t marks; char *bone; };
struct PoseWork {
    bool planned = false, usable = false, waiting = false;  // waiting: in the queue, not to be changed
    std::vector<Pose> poses;
    std::vector<Slot> slots;
    std::vector<float> out;  // 4 for each pose
    float time[kMaxPlaying];
};
struct {
    EvaluateFour rotation = nullptr;
    EvaluateThree vector = nullptr;
    SetBone set[4] = {};
    Weigh weigh = nullptr;
    void (*changed)(char *) = nullptr;
    void (*settle)(void *) = nullptr;     // waits for the engine's own jobs on a skeleton
    const uint64_t *marks = nullptr;      // what a new position, rotation, size means: 3 for the bone itself, 3 for all below it
    float epsilon = 1e-5f;
    bool ready = false, broken = false, inside = false;  // inside the engine's animation step
    pid_t thread = 0;
} gPoseFx;

// ---- evaluate: any thread
void curveAt(bool rotation, float *out, const char *curve, float time, void *cache) {
#if defined(__aarch64__)
    if (rotation) { const Four r = gPoseFx.rotation(curve, time, cache); memcpy(out, r.v, sizeof r.v); }
    else { const Three r = gPoseFx.vector(curve, time, cache); memcpy(out, r.v, sizeof r.v); }
#else
    uint32_t bits;
    memcpy(&bits, &time, 4);
    (rotation ? gPoseFx.rotation : gPoseFx.vector)(out, curve, bits, cache);
#endif
}
void evaluatePose(PoseWork &w) {
    for (size_t p = 0; p < w.poses.size(); p++) {
        const Pose &pose = w.poses[p];
        float sum[4] = {0, 0, 0, 0};
        for (int i = 0; i < pose.n; i++) {
            Slot &s = w.slots[pose.first + i];
            const char *keys = *(const char *const *) (s.curve + (pose.kind == 2 ? 0x98 : 0x78));
            if (keys != s.keys) {  // first time, or the clip's keys were loaded anew: nothing remembered
                s.keys = keys;
                memset(s.cache, 0, sizeof s.cache);
                s.cache[0] = -1;
                const float never[2] = {INFINITY, -INFINITY};
                memcpy(&s.cache[1], never, sizeof never);
            }
            const float time = w.time[s.state];
            float v[4] = {0, 0, 0, 0};
            if (pose.kind == 2) {
                curveAt(true, v, s.curve, time, s.cache);
                const float dot = sum[0] * v[0] + sum[1] * v[1] + sum[2] * v[2] + sum[3] * v[3];
                const float sign = dot < 0 ? -1.0f : 1.0f;
                for (int k = 0; k < 4; k++) sum[k] += s.weight * (v[k] * sign);
            } else {
                curveAt(false, v, s.curve, time, s.cache);
                for (int k = 0; k < 3; k++) sum[k] += s.weight * v[k];
            }
        }
        float *out = &w.out[p * 4];
        if (pose.kind == 2) {
            const float length = sqrtf(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2] + sum[3] * sum[3]);
            if (length < gPoseFx.epsilon) out[0] = out[1] = out[2] = 0, out[3] = 1;
            else for (int k = 0; k < 4; k++) out[k] = sum[k] / length;
        } else memcpy(out, sum, sizeof sum);
    }
}

// ---- the queue. Numbers only go up; a place is taken by whoever changes its state from 1 to 2.
constexpr uint32_t kPlaces = 1024;
struct Job { std::atomic<int> state{0}; PoseWork *work = nullptr; char *animation = nullptr; Track *tracks = nullptr; int count = 0; bool check = false; };  // 0 empty, 1 waiting, 2 taken, 3 done
Job gJobs[kPlaces];
std::atomic<uint32_t> gJobsFirst{0}, gJobsEnd{0};
constexpr int kMostHelpers = 2;
std::atomic<int> gHelpers{2};    // how many of them take part (3 and 4 were no faster in a crowd: 0.0538, 0.0535, 0.0530 ms a pose)
std::atomic<int> gJobsOpen{0};  // 1 during the engine's animation step: a helper looks a moment longer before it sleeps
std::atomic<int> gAsleep{0};
constexpr int kLooks = 200;     // about 10 to 20 microseconds: waking a thread costs the game thread some of its own
void sleepUntilJob(uint32_t seen) {  // goes on at once if gJobsEnd is not `seen` any more
    gAsleep.fetch_add(1);
    syscall(__NR_futex, &gJobsEnd, FUTEX_WAIT_PRIVATE, seen, nullptr, nullptr, 0);
    gAsleep.fetch_sub(1);
}
void wakeHelpers(int howMany) {
    if (gAsleep.load() > 0) syscall(__NR_futex, &gJobsEnd, FUTEX_WAKE_PRIVATE, howMany, nullptr, nullptr, 0);
}

bool takeJob(Job &j) {
    int waiting = 1;
    if (!j.state.compare_exchange_strong(waiting, 2, std::memory_order_acquire)) return false;
    evaluatePose(*j.work);
    j.state.store(3, std::memory_order_release);
    return true;
}
void *poseHelper(void *number) {
    const int mine = (int) (intptr_t) number;
    pthread_setname_np(pthread_self(), "PoseHelper");
    setpriority(PRIO_PROCESS, gettid(), -8);  // the game thread waits for these
    uint32_t next = 0;
    int looks = 0;
    for (;;) {
        if (mine >= gHelpers.load(std::memory_order_relaxed)) { sleepUntilJob(gJobsEnd.load()); continue; }
        const uint32_t first = gJobsFirst.load(std::memory_order_acquire), end = gJobsEnd.load(std::memory_order_acquire);
        if ((int32_t) (next - first) < 0 || (int32_t) (next - end) > 0) next = first;
        if (next == end) {
            if (gJobsOpen.load(std::memory_order_acquire) && ++looks < kLooks) {
#if defined(__arm__) || defined(__aarch64__)
                __asm__ volatile("yield");
#endif
            } else { looks = 0; sleepUntilJob(end); }
            continue;
        }
        looks = 0;
        takeJob(gJobs[next % kPlaces]);
        next++;
    }
}
void startPoseHelpers() {
    static bool started = false;
    if (started) return;
    started = true;
    cpu_set_t rest;  // the game and drawing threads keep the fast cores (CoresFx.cpp), as with the engine's own helpers
    CPU_ZERO(&rest);
    cpu_set_t now;
    const int cores = (int) sysconf(_SC_NPROCESSORS_CONF);
    const bool tied = sched_getaffinity(0, sizeof now, &now) == 0 && CPU_COUNT(&now) == 2 && cores >= 6;
    for (int i = 0; tied && i < cores; i++) if (!CPU_ISSET(i, &now)) CPU_SET(i, &rest);
    for (int i = 0; i < kMostHelpers; i++) {
        pthread_t t;
        if (pthread_create(&t, nullptr, poseHelper, (void *) (intptr_t) i) != 0) continue;
        if (tied) sched_setaffinity(pthread_gettid_np(t), sizeof rest, &rest);
        pthread_detach(t);
    }
}

// ---- apply: game thread
// After every bone it writes, the engine goes through all bones below that one and marks them as moved, so a finger is marked
// again for the hand, the arm, the shoulder and so on. Marking twice changes nothing: here a pose is written first and then
// marked in one go through the skeleton.
constexpr size_t kBonePlaceOf = AT(0x20, 0x38);  // the engine's shortcut to the two above, or 0
constexpr size_t kBelow = AT(0x20, 0x28), kMarkedAll = AT(0x30, 0x40), kMarked = AT(0x38, 0x48), kAskedFor = AT(0x3c, 0x50), kNextBone = AT(0x50, 0x70);
struct { std::vector<uint8_t> moved; std::vector<int32_t> bones; } gToMark;  // moved, by place: 1 position, 2 rotation

float32x4_t lengthOne(float32x4_t v) {  // as the engine does it, to the last bit
    const float32x4_t square = vmulq_f32(v, v);
#if defined(__aarch64__)
    const float32x4_t two = vpaddq_f32(square, square), all = vpaddq_f32(two, two);
    const float32x4_t one = vdivq_f32(v, vsqrtq_f32(all));
#else
    float32x2_t sum = vpadd_f32(vget_low_f32(square), vget_high_f32(square));
    sum = vpadd_f32(sum, sum);
    const float32x4_t all = vcombine_f32(sum, sum);
    float32x4_t e = vrsqrteq_f32(all);
    e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(e, all), e));
    e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(all, e), e));
    const float32x4_t length = vbslq_f32(vceqq_f32(all, vdupq_n_f32(0)), all, vmulq_f32(all, e));
    float a[4], b[4];
    vst1q_f32(a, v);
    vst1q_f32(b, length);
    for (int k = 0; k < 4; k++) a[k] /= b[k];
    const float32x4_t one = vld1q_f32(a);
#endif
    static const float none[4] = {0, 0, 0, 1};
    return vbslq_f32(vcgtq_f32(all, vreinterpretq_f32_u32(vdupq_n_u32(0x0da24260))), one, vld1q_f32(none));
}
bool replaced(float *old, float32x4_t now) {
    const uint32x4_t same = vceqq_f32(now, vld1q_f32(old));
    vst1q_f32(old, now);
    const uint32x2_t both = vand_u32(vget_low_u32(same), vget_high_u32(same));
    return (vget_lane_u32(both, 0) & vget_lane_u32(both, 1)) != 0xffffffffu;
}
void markMoved(char *hierarchy) {
    std::vector<int32_t> &bones = gToMark.bones;
    if (bones.empty()) return;
    const int32_t *below = *(const int32_t *const *) (hierarchy + kBelow), *next = *(const int32_t *const *) (hierarchy + kNextBone);
    const uint64_t *asked = *(const uint64_t *const *) (hierarchy + kAskedFor), *m = gPoseFx.marks;
    uint64_t *marked = *(uint64_t *const *) (hierarchy + kMarked), all = 0;
    const uint64_t self[4] = {0, m[0] | m[3], m[1] | m[4], m[0] | m[3] | m[1] | m[4]}, under[2] = {m[3], m[3] | m[4]};
    std::vector<uint8_t> &moved = gToMark.moved;
    size_t left = bones.size();
    while (left > 0) {
        int32_t top = -1;  // the one with the most bones below it: nothing that is left lies above it
        for (int32_t b : bones) if (moved[b] && (top < 0 || below[b] > below[top])) top = b;
        if (top < 0) break;
        int32_t until[2] = {-1, -1}, b = top;
        for (int32_t i = 0, n = std::max(below[top], 1); ; b = next[b]) {
            uint64_t what = (i <= until[0] ? under[0] : 0) | (i <= until[1] ? under[1] : 0);
            const uint8_t is = (size_t) b < moved.size() ? moved[b] : 0;
            if (is) {
                what |= self[is];
                for (int k = 0; k < 2; k++) if (is & 1 << k) until[k] = std::max(until[k], i + below[b] - 1);
                moved[b] = 0;
                left--;
            }
            if (what) {
                what &= asked[b];
                marked[b] |= what;
                all |= what;
            }
            if (++i >= n || (left == 0 && i > until[0] && i > until[1])) break;
        }
    }
    *(uint64_t *) (hierarchy + kMarkedAll) |= all;
    bones.clear();
}
void writePose(const PoseWork &w) {
    char *hierarchy = nullptr, *values = nullptr;
    for (size_t p = 0; p < w.poses.size(); p++) {
        const Pose &pose = w.poses[p];
        char *own = pose.bone + kBoneHierarchy, *used = *(char *const *) (pose.bone + kBonePlaceOf);
        if (!gPoseFx.marks || pose.kind == 3 || (used && used != own)) {
            alignas(16) float v[4];
            memcpy(v, &w.out[p * 4], sizeof v);
            gPoseFx.set[pose.kind](pose.bone, v, 0);
            continue;
        }
        if (*(char *const *) own != hierarchy) {
            if (hierarchy) markMoved(hierarchy);
            hierarchy = *(char *const *) own;
            gPoseFx.settle(&own);
            values = *(char *const *) (hierarchy + 0x18);
        }
        const int32_t place = *(const int32_t *) (pose.bone + kBonePlace);
        float *old = (float *) (values + (size_t) place * 48 + (pose.kind == 2 ? 16 : 0));
        const float32x4_t v = vld1q_f32(&w.out[p * 4]);
        if (!replaced(old, pose.kind == 2 ? lengthOne(v) : v)) continue;
        if ((size_t) place >= gToMark.moved.size()) gToMark.moved.resize((size_t) place + 256, 0);
        if (!gToMark.moved[place]) gToMark.bones.push_back(place);
        gToMark.moved[place] |= pose.kind;
    }
    if (hierarchy) markMoved(hierarchy);
}
const float *boneValues(const Pose &pose) {  // position, rotation, size: 4 numbers each
    const char *hierarchy = *(char *const *) (pose.bone + kBoneHierarchy);
    return (const float *) (*(char *const *) (hierarchy + 0x18) + *(const int32_t *) (pose.bone + kBonePlace) * 48);
}
int gWrongEver = 0;
// Writes the pose, after the engine has done the same one: whole bones as the engine leaves them, then as they are left here.
void writeAndCompare(char *animation, const PoseWork &w, void (*engine)(char *)) {
    engine(animation);
    static std::vector<float> engines;
    engines.resize(w.poses.size() * 12);
    for (size_t p = 0; p < w.poses.size(); p++) memcpy(&engines[p * 12], boneValues(w.poses[p]), 48);
    writePose(w);
    bool same = true;
    for (size_t p = 0; p < w.poses.size() && same; p++) {
        const float *e = &engines[p * 12], *here = boneValues(w.poses[p]);
        for (int k = 0; k < 12 && same; k++) {
            if (k == 3 || k == 11) continue;  // position and size have three numbers
            same = fabsf(e[k] - here[k]) <= 1e-4f + 1e-5f * fabsf(e[k]);
        }
    }
    if (same) return;
    engine(animation);  // the engine's stays
    if (++gWrongEver >= 5) gPoseFx.broken = true;
}
// is the character still at the time and with the weights that were copied? (clips that end only count while it is blended)
bool stillTheSame(char *animation, const PoseWork &w) {
    void *const *states = (void *const *) (animation + kStates);
    const int playing = *(const int32_t *) (animation + kPlaying);
    if (playing <= 0 || playing > kMaxPlaying) return false;
    for (int s = 0; s < playing; s++) if (memcmp(&w.time[s], (const char *) states[s] + kStateTime, 4) != 0) return false;
    uint32_t marks = 0;
    float weights[32];
    for (const Pose &pose : w.poses) {
        if (*(const uint32_t *) (*(char **) (animation + kTracks) + pose.track * sizeof(Track) + offsetof(Track, marks)) != pose.marks) return false;
        if (pose.marks != marks) gPoseFx.weigh(states, playing, 0, weights, marks = pose.marks);
        for (int i = 0; i < pose.n; i++) if (memcmp(&w.slots[pose.first + i].weight, &weights[w.slots[pose.first + i].state], 4) != 0) return false;
    }
    return true;
}
extern void (*orig_Blend)(char *);
void finishPoses() {  // everything that is waiting is worked out and written, in the engine's order
    const uint32_t end = gJobsEnd.load(std::memory_order_relaxed);
    uint32_t i = gJobsFirst.load(std::memory_order_relaxed), ahead = i;
    if (i == end) return;
    for (; i != end; i++) {
        Job &j = gJobs[i % kPlaces];
        while (j.state.load(std::memory_order_acquire) != 3) {  // not ready: work out this one or a later one meanwhile
            if ((int32_t) (ahead - i) < 0) ahead = i;
            bool took = false;
            while (ahead != end && !took) took = takeJob(gJobs[ahead++ % kPlaces]);
            if (!took) sched_yield();
        }
        // game code from an animation event may have changed the character's clips; then the engine does it next frame
        if (*(Track **) (j.animation + kTracks) == j.tracks && *(int32_t *) (j.animation + kTrackCount) == j.count) {
            if (j.check && stillTheSame(j.animation, *j.work)) {
                writeAndCompare(j.animation, *j.work, orig_Blend);
            } else writePose(*j.work);
            gPoseFx.changed(j.animation);
        }
        j.check = false;
        j.work->waiting = false;
        j.work = nullptr;
        j.state.store(0, std::memory_order_release);
        gJobsFirst.store(i + 1, std::memory_order_release);
    }
}

// ---- gather: game thread
bool planPoses(char *animation, PoseWork &w, Track *tracks, int count, int playing) {
    w.planned = true;
    w.usable = false;
    w.poses.clear();
    w.slots.clear();
    if (playing > kMaxPlaying || *(uint8_t *) (animation + kByPhysics)) return false;  // moved by the physics: other marks when writing
    for (int t = 0; t < count; t++) {
        const Track &k = tracks[t];
        if (!k.marks) continue;
        if (k.kind < 1 || k.kind > 3 || !k.bone) return false;  // colours, switches, angles: the engine's
        Pose pose = {t, k.kind, (int32_t) w.slots.size(), 0, k.marks, k.bone};
        for (int s = 0; s < playing; s++) {
            if (!(k.marks & 1u << s)) continue;
            const char *curve = (*(char ***) (*(char **) (animation + kStates + s * kPtr) + kStateCurves))[t];
            if (!curve) return false;
            Slot slot = {curve, nullptr, 0, s, {}};
            w.slots.push_back(slot);
            pose.n++;
        }
        w.poses.push_back(pose);
    }
    w.out.assign(w.poses.size() * 4, 0);
    return w.usable = true;
}
bool gatherPoses(char *animation, PoseWork &w, Track *tracks, int playing) {
    if (!w.usable || *(uint8_t *) (animation + kByPhysics)) return false;
    if (!w.poses.empty()) {  // the engine changes all marks and bones at once, so two of them tell
        const Pose &x = w.poses.front(), &y = w.poses.back();
        if (tracks[x.track].marks != x.marks || tracks[x.track].bone != x.bone || tracks[y.track].marks != y.marks || tracks[y.track].bone != y.bone) return false;
    }
    void *const *states = (void *const *) (animation + kStates);
    const char *const *curves[kMaxPlaying];
    for (int s = 0; s < playing; s++) {
        w.time[s] = *(const float *) ((const char *) states[s] + kStateTime);
        curves[s] = *(const char *const *const *) ((const char *) states[s] + kStateCurves);
        if (!curves[s]) return false;
    }
    uint32_t marks = 0;
    float weights[32];
    for (const Pose &pose : w.poses) {
        if (pose.marks != marks) gPoseFx.weigh(states, playing, 0, weights, marks = pose.marks);
        for (int i = 0; i < pose.n; i++) {
            Slot &s = w.slots[pose.first + i];
            if (curves[s.state][pose.track] != s.curve) return false;  // another clip
            s.weight = weights[s.state];
        }
    }
    return true;
}
bool additive(const char *animation) {  // a second blending follows that builds on this pose
    void *const *s = *(void *const *const *) (animation + kAllStates), *const *end = *(void *const *const *) (animation + kAllStates + kPtr);
    for (; s != end; s++) if (*(const int32_t *) ((const char *) *s + kStateBlend) != 0) return true;
    return false;
}

void (*orig_AnimationStep)(void *) = nullptr;
void my_AnimationStep(void *manager) {
    gPoseFx.thread = gettid();
    gPoseFx.inside = true;
    orig_AnimationStep(manager);
    finishPoses();
    gPoseFx.inside = false;
    gJobsOpen.store(0, std::memory_order_release);
}
#if defined(__aarch64__)
// its arguments are passed on as they come, in all registers they can be in
typedef uint64_t (*FireEvent)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, double, double, double, double, double, double, double, double);
FireEvent orig_FireEvent = nullptr;
uint64_t my_FireEvent(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f, uint64_t g, uint64_t h,
                      double s, double t, double u, double v, double w, double x, double y, double z) {
    if (gPoseFx.inside && gettid() == gPoseFx.thread) finishPoses();
    return orig_FireEvent(a, b, c, d, e, f, g, h, s, t, u, v, w, x, y, z);
}
#else
uint32_t (*orig_FireEvent)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) = nullptr;
uint32_t my_FireEvent(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g, uint32_t h) {
    if (gPoseFx.inside && gettid() == gPoseFx.thread) finishPoses();
    return orig_FireEvent(a, b, c, d, e, f, g, h);
}
#endif

// The engine's blending of one character, done here. False: nothing was done, the engine has to.
bool spreadPose(char *animation, PoseWork &w, Track *tracks, int count, int playing, void (*engine)(char *)) {
    if (!gPoseFx.ready || gPoseFx.broken || !wanted(kPoses)) return false;
    if (!w.planned) planPoses(animation, w, tracks, count, playing);
    if (!gatherPoses(animation, w, tracks, playing)) {
        if (w.usable) w.planned = false;
        return false;
    }
    static uint32_t turn = 0;
    turn++;
    if (turn <= 40 && !w.poses.empty()) {  // right at the start: the first ones at once
        finishPoses();
        evaluatePose(w);
        writeAndCompare(animation, w, engine);
        return true;
    }
    if (!gPoseFx.inside || additive(animation)) {  // needed at once
        finishPoses();
        evaluatePose(w);
        writePose(w);
        return true;
    }
    const uint32_t end = gJobsEnd.load(std::memory_order_relaxed);
    if (end - gJobsFirst.load(std::memory_order_relaxed) >= kPlaces - 1) finishPoses();
    Job &j = gJobs[end % kPlaces];
    w.waiting = true;
    j.work = &w;
    j.animation = animation;
    j.tracks = tracks;
    j.count = count;
    j.check = turn % 509 == 0;  // now and then the engine does one from the queue as well
    j.state.store(1, std::memory_order_release);
    gJobsEnd.store(end + 1);  // in order with gAsleep: either the helper sees the new end or it is seen sleeping here
    if (!gJobsOpen.load(std::memory_order_relaxed)) {
        startPoseHelpers();
        gJobsOpen.store(1, std::memory_order_release);
        wakeHelpers(kMostHelpers);
    } else if (gJobs[(end - 1) % kPlaces].state.load(std::memory_order_relaxed) == 1) wakeHelpers(1);  // the one before still waits as well
    return true;
}

void hookPoses(uintptr_t base) {
    if (!wanted(kPoses)) return;
    struct { uint32_t at, size, crc; } const code[] = {
#if defined(__aarch64__)
        {0x91ea08, 0x9c, 0x008fe9f1}, {0x93f174, 0x298, 0xc29e6021}, {0x93f5d4, 0x78, 0xe5432abc}, {0x93f40c, 0x4c, 0xff1baeae}, {0x93d7dc, 0x3b4, 0x6450b38b},
        {0x91f2d0, 0x250, 0x4a54c1a2}, {0x941b54, 0x534, 0x44360835}, {0xd5c164, 0x1d8, 0x9d26f2ff}, {0xd5c33c, 0x278, 0x385c5472}, {0x75560c, 0x3c, 0xaaca7f86},
        {0x75cbc8, 0x3c, 0x3ecc821f}, {0x75ce04, 0x3c, 0x3ecc821f}, {0x75cd20, 0xe4, 0x4c79098a}, {0x75cc04, 0x11c, 0x03a8d017}, {0x75ce40, 0x100, 0xf82d6f72}, {0x93e654, 0x730, 0x93412a80}};
    constexpr uint32_t kRotation = 0xd5c164, kVector = 0xd5c33c, kSetPosition = 0x75560c, kSetRotation = 0x75cbc8, kSetSize = 0x75ce04,
                       kWeigh = 0x93d7dc, kChanged = 0x93f40c, kEpsilon = 0x1621888, kFireEvent = 0x941b54, kStep = 0x91ea08;
#else
        {0x530108, 0x8e, 0x49aa42f9}, {0x549a64, 0x1fe, 0x9630f590}, {0x549de0, 0x54, 0x68f04322}, {0x549c78, 0x24, 0x78203fc7}, {0x548680, 0x2b2, 0x3d0da486},
        {0x530810, 0x1ee, 0xa23127de}, {0x54b7b0, 0x30, 0x9808e9cd}, {0x8a3a28, 0x208, 0xbbf57f7f}, {0x8a3c3c, 0x2c4, 0x5fe22734}, {0x3d82e6, 0x2e, 0x04675ec3},
        {0x3d85bc, 0x2e, 0x61006585}, {0x3d8318, 0x174, 0x302b7a02}, {0x3d84b4, 0x108, 0xb31e1fc9}, {0x3d161c, 0x2e, 0xed18a439}, {0x5491ac, 0xd0, 0xe51bf079}};
    constexpr uint32_t kRotation = 0x8a3a28, kVector = 0x8a3c3c, kSetPosition = 0x3d161c + 1, kSetRotation = 0x3d82e6 + 1, kSetSize = 0x3d85bc + 1,  // the first two are ARM code, the others Thumb
                       kWeigh = 0x548680 + 1, kChanged = 0x549c78 + 1, kEpsilon = 0x106866c, kFireEvent = 0x54b7b0 + 1, kStep = 0x530108 + 1;
#endif
#if defined(__aarch64__)
    constexpr struct { uint32_t at, size, crc; } kSettle = {0x75f180, 0x34, 0x4cd4d723};
    constexpr uint32_t kMarks = 0x16a75d8;
#else
    constexpr struct { uint32_t at, size, crc; } kSettle = {0x3da1b6, 0x22, 0x13fc514d};
    constexpr uint32_t kMarks = 0x10b8928;
#endif
    bool ok = true;
    for (const auto &c : code) ok = ok && (uint32_t) crc32(0, (const Bytef *) (base + c.at), c.size) == c.crc;
    if (ok) {
        gPoseFx.rotation = (EvaluateFour) (base + kRotation);
        gPoseFx.vector = (EvaluateThree) (base + kVector);
        gPoseFx.set[1] = (SetBone) (base + kSetPosition);  // position, the first 16 bytes of a bone
        gPoseFx.set[2] = (SetBone) (base + kSetRotation);
        gPoseFx.set[3] = (SetBone) (base + kSetSize);  // size, at 32
        gPoseFx.weigh = (Weigh) (base + kWeigh);
        gPoseFx.changed = (void (*)(char *)) (base + kChanged);
        gPoseFx.epsilon = **(const float *const *) (base + kEpsilon);
        if ((uint32_t) crc32(0, (const Bytef *) (base + kSettle.at), kSettle.size) == kSettle.crc) {
            gPoseFx.settle = (void (*)(void *)) (base + kSettle.at + AT(1, 0));
            gPoseFx.marks = (const uint64_t *) (base + kMarks);
        }
        // without the first one everything is worked out at once, so half of it is safe as well
        ok = hookFunction((void *) (base + kFireEvent), (void *) my_FireEvent, (void **) &orig_FireEvent, "animation events") &&
             hookFunction((void *) (base + kStep), (void *) my_AnimationStep, (void **) &orig_AnimationStep, "animation step");
        gPoseFx.ready = ok;
    }
}
