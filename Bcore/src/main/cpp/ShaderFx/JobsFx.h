// The engine's job system: the game thread hands small jobs to the engine's helper threads. Each time it queued a job, and
// each time it stopped waiting for one, the engine woke one more sleeping helper: also with nothing left in the queue, and
// also while a helper it had just woken was still getting up. In a crowd that was 90 calls into the system a frame.
// Here a helper is woken only when there is a job for it that nobody on the way will take (JobsCore.h). Nothing else of the
// job system changes: same queues, same order, same helpers. "jobs" in rewrites_off (config.txt) turns it off while playing.
// Only this exact engine build. Included by WorldFx.cpp.
#include "JobsCore.h"
#include <linux/futex.h>
#include <sys/syscall.h>

int (*orig_WakeHelpers)(void *, void *, int) = nullptr;
void (*orig_NudgeHelper)(void *, void *) = nullptr;
struct {
    uintptr_t queued = 0;     // return address of the call after queueing or waiting
    std::atomic<bool> on{false};
    void *scheduler = nullptr;
    int lost = 0;  // game thread only
} gWakes;

bool jobsOn() { return gWakes.on.load(std::memory_order_relaxed) && !config().jobsOff.load(std::memory_order_relaxed); }

int my_WakeHelpers(void *s, void *lane, int want) {
    const uintptr_t from = (uintptr_t) __builtin_return_address(0) & ~(uintptr_t) 1;
    if (want <= 0 || !jobsOn() || jobs::shared<int32_t>(s, jobs::kUp).load() >= jobs::shared<int32_t>(s, jobs::kHelpers).load())
        return orig_WakeHelpers(s, lane, want);  // all up: the engine nudges one instead
    const bool game = lane == jobs::lanes(s), queued = game && from == gWakes.queued;
    if (!game && from == gWakes.queued) return orig_WakeHelpers(s, lane, want);  // other threads' queues stay as they are
    const int need = jobs::needed(s, lane, want, queued, parallelDrawing() ? 1 : 2)  /* scene jobs are long: one for each helper */;
    if (game) gWakes.scheduler = s;
    return need ? orig_WakeHelpers(s, lane, need) : 1;
}
void my_NudgeHelper(void *lane, void *number) {
    if (!jobsOn()) { orig_NudgeHelper(lane, number); return; }
    if (jobs::nudge(lane, number)) syscall(__NR_futex, number, FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 1, nullptr, nullptr, 0);
}

void installJobs(uintptr_t base) {
    struct { uint32_t at, size, crc; } const code[] = {  // waking, waking one, after queueing, nudging, a helper's round
#if defined(__aarch64__)
        {0x6bcecc, 0xc0, 0x024c40cd}, {0x6bcf8c, 0x80, 0x95e8ac2a}, {0x6bbe7c, 0xc0, 0x7cbe111b}, {0x6bd1fc, 0x84, 0x37f54c9b}, {0x6bb7ac, 0x45c, 0x77cb909e}};
    constexpr uint32_t kThumb = 0, kQueued = 0x6bbf04;
#else
        {0x36303c, 0x76, 0x6bd3c52b}, {0x3630b2, 0x90, 0xb3ab03f3}, {0x3621c0, 0x92, 0x702acbe5}, {0x36342c, 0x88, 0x42d8bb71}, {0x361aea, 0x45e, 0xca98a327}};
    constexpr uint32_t kThumb = 1, kQueued = 0x362232;
#endif
    bool ok = true;
    for (const auto &c : code) ok = ok && (uint32_t) crc32(0, (const Bytef *) (base + c.at), c.size) == c.crc;
    gWakes.queued = base + kQueued;
    ok = ok && hookFunction((void *) (base + code[0].at + kThumb), (void *) my_WakeHelpers, (void **) &orig_WakeHelpers, "job system: waking helpers");
    ok = ok && hookFunction((void *) (base + code[3].at + kThumb), (void *) my_NudgeHelper, (void **) &orig_NudgeHelper, "job system: nudging a helper");
    gWakes.on = ok;
}
void tickJobs() {  // game thread, every frame
    if (gWakes.scheduler && jobsOn()) {  // safety: jobs waiting, nobody up and nobody on the way must never happen
        void *s = gWakes.scheduler, *lane = jobs::lanes(s);
        if (jobs::waiting(lane) > 0 && jobs::shared<int32_t>(s, jobs::kUp).load() <= 0 && !jobs::onTheirWay(s)) {
            orig_WakeHelpers(s, lane, 1);
            if (++gWakes.lost >= 5) gWakes.on = false;
        }
    }
}
