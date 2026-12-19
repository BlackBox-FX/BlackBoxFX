// The numbers behind the menu's Performance page: how long each addon and each graphics setting keeps
// the processor and the GPU busy. Nothing is measured unless the page is open.

#include "Common.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>

namespace fx {

std::atomic<bool> gPerfOn{false};

namespace {

constexpr double kSampleEvery = 0.25;   // GPU: one frame in this many seconds is measured
constexpr int kQueries = 64;
constexpr int kTimedParticles = 3;      // about this many particle draws are measured in such a frame, others each time

std::atomic<double> gOpenUntil{0};
std::atomic<int64_t> gCpu[2][kPerfParts];  // ns; [1]: drawing work, left out of the GPU-measured frames
std::atomic<int64_t> gGpu[kPerfParts];     // ns, over gSamples frames
std::atomic<int> gFrames{0}, gSampled{0}, gSamples{0};
std::atomic<int> gGameTid{0}, gDrawTid{0};
std::atomic<int> gMethod{0};               // 1 timer queries, 2 waiting for the GPU

thread_local int tPart = -1;       // what this thread is busy with
thread_local bool tDrawing = false;
thread_local double tSince = 0;

// drawing thread only
thread_local bool tSampling = false, tFirstSync = false;
thread_local int tGpuPart = -1, tParticleDraws = 0, tParticlesTimed = 0, tParticleStep = 1, tParticleTurn = 0;
thread_local double tGpuSince = 0, tNextSample = 0, tRoundTrip = 0, tParticleScale = 1;
thread_local double tFrameGpu[kPerfParts];
std::atomic<float> gRoundTripMs{0};

struct Queries {
    EGLContext context = EGL_NO_CONTEXT;
    bool supported = false, open = false;
    GLuint id[kQueries] = {};
    int part[kQueries] = {};
    int used = 0;       // asked for in the last measured frame, not read back yet
};
thread_local Queries tQ;
PFNGLGENQUERIESEXTPROC pGen = nullptr;
PFNGLBEGINQUERYEXTPROC pBegin = nullptr;
PFNGLENDQUERYEXTPROC pEnd = nullptr;
PFNGLGETQUERYOBJECTUIVEXTPROC pGetUiv = nullptr;
PFNGLGETQUERYOBJECTUI64VEXTPROC pGetUi64v = nullptr;

void useContext() {
    EGLContext now = eglGetCurrentContext();
    if (tQ.context == now) return;
    tQ = Queries();
    tQ.context = now;
    tSampling = false;
    const char *ext = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
    if (ext && strstr(ext, "GL_EXT_disjoint_timer_query")) {
        pGen = (PFNGLGENQUERIESEXTPROC) eglGetProcAddress("glGenQueriesEXT");
        pBegin = (PFNGLBEGINQUERYEXTPROC) eglGetProcAddress("glBeginQueryEXT");
        pEnd = (PFNGLENDQUERYEXTPROC) eglGetProcAddress("glEndQueryEXT");
        pGetUiv = (PFNGLGETQUERYOBJECTUIVEXTPROC) eglGetProcAddress("glGetQueryObjectuivEXT");
        pGetUi64v = (PFNGLGETQUERYOBJECTUI64VEXTPROC) eglGetProcAddress("glGetQueryObjectui64vEXT");
        if (pGen && pBegin && pEnd && pGetUiv && pGetUi64v) {
            pGen(kQueries, tQ.id);
            tQ.supported = true;
        }
    }
    gMethod = tQ.supported ? 1 : 2;
    LOGI("performance page: GPU time %s", tQ.supported ? "from timer queries" : "by waiting for the GPU in a few frames");
}

double waitForGpu() {
    glFinish();
    return nowSec();
}

// The drawing thread starts on `part` (-1: something that isn't ours).
void gpuSwitch(int part) {
    if (tQ.supported) {
        if (tQ.open) pEnd(GL_TIME_ELAPSED_EXT);
        tQ.open = false;
        if (part >= 0 && tQ.used < kQueries) {
            tQ.part[tQ.used] = part;
            pBegin(GL_TIME_ELAPSED_EXT, tQ.id[tQ.used++]);
            tQ.open = true;
        }
        tGpuPart = part;
        return;
    }
    double now = waitForGpu();
    if (tGpuPart >= 0) tFrameGpu[tGpuPart] += std::max(0.0, now - tGpuSince - tRoundTrip);
    if (tFirstSync) {  // what asking costs by itself, with nothing left to wait for
        tFirstSync = false;
        double a = waitForGpu(), b = waitForGpu();
        tRoundTrip = std::min(a - now, b - a);
        gRoundTripMs = (float) (tRoundTrip * 1000);
        now = b;
    }
    tGpuPart = part;
    tGpuSince = now;
}

void keepSample(const double *seconds) {
    for (int p = 0; p < kPerfParts; p++)
        gGpu[p] += (int64_t) (seconds[p] * 1e9 * (p == kPerfParticles ? tParticleScale : 1.0));
    ++gSamples;
}

// Timer queries answer a few frames later. False: still waiting.
bool collectQueries() {
    if (!tQ.used) return true;
    for (int i = 0; i < tQ.used; i++) {
        GLuint ready = 0;
        pGetUiv(tQ.id[i], GL_QUERY_RESULT_AVAILABLE_EXT, &ready);
        if (!ready) return false;
    }
    GLint disjoint = 0;
    glGetIntegerv(GL_GPU_DISJOINT_EXT, &disjoint);
    double seconds[kPerfParts] = {};
    for (int i = 0; i < tQ.used; i++) {
        GLuint64 ns = 0;
        pGetUi64v(tQ.id[i], GL_QUERY_RESULT_EXT, &ns);
        seconds[tQ.part[i]] += ns / 1e9;
    }
    tQ.used = 0;
    if (!disjoint) keepSample(seconds);
    return true;
}

// CPU time a thread of this process has used, in seconds. -1: unknown.
double threadCpu(int tid) {
    if (!tid) return -1;
    timespec t{};
    const clockid_t clock = (clockid_t) ((~(unsigned) tid << 3) | 6);  // the kernel's per-thread clock
    return clock_gettime(clock, &t) == 0 ? t.tv_sec + t.tv_nsec / 1e9 : -1;
}

// Real work only: waiting for the driver isn't counted, just like in the whole game's bars.
double workSec() {
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

void charge() {
    const double now = workSec();
    if (tPart >= 0 && !(tDrawing && tSampling)) gCpu[tDrawing][tPart] += (int64_t) ((now - tSince) * 1e9);
    tSince = now;
}

}  // namespace

// Entering a part stops the clock of the one around it, so nothing is counted twice.
void PerfScope::enter(int part, PerfKind kind) {
    on = true;
    before = tPart;
    beforeDrawing = tDrawing;
    charge();
    tPart = part;
    tDrawing = kind != kPerfCpu;
    gpu = kind == kPerfGpu && tSampling;
    if (gpu) {
        beforeGpu = tGpuPart;
        gpuSwitch(part);
    }
}

void PerfScope::leave() {
    charge();
    tPart = before;
    tDrawing = beforeDrawing;
    if (gpu && tSampling) gpuSwitch(beforeGpu);
}

bool perfTimesThisParticle() {
    if (!tSampling || (tParticleDraws++ + tParticleTurn) % tParticleStep) return false;
    tParticlesTimed++;
    return true;
}

void perfGameTick() {
    if (gPerfOn) gGameTid = gettid();
}

// Drawing thread, at the end of every frame.
void perfFrameEnd() {
    if (!gPerfOn) return;
    const double now = nowSec();
    gDrawTid = gettid();
    ++gFrames;
    useContext();
    if (tSampling) {
        if (tQ.open) pEnd(GL_TIME_ELAPSED_EXT);
        tQ.open = false;
        tSampling = false;
        tGpuPart = -1;
        ++gSampled;
        tParticleScale = tParticlesTimed ? tParticleDraws / (double) tParticlesTimed / kPerfRepeats : 0;
        tParticleStep = std::max(1, tParticleDraws / kTimedParticles);
        ++tParticleTurn;
        if (!tQ.supported) keepSample(tFrameGpu);
    }
    const bool ready = !tQ.supported || collectQueries();
    if (now > gOpenUntil) {  // the page was closed
        gPerfOn = false;
        return;
    }
    if (ready && now >= tNextSample) {
        tNextSample = now + kSampleEvery;
        tSampling = tFirstSync = true;
        tParticleDraws = tParticlesTimed = 0;
        memset(tFrameGpu, 0, sizeof tFrameGpu);
    }
}

// Called by the open page about once a second; gives what was measured since the last call ("" the first time).
// fps|frames|seconds|how the GPU was measured (0: not yet), then id|name|CPU|GPU: busy ms per second, -1 unknown.
std::string perfSnapshot() {
    static std::mutex one;
    static double last = 0, gameCpu = -1, drawCpu = -1;
    std::lock_guard<std::mutex> l(one);
    const double now = nowSec(), seconds = std::max(now - last, 0.001);
    const bool first = !gPerfOn || seconds > 3.0;
    last = now;
    gOpenUntil = now + 2.5;
    gPerfOn = true;
    const int frames = gFrames.exchange(0), sampled = gSampled.exchange(0), samples = gSamples.exchange(0);
    const int gameTid = gGameTid, drawTid = gDrawTid;
    const double game = threadCpu(gameTid), draw = threadCpu(drawTid);
    const double gameMs = gameCpu >= 0 && game >= gameCpu ? (game - gameCpu) * 1000 / seconds : -1;
    const double drawMs = drawCpu >= 0 && draw >= drawCpu ? (draw - drawCpu) * 1000 / seconds : -1;
    gameCpu = game;
    drawCpu = draw;
    double cpu[kPerfParts], gpu[kPerfParts];
    for (int p = 0; p < kPerfParts; p++) {
        const double other = gCpu[0][p].exchange(0) / 1e6, drawing = gCpu[1][p].exchange(0) / 1e6;
        const double g = gGpu[p].exchange(0) / 1e6;
        cpu[p] = (other + drawing * (frames > sampled ? frames / (double) (frames - sampled) : 1.0)) / seconds;
        gpu[p] = samples > 0 ? g / samples * frames / seconds : -1;
    }
    if (first) return "";

    const Config &c = config();
    char line[160];
    snprintf(line, sizeof line, "%.1f|%d|%.3f|%d\n", frames / seconds, frames, seconds, samples ? gMethod.load() : 0);
    std::string out = line;
    auto add = [&](const char *id, const char *name, double cpuMs, double gpuMs) {
        snprintf(line, sizeof line, "%s|%s|%.4f|%.4f\n", id, name, cpuMs, gpuMs);
        out += line;
    };
    auto part = [&](bool on, int p, const char *id, const char *name, bool usesGpu) {
        if (on) add(id, name, cpu[p], usesGpu ? gpu[p] : -1);
    };
    if (gameMs >= 0) add("game", gameTid == drawTid ? "Whole game" : "Whole game, main thread", gameMs, -1);
    if (gameTid != drawTid && drawMs >= 0) add("game2", "Whole game, drawing thread", drawMs, -1);
    const bool fx = c.enabled;
    part(fx, kPerfLook, "look", "Preset and colours", true);
    part(fx && c.fxaa, kPerfEdges, "edges", "Smooth edges", true);
    part(fx && c.temporalAa > 0, kPerfTaa, "taa", "Temporal smoothing", true);
    part(fx && c.bloom, kPerfBloom, "bloom", "Bloom", true);
    part(fx && c.depthEffects, kPerfDepth, "depth", "Depth effects", true);
    part(fx && c.depthEffects && c.zoneFogFix, kPerfFog, "fog", "Zone fog correction", true);
    part(fx && c.particles, kPerfParticles, "particles", "Enhanced particles", true);
    part(c.textureReplace, kPerfTextures, "textures", "HD textures", true);
    part(c.worldTweaks, kPerfWorld, "world", "View distance and crowds", false);
    part(c.addonNameplates, kPerfPlates, "plates", "Nameplates", false);
    part(c.addonMeter, kPerfMeter, "meter", "Damage meter", false);
    part(c.addonParty, kPerfParty, "party", c.addonRaid ? "Raid frames" : "Party frames", false);
    part(c.addonTimer, kPerfTimer, "timer", "Timers", false);
    part(c.addonAggro && (c.aggroPlates || c.aggroParty), kPerfAggro, "aggro", "Aggro", false);
    part(c.addonNameplates || c.addonMeter || c.addonParty || c.addonTimer, kPerfShared, "shared",
         "Shared by the addons", false);
    if (c.stats) LOGI("performance page: %d of %d frames measured, asking takes %.3f ms\n%s", sampled, frames,
                    gRoundTripMs.load(), out.c_str());
    return out;
}

}  // namespace fx
