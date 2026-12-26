// The engine's particle system, three habits that cost time without showing anything:
// 1. An effect coming back into view was run through everything it missed, up to a whole round of its loop in steps of
//    0.02 s, on the game thread and all at once. Particles older than the longest life are gone anyway: here only that
//    last stretch is run, with the clock moved on by the rest, so the effect stands where it would have stood.
// 2. Looping effects set to "always run" kept running out of view. Plain ones (they stay with their object, nothing hangs
//    on them) rest there now like the others, and catch up the same way.
// 3. A frame longer than 0.03 s made every effect run twice. One run for each picture up to 0.05 s.
// Only this exact engine build; "particles" in rewrites_off (config.txt) turns it off, also while playing.
// Included by WorldFx.cpp before AnimFx.h.
struct {
    bool on = false;
    void *(*manager)() = nullptr;
    bool back = false;  // an effect is catching up
} gRest;
void (*orig_OutOfView)(void *) = nullptr;
void (*orig_BackInView)(void *) = nullptr;
void (*orig_Catchup)(void *, float, unsigned) = nullptr;

namespace rest {
// The engine's parts: an effect, its settings, its state, its modules, the clock.
#if defined(__aarch64__)
constexpr size_t kSettings = 0x30, kState = 0x38, kModules = 0x40;
constexpr size_t kLength = 0x28, kSpeed = 0x2c, kLooping = 0x35, kStopAction = 0x40, kCulling = 0x44, kSpace = 0x48, kRing = 0x54;
constexpr size_t kDelay = 4, kPlaying = 8, kStopped = 0xd, kByRule = 0x21, kRuleBroken = 0x22, kResting = 0x27, kSince = 0x30,
                 kStoppedAt = 0x38, kRounds = 0x40, kLongest = 0x1b4, kClock = 0x1b8;
constexpr size_t kLifeKind = 0x12, kLifeLeast = 0x18, kLife = 0x1c;
constexpr size_t kLifeBySpeed = 0xc00, kCollision = 0xfc8, kTrails = 0x10d8, kTrigger = 0x11e0, kSub = 0x1228, kLights = 0x1258;
constexpr size_t kTicks = 0xf0, kPerSecond = 0xf8, kTimes = 0xfc, kMostStep = 0x1b4;
#else
constexpr size_t kSettings = 0x1c, kState = 0x20, kModules = 0x24;
constexpr size_t kLength = 0x1c, kSpeed = 0x20, kLooping = 0x29, kStopAction = 0x34, kCulling = 0x38, kSpace = 0x3c, kRing = 0x48;
constexpr size_t kDelay = 4, kPlaying = 8, kStopped = 0xd, kByRule = 0x19, kRuleBroken = 0x1a, kResting = 0x1f, kSince = 0x28,
                 kStoppedAt = 0x30, kRounds = 0x38, kLongest = 0x1ac, kClock = 0x1b0;
constexpr size_t kLifeKind = 0xa, kLifeLeast = 0x10, kLife = 0x14;
constexpr size_t kLifeBySpeed = 0x8fc, kCollision = 0xbc4, kTrails = 0xca4, kTrigger = 0xd74, kSub = 0xda4, kLights = 0xdbc;
constexpr size_t kTicks = 0xe8, kPerSecond = 0xf0, kTimes = 0xf4, kMostStep = 0x1ac;
#endif
enum Culling { kAutomatic = 0, kCatchUp = 1, kAlways = 3 };
constexpr float kGameStep = 0.03f, kOurStep = 0.05f, kBackStep = 1.f / 15;

double now() {  // the clock the engine rests and wakes effects by
    void *t = gRest.manager();
    const uint32_t per = at<uint32_t>(t, kPerSecond);
    return per ? (double) at<int64_t>(t, kTicks) * at<uint32_t>(t, kTimes) / per : 0;
}
// How long a particle of this effect can live, in its own seconds. 0: not known.
float longestLife(void *state, void *modules) {
    const uint16_t kind = at<uint16_t>(modules, kLifeKind);
    float life = fabsf(at<float>(modules, kLife));  // the curves only go up to 1
    if (kind == 3) life = fmaxf(life, fabsf(at<float>(modules, kLifeLeast)));
    life = fmaxf(life, at<float>(state, kLongest));  // longer ones a script asked for
    return std::isfinite(life) ? life : 0;
}
// A loop in full swing: nothing but the last particle life decides what it looks like.
bool steady(void *settings, void *state, void *modules) {
    return at<uint8_t>(settings, kLooping) && at<int32_t>(state, kPlaying) == 1 && !at<uint8_t>(state, kStopped) &&
           at<float>(state, kDelay) <= 0 && !at<int32_t>(settings, kRing) && !at<uint8_t>(modules, kSub) &&
           !at<uint8_t>(modules, kTrails) && !at<uint8_t>(modules, kLifeBySpeed) &&
           at<float>(settings, kLength) > 0.01f && at<float>(settings, kSpeed) > 0.01f;
}
}

