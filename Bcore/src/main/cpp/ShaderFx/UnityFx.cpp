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
std::atomic<bool> gApplied{false};
thread_local bool tApplying = false;

template<typename S>
void resolve(ResolveIcall resolveIcall, S &setting) {
    std::string base = std::string("UnityEngine.") + setting.name;
    size_t sep = base.find("::");
    std::string cls = base.substr(0, sep + 2);
    std::string prop = base.substr(sep + 2);
    setting.get = reinterpret_cast<decltype(setting.get)>(resolveIcall((cls + "get_" + prop).c_str()));
    setting.set = reinterpret_cast<decltype(setting.set)>(resolveIcall((cls + "set_" + prop).c_str()));
}

void *followThunks(void *p) {
#if defined(__aarch64__)  // these are 64-bit instructions; 32-bit jumps are left unhooked (see hookFunction)
    for (int i = 0; p && i < 4; i++) {
        uint32_t insn = *reinterpret_cast<const uint32_t *>(p);
        if ((insn & 0xFC000000u) != 0x14000000u) break;
        int64_t offset = (int64_t) ((int32_t) (insn << 6) >> 6) * 4;
        p = reinterpret_cast<char *>(p) + offset;
    }
#endif
    return p;
}

void (*orig_setTargetFps)(int) = nullptr;
void (*orig_setPixelLights)(int) = nullptr;
void (*orig_setShadowDistance)(float) = nullptr;

void my_setTargetFps(int v) {
    int wanted = effectiveFps();
    orig_setTargetFps(wanted > 0 ? wanted : v);
}

// What the game itself asked for: with the effects switched off that's what it gets.
std::atomic<int> gGameLights{-1};
std::atomic<float> gGameShadows{-1};
int wantedLights() { return config().enabled ? config().pixelLights.load() : -1; }
float wantedShadows() { return config().enabled ? config().shadowDistance.load() : -1.0f; }

void my_setPixelLights(int v) {
    gGameLights = v;
    int wanted = wantedLights();
    orig_setPixelLights(wanted >= 0 ? wanted : v);
}

void my_setShadowDistance(float v) {
    gGameShadows = v;
    float wanted = wantedShadows();
    orig_setShadowDistance(wanted > 0 ? wanted : v);
}

void hookSetter(void *setter, void *replacement, void **orig, const char *what) {
    if (!setter) return;
    hookFunction(followThunks(setter), replacement, orig, what);
}

void applyInt(IntSetting &s, int wanted, bool enabled, bool force) {
    if (!enabled || !s.set) return;
    if (!s.get && !force) return;
    int current = s.get ? s.get() : INT_MIN;
    if (current != wanted) {
        s.set(wanted);
    }
}

void applyFloat(FloatSetting &s, float wanted, bool enabled, bool force) {
    if (!enabled || !s.set) return;
    if (!s.get && !force) return;
    float current = s.get ? s.get() : NAN;
    if (std::isnan(current) || std::fabs(current - wanted) > 0.001f) {
        s.set(wanted);
    }
}

void applySettings(bool configChanged) {
    Config &c = config();
    applyInt(gTargetFps, effectiveFps(), effectiveFps() > 0, configChanged);
    // The setters are hooked: "set" here goes through the hook, so remember the game's own values around it.
    const int lights = gGameLights < 0 && gPixelLights.get ? gPixelLights.get() : gGameLights.load();
    const float shadows = gGameShadows;
    const bool on = c.enabled;
    applyFloat(gShadowDistance, on ? c.shadowDistance.load() : shadows, on ? c.shadowDistance > 0 : shadows > 0, configChanged);
    gGameShadows = shadows;
    applyInt(gShadowResolution, c.shadowResolution, on && c.shadowResolution >= 0, configChanged);
    applyInt(gShadowCascades, c.shadowCascades, on && c.shadowCascades > 0, configChanged);
    applyFloat(gLodBias, c.lodBias, on && c.lodBias > 0, configChanged);
    applyInt(gPixelLights, on ? c.pixelLights.load() : lights, on ? c.pixelLights >= 0 : lights >= 0, configChanged);
    gGameLights = lights;
    applyInt(gTextureLimit, c.textureLimit, c.textureLimit >= 0, configChanged);
    applyInt(gAniso, 2 , c.anisotropy > 1, configChanged);
    applyInt(gAntiAliasing, c.msaa, on && (c.msaa == 2 || c.msaa == 4 || c.msaa == 8), configChanged);
}

void maybeApply() {
    thread_local bool onMain = false;
    if (!onMain) onMain = threadNameIs("UnityMain");
    if (tApplying || !onMain) return;
    double now = nowSec();
    int generation = config().generation.load();
    bool configChanged = generation != gAppliedGeneration.load();
    if (!configChanged && now < gNextApply.load()) return;
    tApplying = true;
    gAppliedGeneration = generation;
    gNextApply = now + 3.0;
    applySettings(configChanged);
    gApplied = true;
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
    void *handle = nullptr;
    for (int i = 0; i < 240 && handle == nullptr; i++) {
        handle = xdl_open("libil2cpp.so", XDL_DEFAULT);
        if (!handle) usleep(250 * 1000);
    }
    if (!handle) {
        return nullptr;
    }
    auto resolveIcall = reinterpret_cast<ResolveIcall>(xdl_sym(handle, "il2cpp_resolve_icall", nullptr));
    if (!resolveIcall) {
        resolveIcall = reinterpret_cast<ResolveIcall>(xdl_dsym(handle, "il2cpp_resolve_icall", nullptr));
    }
    if (!resolveIcall) {
        return nullptr;
    }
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
    if (!gTextureLimit.set) {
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

}

bool unityScriptsRunning() {
    return gApplied.load();
}

void startUnityTweaks() {
    if (!config().unityTweaks) {
        return;
    }
    pthread_t thread;
    if (pthread_create(&thread, nullptr, waitForIl2cpp, nullptr) == 0) {
        pthread_detach(thread);
    }
}

}
