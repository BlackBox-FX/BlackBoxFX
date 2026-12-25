#pragma once
#include <atomic>
#include <cstdint>
// The decision behind JobsFx.h, on the engine's own tables (same layout in both sizes apart from the scheduler's fields).
// Kept apart so that the stress test runs exactly this code.
//
// Each helper has a lane: a number it sleeps on (below zero: asleep; the low 23 bits count up with every wake-up) and a queue.
// The scheduler counts the helpers that are up. A helper counts itself in AFTER it was woken and then looks through all
// queues, with a full barrier in between. So a lane that is no longer asleep but not counted yet belongs to a helper that
// still has its look round ahead of it, and sees every job queued before the count was read here.
namespace jobs {
constexpr bool k64 = sizeof(void *) == 8;
constexpr int kLanes = 0, kHelpers = k64 ? 0x48 : 0x38, kUp = 0x80;                      // scheduler
constexpr int kLane = 0x8180, kTop = 0x80, kBottom = 0xc0, kIndex = 0x814c;              // lane
template <class T> const std::atomic<T> &shared(const void *p, int at) { return *(const std::atomic<T> *) ((const char *) p + at); }
inline char *lanes(const void *s) { return *(char *const *) s; }

inline int waiting(const void *lane) {  // jobs in this lane's queue; asked by its owner only, others can only make it fewer
    const auto top = (int32_t) shared<uint32_t>(lane, kTop).load(std::memory_order_acquire);
    return (int32_t) shared<uint32_t>(lane, kBottom).load(std::memory_order_acquire) - top;
}
inline int onTheirWay(const void *s) {  // helpers woken that have not looked round yet (never too many, sometimes too few)
    const int n = shared<int32_t>(s, kHelpers).load(std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_seq_cst);  // the job is in its queue before this
    const int up = shared<int32_t>(s, kUp).load(std::memory_order_seq_cst);  // first this, then the lanes
    std::atomic_thread_fence(std::memory_order_seq_cst);
    int awake = 0;
    for (int i = 1; i <= n; i++) awake += shared<int32_t>(lanes(s) + (size_t) i * kLane, 0).load(std::memory_order_acquire) >= 0;
    return awake > up ? awake - up : 0;
}
// How many sleeping helpers really have to be woken; 0: none.
inline int needed(const void *s, const void *lane, int want, bool queued, int each) {
    if (queued) {  // the game thread queued something or stops waiting: the engine always wakes one here
        const int jobs = waiting(lane);
        if (jobs <= 0) return 0;
        const int coming = onTheirWay(s);
        return coming && jobs <= coming * each ? 0 : want;
    }
    const int left = want - onTheirWay(s);  // a job in parts asks for as many helpers as it has parts
    return left > 0 ? left : 0;
}
// "Look again": keeps a helper from falling asleep. True if it was asleep and has to be woken.
inline bool nudge(const void *lane, void *number) {
    auto &a = *(std::atomic<int32_t> *) number;
    const uint32_t from = (uint32_t) *(const uint16_t *) ((const char *) lane + kIndex) << 23;
    int32_t old = a.load(std::memory_order_relaxed);
    while (!a.compare_exchange_weak(old, (int32_t) ((((uint32_t) old + 1) & 0x7fffff) | from), std::memory_order_seq_cst)) {}
    return old < 0;
}
}