bool restOn() { return gRest.on && !config().particlesOff.load(std::memory_order_relaxed); }

void my_OutOfView(void *effect) {  // game thread; again every frame while an unseen effect keeps running
    using namespace rest;
    void *settings = at<void *>(effect, kSettings), *state = at<void *>(effect, kState), *modules = at<void *>(effect, kModules);
    if (restOn() && !at<uint8_t>(state, kResting)) {
        const int mode = at<int32_t>(settings, kCulling);
        const bool runsOn = mode == kAlways ||
                            (mode == kAutomatic && !(at<uint8_t>(state, kByRule) && !at<uint8_t>(state, kRuleBroken)));
        if (runsOn && steady(settings, state, modules) && !at<int32_t>(settings, kStopAction) && !at<int32_t>(settings, kSpace) &&
            !at<uint8_t>(modules, kCollision) && !at<uint8_t>(modules, kTrigger) && !at<uint8_t>(modules, kLights)) {
            const float life = longestLife(state, modules);
            const float ran = (float) at<int32_t>(state, kRounds) * at<float>(settings, kLength) + at<float>(state, kClock);
            if (life > 0 && ran > life + 0.5f) at<int32_t>(settings, kCulling) = kCatchUp;  // it has reached its full size
        }
    }
    orig_OutOfView(effect);
}

void my_BackInView(void *effect) {
    using namespace rest;
    void *settings = at<void *>(effect, kSettings), *state = at<void *>(effect, kState), *modules = at<void *>(effect, kModules);
    if (!restOn() || !at<uint8_t>(state, kResting) || at<int32_t>(settings, kCulling) != kCatchUp || !steady(settings, state, modules) ||
        at<double>(state, kStoppedAt) > at<double>(state, kSince))
        return orig_BackInView(effect);
    const float length = at<float>(settings, kLength), speed = at<float>(settings, kSpeed), life = longestLife(state, modules);
    const double time = now(), missed = time - at<double>(state, kSince);
    if (life > 0 && missed > 0) {
        const double run = fmod(missed, (double) length), need = life / speed + 0.1;  // the engine runs this much
        if (need < run) {
            at<float>(state, kClock) = (float) fmod(at<float>(state, kClock) + (run - need) * speed, (double) length);
            at<double>(state, kSince) = time - need;
        }
    }
    float &most = at<float>(gRest.manager(), kMostStep);
    const float before = most;
    gRest.back = true;
    if (before < kBackStep) most = kBackStep;
    orig_BackInView(effect);
    most = before;
    gRest.back = false;
}
void my_Catchup(void *effect, float seconds, unsigned how) {
    orig_Catchup(effect, seconds, gRest.back ? how & ~1u : how);  // 1: steps of 0.02 s
}

void tickRest() {  // game thread, every frame
    if (!gRest.on) return;
    float &most = at<float>(gRest.manager(), rest::kMostStep);
    if (restOn()) { if (fabsf(most - rest::kGameStep) < 1e-3f) most = rest::kOurStep; }
    else if (most == rest::kOurStep) most = rest::kGameStep;
}

void installRest(uintptr_t base) {
    struct { uint32_t at, size, crc; } const code[] = {  // out of view, back in view, catching up, one step, the clock
#if defined(__aarch64__)
        {0xf1aaa4, 0xc0, 0x1fba3dc9}, {0xf19e54, 0x21c, 0x5b6a0ab1}, {0xf1a298, 0x33c, 0xbedf7a30}, {0xf1fcc0, 0xbc, 0xe6bf2cfe}, {0x6ac460, 0x8, 0xa4a276a0}};
    constexpr uint32_t kClockCode = 0x6ac460;
#else  // ARM code, only the clock is Thumb
        {0xa7d8f0, 0xf4, 0x3d4c7ecf}, {0xa7ca64, 0x270, 0x9be9ef74}, {0xa7cfc4, 0x3b0, 0x039f0be2}, {0xa838ac, 0xf4, 0xf01c6381}, {0x355bf0, 0x8, 0xc904bfa6}};
    constexpr uint32_t kClockCode = 0x355bf0 + 1;
#endif
    bool ok = true;
    for (const auto &c : code) ok = ok && (uint32_t) crc32(0, (const Bytef *) (base + c.at), c.size) == c.crc;
    if (!ok) return;
    gRest.manager = (void *(*)()) (base + kClockCode);
    ok = hookFunction((void *) (base + code[2].at), (void *) my_Catchup, (void **) &orig_Catchup, "particles: catching up") &&
         hookFunction((void *) (base + code[1].at), (void *) my_BackInView, (void **) &orig_BackInView, "particles: back in view") &&
         hookFunction((void *) (base + code[0].at), (void *) my_OutOfView, (void **) &orig_OutOfView, "particles: out of view");
    gRest.on = ok;
}
