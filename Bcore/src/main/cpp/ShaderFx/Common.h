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

struct Config {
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
    std::atomic<float> sceneNear{0}, sceneFar{0};
    std::atomic<int> sceneFbo{-1};
    std::atomic<bool> stats{true};

    std::atomic<int> colorDepth{32};
    std::atomic<int> msaa{4};
    std::atomic<int> anisotropy{16};
    std::atomic<bool> trilinear{true};
    std::atomic<bool> safeMode{false};
    std::atomic<bool> unityTweaks{true};
    std::atomic<int> targetFps{60};
    std::atomic<float> shadowDistance{120.0f};
    std::atomic<int> shadowResolution{3};
    std::atomic<int> shadowCascades{4};
    std::atomic<float> lodBias{2.0f};
    std::atomic<int> pixelLights{4};
    std::atomic<int> textureLimit{0};

    std::atomic<bool> thermalGuard{true};
    std::atomic<float> thermalLimit{43.0f};
    std::atomic<int> thermalLevel{0};
    std::atomic<float> batteryTemp{NAN};

    std::atomic<int> generation{0};
    std::atomic<bool> forceReload{false};

    std::atomic<float> lastFps{0};
    std::atomic<float> lastGpuMs{-1};
    std::atomic<float> lastCpuMs{0};

    std::mutex lock;
    std::string preset = "beautiful";
    std::string lut;
};

Config &config();

std::string currentPreset();
void setPreset(const std::string &name);
std::string currentLut();

void loadConfig();
void installDefaults();

int effectiveFps();

std::map<std::string, float> parseConstFloats(const std::string &source);
std::string applyConstFloats(std::string source, const std::map<std::string, float> &values);

bool readFile(const std::string &path, std::string &out);
void writeFile(const std::string &path, const std::string &content);
long mtimeOf(const std::string &path);
std::string path(const std::string &name);

double nowSec();
bool isUnityThread();
bool threadNameIs(const char *name);

bool hookFunction(void *address, void *replacement, void **orig, const char *what);
void *findSymbol(const char *library, const char *name);

void installEglConfigHooks();
void installTextureHooks();
void installRenderHooks();
void installRenderTargetHooks();
bool repairFramebuffer(int fbo);
void startUnityTweaks();
bool unityScriptsRunning();
void startChatBridge();
void queueChatLine(const std::string &name, const std::string &text, const std::string &channel);
std::string chatBridgeStatus();

void runEffectBeforeUi(int fbo, int x, int y, int width, int height);
void captureDepthNow();

void renderHooksEndFrame();
int drawsSinceDepthClear(int fbo);
void captureDepthBeforeClear(int fbo, int sceneDraws);

bool renderHooksBusy();
void setRenderHooksBusy(bool busy);

}
