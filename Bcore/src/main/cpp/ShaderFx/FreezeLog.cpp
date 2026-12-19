#include "Common.h"

#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/time.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <unistd.h>
#include <vector>

// Writes down what was going on whenever a frame takes too long (ShaderFx/freezes.txt and logcat).
// The game thread and the drawing thread are timed separately. "busy" is the time the thread really ran
// on a CPU: a long frame with little busy time was waiting for something else.
namespace fx {
namespace {

constexpr double kFreezeSec = 0.050, kIgnoreSec = 10.0;  // longer: loading screen, or the app was in the background

struct Sums {
    std::atomic<int> count{0};
    std::atomic<long long> us{0}, worstUs{0};
};
Sums gSums[kFreezeKinds];
std::atomic<int> gNewTextures{0};
std::atomic<double> gLastGameTick{0};

std::mutex gLinesLock;
std::vector<std::string> &lines() { static auto *v = new std::vector<std::string>(); return *v; }

double cpuSec(clockid_t clock) {
    timespec t{};
    clock_gettime(clock, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

struct ThreadView {
    double at = 0, cpu = 0, process = 0;
    long diskFaults = 0;
    void read() {
        at = nowSec();
        cpu = cpuSec(CLOCK_THREAD_CPUTIME_ID);
        process = cpuSec(CLOCK_PROCESS_CPUTIME_ID);
        rusage u{};
        diskFaults = getrusage(RUSAGE_THREAD, &u) == 0 ? u.ru_majflt : 0;
    }
};

struct Taken { int count; double ms, worst; };
Taken take(int kind) {
    Sums &s = gSums[kind];
    return {s.count.exchange(0), s.us.exchange(0) / 1000.0, s.worstUs.exchange(0) / 1000.0};
}

void note(const char *text) {
    LOGW("%s", text);
    timeval tv{};
    gettimeofday(&tv, nullptr);
    tm lt{};
    localtime_r(&tv.tv_sec, &lt);
    char head[40];
    snprintf(head, sizeof(head), "%02d-%02d %02d:%02d:%02d.%03d  ", lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min,
             lt.tm_sec, (int) (tv.tv_usec / 1000));
    std::lock_guard<std::mutex> g(gLinesLock);
    if (lines().size() < 200) lines().push_back(std::string(head) + text);
}

// ---- which threads are busy while the game thread is late ------------------------------------------
// Wakes every 10 ms and normally only compares two numbers. When the game's tick is 30 ms late it reads every
// thread's CPU time, and again when the tick comes: the difference is who was working meanwhile.
struct ThreadTime { std::string name; long long ns; };

std::map<int, ThreadTime> threadTimes() {
    std::map<int, ThreadTime> out;
    DIR *dir = opendir("/proc/self/task");
    if (!dir) return out;
    auto read1 = [](int tid, const char *file, char *buf, size_t size) {
        char p[64];
        snprintf(p, sizeof(p), "/proc/self/task/%d/%s", tid, file);
        int fd = open(p, O_RDONLY | O_CLOEXEC);
        if (fd < 0) return false;
        ssize_t n = read(fd, buf, size - 1);
        close(fd);
        if (n <= 0) return false;
        buf[n] = 0;
        return true;
    };
    while (dirent *e = readdir(dir)) {
        int tid = atoi(e->d_name);
        char time[96], name[32];
        if (tid <= 0 || !read1(tid, "schedstat", time, sizeof(time)) || !read1(tid, "comm", name, sizeof(name))) continue;
        name[strcspn(name, "\n")] = 0;
        out[tid] = {name, atoll(time)};
    }
    closedir(dir);
    return out;
}

constexpr int kCallers = 8;
std::atomic<uintptr_t> gCallers[kCallers];

void *watchdog(void *) {
    const int self = gettid();
    uintptr_t named[kCallers] = {};
    for (;;) {
        usleep(10 * 1000);
        for (int i = 0; i < kCallers; i++) {
            uintptr_t c = gCallers[i].load();
            if (!c || named[i]) continue;
            named[i] = c;
            char t[220];
            snprintf(t, sizeof(t), "asset cleanup caller %d is %s", i + 1, gameMethodAt(c).c_str());
            note(t);
        }
        const double tick = gLastGameTick.load();
        double began = nowSec();
        if (tick <= 0 || began - tick < 0.030 || began - tick > 0.200) continue;
        auto before = threadTimes();
        while (gLastGameTick.load() == tick && nowSec() - began < 2.0) usleep(3 * 1000);
        auto after = threadTimes();
        const double ms = (nowSec() - began) * 1000;
        if (nowSec() - tick < kFreezeSec) continue;
        struct Group { int threads = 0; double ms = 0; };
        std::map<std::string, Group> groups;
        for (auto &kv : after) {
            auto old = before.find(kv.first);
            double used = (kv.second.ns - (old == before.end() ? 0 : old->second.ns)) / 1e6;
            if (kv.first == self || used < 1.0) continue;
            Group &g = groups[kv.second.name];
            g.threads++;
            g.ms += used;
        }
        std::vector<std::pair<std::string, Group>> rows(groups.begin(), groups.end());
        std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.second.ms > b.second.ms; });
        std::string text;
        for (size_t i = 0; i < rows.size() && i < 7; i++) {
            char t[64];
            snprintf(t, sizeof(t), "%s%s x%d %.0f", i ? ", " : "", rows[i].first.c_str(), rows[i].second.threads, rows[i].second.ms);
            text += t;
        }
        char head[90];
        snprintf(head, sizeof(head), "WHO was busy in the last %.0f ms (cpu ms): ", ms);
        note((head + text).c_str());
    }
    return nullptr;
}

thread_local ThreadView tBefore;
thread_local double tSwapMs = 0;

}

void freezeAdd(int kind, double seconds) {
    Sums &s = gSums[kind];
    long long us = (long long) (seconds * 1e6);
    s.count++;
    s.us += us;
    if (us > s.worstUs.load()) s.worstUs = us;
}

void freezeNewTexture() { gNewTextures++; }

void freezeSwapBegin() {
    ThreadView now;
    now.read();
    const double gap = now.at - tBefore.at;
    Taken fx = take(kFreezeEffects), hd = take(kFreezeTextures), mips = take(kFreezeMips);
    int made = gNewTextures.exchange(0);
    if (tBefore.at > 0 && gap >= kFreezeSec && gap < kIgnoreSec) {
        char t[420];
        snprintf(t, sizeof(t),
                 "FREEZE draw %.0f ms: busy %.0f, waiting for the screen %.0f | ours: effects %.1f, HD textures %d in %.1f "
                 "(worst %.1f), mipmaps %.1f | game made %d textures | disk faults %ld | whole app cpu %.0f ms | game thread last seen %.0f ms ago",
                 gap * 1000, (now.cpu - tBefore.cpu) * 1000, tSwapMs, fx.ms, hd.count, hd.ms, hd.worst, mips.ms, made,
                 now.diskFaults - tBefore.diskFaults, (now.process - tBefore.process) * 1000,
                 (now.at - gLastGameTick.load()) * 1000);
        note(t);
    }
    tBefore = now;
    tSwapMs = 0;
}

void freezeSwapDone(double seconds) { tSwapMs = seconds * 1000; }

void freezeAssetCleanup(uintptr_t caller) {
    int id = 0;
    for (int i = 0; i < kCallers && !id; i++) {
        uintptr_t c = gCallers[i].load();
        if (!c) gCallers[i] = caller;
        if (!c || c == caller) id = i + 1;
    }
    char t[80];
    snprintf(t, sizeof(t), "CLEANUP of unused assets asked for by caller %d", id);
    note(t);
}

void freezeGameTick(long long heapUsed, int scriptCleanups) {
    static long long heapBefore = 0;
    static int cleanupsBefore = 0;
    static bool watching = false;
    if (!watching) {
        watching = true;
        pthread_t t;
        if (pthread_create(&t, nullptr, watchdog, nullptr) == 0) pthread_detach(t);
    }
    ThreadView now;
    now.read();
    const double gap = now.at - tBefore.at;
    Taken limits = take(kFreezeLimits), addons = take(kFreezeAddons);
    if (tBefore.at > 0 && gap >= kFreezeSec && gap < kIgnoreSec) {
        char t[320];
        snprintf(t, sizeof(t),
                 "FREEZE game %.0f ms: busy %.0f | ours: world limits %.1f, addons %.1f | script memory %+.1f MB (now %.0f), cleanups %d | "
                 "disk faults %ld | whole app cpu %.0f ms",
                 gap * 1000, (now.cpu - tBefore.cpu) * 1000, limits.ms, addons.ms, (heapUsed - heapBefore) / 1048576.0,
                 heapUsed / 1048576.0, scriptCleanups - cleanupsBefore, now.diskFaults - tBefore.diskFaults, (now.process - tBefore.process) * 1000);
        note(t);
    }
    heapBefore = heapUsed;
    cleanupsBefore = scriptCleanups;
    tBefore = now;
    gLastGameTick = now.at;
}

// File watcher thread, once a second: never write files from the threads being measured.
void freezeFlush() {
    static bool started = false;
    std::vector<std::string> out;
    {
        std::lock_guard<std::mutex> g(gLinesLock);
        out.swap(lines());
    }
    if (out.empty() && started) return;
    std::string file = path("freezes.txt");
    if (!started) {
        std::string old;
        if (readFile(file, old) && old.size() > 256 * 1024) rename(file.c_str(), path("freezes.old.txt").c_str());
    }
    FILE *f = fopen(file.c_str(), "a");
    if (!f) return;
    if (!started) fprintf(f, "\n==== game started, frames over %.0f ms are listed ====\n", kFreezeSec * 1000);
    started = true;
    for (const auto &l : out) fprintf(f, "%s\n", l.c_str());
    fclose(f);
}

}
