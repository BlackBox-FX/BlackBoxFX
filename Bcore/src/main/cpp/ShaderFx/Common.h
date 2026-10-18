// Shared configuration and helpers for the ShaderFx modules.
#pragma once

#include <android/log.h>

#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <string>

#define FX_TAG "ShaderFx"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, FX_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, FX_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, FX_TAG, __VA_ARGS__)

namespace fx {

constexpr const char *kDir = "/sdcard/Download/ShaderFx";

// Values from config.txt. Atomics because they are read from several render/game threads.
struct Config {
    // post-processing
    std::atomic<bool> enabled{true};
    std::atomic<bool> mipmaps{true};
    std::atomic<bool> bloom{true};
    std::atomic<float> bloomThreshold{0.72f};
    std::atomic<float> bloomRadius{1.0f};
    std::atomic<float> lutStrength{1.0f};
    std::atomic<bool> hudExclude{true};
    std::atomic<bool> depthEffects{true};
    std::atomic<float> cameraNear{0.3f};
    std::atomic<float> cameraFar{500.0f};
    std::atomic<bool> stats{true};

    // rendering upgrades (1-3: driver level, 4: Unity level)
    std::atomic<int> colorDepth{32};       // 16 = leave the game's choice alone
    std::atomic<int> msaa{4};              // 0 = off
    std::atomic<int> anisotropy{16};       // 0 = off
    std::atomic<bool> trilinear{true};
    std::atomic<bool> safeMode{false};     // set when ShaderFx/safe_mode exists: only the swap-time pass
    std::atomic<bool> unityTweaks{true};   // master switch for all Unity engine hooks
    std::atomic<int> targetFps{60};        // 0 = game default
    std::atomic<float> shadowDistance{120.0f};  // 0 = game default
    std::atomic<int> shadowResolution{3};  // 0..3 (Low..VeryHigh), -1 = game default
    std::atomic<int> shadowCascades{4};    // 0 = game default
    std::atomic<float> lodBias{2.0f};      // 0 = game default
    std::atomic<int> pixelLights{4};       // -1 = game default
    std::atomic<int> textureLimit{0};      // 0 = full resolution textures, -1 = game default

    // heat guard
    std::atomic<bool> thermalGuard{true};
    std::atomic<float> thermalLimit{43.0f};
    std::atomic<int> thermalLevel{0};      // 0 normal, 1 = 45 fps cap, 2 = 30 fps cap + no AO
    std::atomic<float> batteryTemp{NAN};

    std::atomic<int> generation{0};        // bumped on every config (re)load
    std::atomic<bool> forceReload{false};  // set by the in-game menu after it saves files

    // latest measurements, for the in-game menu
    std::atomic<float> lastFps{0};
    std::atomic<float> lastGpuMs{-1};
    std::atomic<float> lastCpuMs{0};

    std::mutex lock;                       // guards the strings below
    std::string preset = "beautiful";
    std::string lut;                       // .cube file name in kDir, empty = none
};

Config &config();

std::string currentPreset();
void setPreset(const std::string &name);
std::string currentLut();

// Parses config.txt (missing keys keep their current value).
void loadConfig();
// Writes bundled presets / LUTs / config / readme that are missing.
void installDefaults();

// Frame rate to request from Unity: target_fps, capped by the heat guard (0 = game default).
int effectiveFps();

// `const float NAME = value;` declarations in a preset source.
std::map<std::string, float> parseConstFloats(const std::string &source);
std::string applyConstFloats(std::string source, const std::map<std::string, float> &values);

bool readFile(const std::string &path, std::string &out);
void writeFile(const std::string &path, const std::string &content);
long mtimeOf(const std::string &path);
std::string path(const std::string &name);

double nowSec();
bool isUnityThread();
bool threadNameIs(const char *name);

// Hooks `address` (if non-null and not hooked yet) and stores the original in *orig.
bool hookFunction(void *address, void *replacement, void **orig, const char *what);
// Address of a GL/EGL symbol from the given library, or null.
void *findSymbol(const char *library, const char *name);

// Module entry points (called once from the library constructor).
void installEglConfigHooks();
void installTextureHooks();
void installRenderHooks();
void installRenderTargetHooks();
// Reverts a framebuffer we switched to MSAA back to single-sample; false if not ours.
bool repairFramebuffer(int fbo);
void startUnityTweaks();

// Implemented by the post-processing core, used by the render hooks.
// Runs the effect on framebuffer fbo (0 = window) inside the given region.
void runEffectBeforeUi(int fbo, int x, int y, int width, int height);
void captureDepthNow();

// Set while the core issues its own GL calls so the render hooks ignore them.
bool renderHooksBusy();
void setRenderHooksBusy(bool busy);

}  // namespace fx
