// Item 4: Unity quality settings (frame rate, shadows, LOD, lights, texture resolution).
//
// libil2cpp exports il2cpp_resolve_icall, which returns Unity's native implementation of
// engine calls such as "UnityEngine.QualitySettings::set_shadowDistance". Settings must be
// changed on Unity's main thread, so we hook a cheap per-frame engine call that game scripts
// make from the main thread (Time.deltaTime and friends) and apply/re-apply from there.
// Values are only written when they differ, so the game's own settings menu can't silently
// undo them for long, and unchanged settings cost nothing.
#include "Common.h"

#include <dlfcn.h>
#include "xdl.h"
#include <pthread.h>
#include <unistd.h>

#include <climits>
#include <cstdint>
#include <cmath>

namespace fx {
namespace {

using ResolveIcall = void *(*)(const char *);

template<typename T> using Getter = T (*)();
template<typename T> using Setter = void (*)(T);

struct IntSetting {
    const char *name;
    Getter<int> get = nullptr;
    Setter<int> set = nullptr;
};
struct FloatSetting {
    const char *name;
    Getter<float> get = nullptr;
    Setter<float> set = nullptr;
};

IntSetting gTargetFps{"Application::targetFrameRate"};
IntSetting gShadowResolution{"QualitySettings::shadowResolution"};
IntSetting gShadowCascades{"QualitySettings::shadowCascades"};
IntSetting gPixelLights{"QualitySettings::pixelLightCount"};
IntSetting gTextureLimit{"QualitySettings::globalTextureMipmapLimit"};
IntSetting gAniso{"QualitySettings::anisotropicFiltering"};
IntSetting gAntiAliasing{"QualitySettings::antiAliasing"};
FloatSetting gShadowDistance{"QualitySettings::shadowDistance"};
FloatSetting gLodBias{"QualitySettings::lodBias"};

float (*orig_get_deltaTime)() = nullptr;
float (*orig_get_unscaledDeltaTime)() = nullptr;
float (*orig_get_time)() = nullptr;

std::atomic<int> gAppliedGeneration{-1};
std::atomic<double> gNextApply{0};
std::atomic<bool> gLoggedFirstApply{false};
thread_local bool tApplying = false;

template<typename S>
void resolve(ResolveIcall resolveIcall, S &setting) {
    std::string base = std::string("UnityEngine.") + setting.name;
    size_t sep = base.find("::");
    std::string cls = base.substr(0, sep + 2);
    std::string prop = base.substr(sep + 2);
    setting.get = reinterpret_cast<decltype(setting.get)>(resolveIcall((cls + "get_" + prop).c_str()));
    setting.set = reinterpret_cast<decltype(setting.set)>(resolveIcall((cls + "set_" + prop).c_str()));
    LOGI("unity %s: get=%p set=%p", setting.name, (void *) setting.get, (void *) setting.set);
}

// Resolved icalls are often one-instruction `b <target>` thunks (4 bytes) - too small to
// inline-hook safely. Follow such branches to the real function.
void *followThunks(void *p) {
    for (int i = 0; p && i < 4; i++) {
        uint32_t insn = *reinterpret_cast<const uint32_t *>(p);
        if ((insn & 0xFC000000u) != 0x14000000u) break;  // AArch64 unconditional B
        int64_t offset = (int64_t) ((int32_t) (insn << 6) >> 6) * 4;
        p = reinterpret_cast<char *>(p) + offset;
    }
    return p;
}

// Setter hooks: whatever value the game sets, ours wins (when configured).
void (*orig_setTargetFps)(int) = nullptr;
void (*orig_setPixelLights)(int) = nullptr;
void (*orig_setShadowDistance)(float) = nullptr;

void my_setTargetFps(int v) {
    int wanted = effectiveFps();
    orig_setTargetFps(wanted > 0 ? wanted : v);
}

void my_setPixelLights(int v) {
    int wanted = config().pixelLights;
    orig_setPixelLights(wanted >= 0 ? wanted : v);
}

void my_setShadowDistance(float v) {
    float wanted = config().shadowDistance;
    orig_setShadowDistance(wanted > 0 ? wanted : v);
}

void hookSetter(void *setter, void *replacement, void **orig, const char *what) {
    if (!setter) return;
    hookFunction(followThunks(setter), replacement, orig, what);
}

// Settings without a getter are written once per config change (their setters are hooked
// where possible, so later game writes can't undo them).
void applyInt(IntSetting &s, int wanted, bool enabled, bool force) {
    if (!enabled || !s.set) return;
    if (!s.get && !force) return;
    int current = s.get ? s.get() : INT_MIN;
    if (current != wanted) {
        s.set(wanted);
        LOGI("unity %s: %d -> %d", s.name, current, wanted);
    }
}

void applyFloat(FloatSetting &s, float wanted, bool enabled, bool force) {
    if (!enabled || !s.set) return;
    if (!s.get && !force) return;
    float current = s.get ? s.get() : NAN;
    if (std::isnan(current) || std::fabs(current - wanted) > 0.001f) {
        s.set(wanted);
        if (s.get) LOGI("unity %s: %.2f -> %.2f", s.name, current, wanted);
        else LOGI("unity %s set to %.2f", s.name, wanted);
    }
}

void applySettings(bool configChanged) {
    Config &c = config();
    applyInt(gTargetFps, effectiveFps(), effectiveFps() > 0, configChanged);
    applyFloat(gShadowDistance, c.shadowDistance, c.shadowDistance > 0, configChanged);
    applyInt(gShadowResolution, c.shadowResolution, c.shadowResolution >= 0, configChanged);
    applyInt(gShadowCascades, c.shadowCascades, c.shadowCascades > 0, configChanged);
    applyFloat(gLodBias, c.lodBias, c.lodBias > 0, configChanged);
    applyInt(gPixelLights, c.pixelLights, c.pixelLights >= 0, configChanged);
    applyInt(gTextureLimit, c.textureLimit, c.textureLimit >= 0, configChanged);
    applyInt(gAniso, 2 /* AnisotropicFiltering.ForceEnable */, c.anisotropy > 1, configChanged);
    // MSAA on Unity's own render targets, where the 3D scene is actually drawn.
    applyInt(gAntiAliasing, c.msaa, c.msaa == 2 || c.msaa == 4 || c.msaa == 8, configChanged);
}

// Called from the hooked per-frame engine calls; only acts on Unity's main thread and at
// most every 3 seconds (or right away after a config change).
void maybeApply() {
    if (tApplying || !threadNameIs("UnityMain")) return;
    double now = nowSec();
    int generation = config().generation.load();
    bool configChanged = generation != gAppliedGeneration.load();
    if (!configChanged && now < gNextApply.load()) return;
    tApplying = true;
    gAppliedGeneration = generation;
    gNextApply = now + 3.0;
    applySettings(configChanged);
    if (!gLoggedFirstApply.exchange(true)) LOGI("unity settings applied on the main thread");
    tApplying = false;
}

float my_get_deltaTime() {
    maybeApply();
    return orig_get_deltaTime();
}

float my_get_unscaledDeltaTime() {
    maybeApply();
    return orig_get_unscaledDeltaTime();
}

float my_get_time() {
    maybeApply();
    return orig_get_time();
}

void *waitForIl2cpp(void *) {
    // libil2cpp is loaded by Unity a little after the process starts, in the game's own
    // linker namespace - dlopen from ours can't see it, so find it with xdl (which walks
    // the loaded modules directly).
    void *handle = nullptr;
    for (int i = 0; i < 240 && handle == nullptr; i++) {
        handle = xdl_open("libil2cpp.so", XDL_DEFAULT);
        if (!handle) usleep(250 * 1000);
    }
    if (!handle) {
        LOGW("libil2cpp.so not found, Unity settings unavailable");
        return nullptr;
    }
    auto resolveIcall = reinterpret_cast<ResolveIcall>(xdl_sym(handle, "il2cpp_resolve_icall", nullptr));
    if (!resolveIcall) {
        resolveIcall = reinterpret_cast<ResolveIcall>(xdl_dsym(handle, "il2cpp_resolve_icall", nullptr));
    }
    if (!resolveIcall) {
        LOGW("il2cpp_resolve_icall not exported, Unity settings unavailable");
        return nullptr;
    }
    // The engine registers its icalls during startup; give it a moment.
    void *probe = nullptr;
    for (int i = 0; i < 120 && probe == nullptr; i++) {
        probe = resolveIcall("UnityEngine.Time::get_deltaTime");
        if (!probe) usleep(250 * 1000);
    }

    resolve(resolveIcall, gTargetFps);
    resolve(resolveIcall, gShadowResolution);
    resolve(resolveIcall, gShadowCascades);
    resolve(resolveIcall, gPixelLights);
    resolve(resolveIcall, gTextureLimit);
    if (!gTextureLimit.set) {  // name before Unity 2022.2
        gTextureLimit.name = "QualitySettings::masterTextureLimit";
        resolve(resolveIcall, gTextureLimit);
    }
    resolve(resolveIcall, gAniso);
    resolve(resolveIcall, gAntiAliasing);
    resolve(resolveIcall, gShadowDistance);
    resolve(resolveIcall, gLodBias);

    hookSetter((void *) gTargetFps.set, (void *) my_setTargetFps, (void **) &orig_setTargetFps, "Application.set_targetFrameRate");
    hookSetter((void *) gPixelLights.set, (void *) my_setPixelLights, (void **) &orig_setPixelLights, "QualitySettings.set_pixelLightCount");
    hookSetter((void *) gShadowDistance.set, (void *) my_setShadowDistance, (void **) &orig_setShadowDistance,
               "QualitySettings.set_shadowDistance");

    hookFunction(followThunks(probe), (void *) my_get_deltaTime, (void **) &orig_get_deltaTime, "Time.deltaTime");
    hookFunction(followThunks(resolveIcall("UnityEngine.Time::get_unscaledDeltaTime")),
                 (void *) my_get_unscaledDeltaTime, (void **) &orig_get_unscaledDeltaTime, "Time.unscaledDeltaTime");
    hookFunction(followThunks(resolveIcall("UnityEngine.Time::get_time")), (void *) my_get_time,
                 (void **) &orig_get_time, "Time.time");
    return nullptr;
}

}  // namespace

void startUnityTweaks() {
    if (!config().unityTweaks) {
        LOGI("Unity engine tweaks disabled in config (no engine hooks installed)");
        return;
    }
    pthread_t thread;
    if (pthread_create(&thread, nullptr, waitForIl2cpp, nullptr) == 0) {
        pthread_detach(thread);
    }
}

}  // namespace fx
