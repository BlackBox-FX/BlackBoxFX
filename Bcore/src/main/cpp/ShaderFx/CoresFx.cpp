// Unity ties nearly all of its threads (about 50) to the chip's fast cores. On a chip with only two of those, the game
// thread and the drawing thread then wait in line behind their own helpers while six cores sit idle. Here the helpers
// move to the other cores and those two threads keep the fast ones. Samsung Tab A (2 fast + 6 slow cores), in a busy
// town: about 13 -> 21 frames a second. Low-memory devices only so far; spread_threads=0 in config.txt turns it off.
#include "Common.h"

#include <dirent.h>
#include <pthread.h>
#include <sched.h>
#include <unistd.h>

namespace fx {
namespace {

std::atomic<int> gGameThread{0}, gDrawThread{0};

void *spread(void *) {
    const int cores = (int) sysconf(_SC_NPROCESSORS_CONF);
    cpu_set_t fast, rest;
    bool known = false;
    for (;;) {
        // New threads inherit the fast cores from the thread that made them, so look again now and then.
        sleep(3);
        const int game = gGameThread.load(), draw = gDrawThread.load();
        if (!game || !draw || game == draw) continue;
        if (!known) {
            if (sched_getaffinity(game, sizeof fast, &fast) != 0) continue;
            const int n = CPU_COUNT(&fast);
            if (n >= cores) continue;  // not tied to anything (yet)
            if (n != 2 || cores - n < 4) {
                return nullptr;
            }
            CPU_ZERO(&rest);
            for (int i = 0; i < cores; i++) if (!CPU_ISSET(i, &fast)) CPU_SET(i, &rest);
            known = true;
        }
        DIR *dir = opendir("/proc/self/task");
        if (!dir) continue;
        while (dirent *e = readdir(dir)) {
            const int tid = atoi(e->d_name);
            cpu_set_t has;
            if (tid <= 0 || tid == game || tid == draw || sched_getaffinity(tid, sizeof has, &has) != 0) continue;
            if (CPU_EQUAL(&has, &fast)) sched_setaffinity(tid, sizeof rest, &rest);
        }
        closedir(dir);
    }
}

}  // namespace

void coresGameThread() {
    if (!gGameThread.load(std::memory_order_relaxed)) gGameThread = gettid();
}

void coresDrawThread() {
    if (!gDrawThread.load(std::memory_order_relaxed)) gDrawThread = gettid();
}

void startCoreSpread() {
    if (!config().spreadThreads || !lowMemoryDevice()) return;
    pthread_t thread;
    if (pthread_create(&thread, nullptr, spread, nullptr) == 0) pthread_detach(thread);
}

}  // namespace fx
