// Items 1 + 3: 32-bit colour and MSAA for the game's window surface.
//
// Unity picks a 16-bit (RGB565) EGL config without multisampling. When a Unity thread
// creates its context or surfaces, we substitute an equivalent config (same depth/stencil
// and API support) with 8-bit colour channels and the requested MSAA sample count. The
// context and every surface it is used with get the same substitute, so they stay
// compatible.
#include "Common.h"

#include <EGL/egl.h>

#include <map>
#include <mutex>

namespace fx {
namespace {

EGLContext (*orig_eglCreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint *) = nullptr;
EGLSurface (*orig_eglCreateWindowSurface)(EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint *) = nullptr;
EGLSurface (*orig_eglCreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint *) = nullptr;

std::mutex gLock;
std::map<EGLConfig, EGLConfig> gReplacement;  // original -> substitute (may map to itself)

EGLint attrib(EGLDisplay d, EGLConfig c, EGLint name) {
    EGLint v = 0;
    eglGetConfigAttrib(d, c, name, &v);
    return v;
}

EGLConfig findReplacement(EGLDisplay display, EGLConfig original) {
    int depthBits = config().colorDepth.load();
    int msaa = config().msaa.load();
    EGLint r = attrib(display, original, EGL_RED_SIZE);
    EGLint samples = attrib(display, original, EGL_SAMPLES);
    bool wantColor = depthBits >= 24 && r < 8;
    bool wantMsaa = msaa > 1 && samples < msaa;
    if (!wantColor && !wantMsaa) return original;

    EGLint depth = attrib(display, original, EGL_DEPTH_SIZE);
    EGLint stencil = attrib(display, original, EGL_STENCIL_SIZE);
    EGLint renderable = attrib(display, original, EGL_RENDERABLE_TYPE);
    EGLint surfaceType = attrib(display, original, EGL_SURFACE_TYPE);
    EGLint targetRed = wantColor ? 8 : r;
    EGLint targetSamples = wantMsaa ? msaa : samples;

    const EGLint query[] = {
            EGL_RED_SIZE, targetRed, EGL_GREEN_SIZE, wantColor ? 8 : attrib(display, original, EGL_GREEN_SIZE),
            EGL_BLUE_SIZE, wantColor ? 8 : attrib(display, original, EGL_BLUE_SIZE),
            EGL_DEPTH_SIZE, depth, EGL_STENCIL_SIZE, stencil,
            EGL_RENDERABLE_TYPE, renderable, EGL_SURFACE_TYPE, surfaceType,
            EGL_SAMPLE_BUFFERS, targetSamples > 1 ? 1 : 0, EGL_SAMPLES, targetSamples > 1 ? targetSamples : 0,
            EGL_NONE};
    EGLConfig candidates[64];
    EGLint count = 0;
    if (!eglChooseConfig(display, query, candidates, 64, &count) || count == 0) {
        LOGW("no %d-bit/%dx config available, keeping the game's config", wantColor ? 32 : 16, targetSamples);
        return original;
    }
    // Prefer an exact match: opaque 8:8:8 (no alpha, so the window stays opaque),
    // same depth/stencil, requested sample count.
    EGLConfig best = nullptr;
    int bestScore = -1;
    for (EGLint i = 0; i < count; i++) {
        EGLConfig c = candidates[i];
        int score = 0;
        if (attrib(display, c, EGL_RED_SIZE) == targetRed) score += 8;
        if (attrib(display, c, EGL_ALPHA_SIZE) == 0) score += 4;
        if (attrib(display, c, EGL_DEPTH_SIZE) == depth) score += 2;
        if (attrib(display, c, EGL_STENCIL_SIZE) == stencil) score += 2;
        if (attrib(display, c, EGL_SAMPLES) == targetSamples) score += 4;
        if (attrib(display, c, EGL_NATIVE_VISUAL_ID) != 0) score += 1;
        if (score > bestScore) {
            bestScore = score;
            best = c;
        }
    }
    if (best) {
        LOGI("EGL config upgrade: R%d A%d samples %d -> R%d A%d samples %d (depth %d stencil %d)",
             r, attrib(display, original, EGL_ALPHA_SIZE), samples,
             attrib(display, best, EGL_RED_SIZE), attrib(display, best, EGL_ALPHA_SIZE),
             attrib(display, best, EGL_SAMPLES), depth, stencil);
        return best;
    }
    return original;
}

EGLConfig replacementFor(EGLDisplay display, EGLConfig original) {
    std::lock_guard<std::mutex> g(gLock);
    auto it = gReplacement.find(original);
    if (it != gReplacement.end()) return it->second;
    EGLConfig replacement = findReplacement(display, original);
    gReplacement[original] = replacement;
    return replacement;
}

// Only touch configs used by Unity; the app's own UI renderer keeps its settings.
EGLConfig maybeReplace(EGLDisplay display, EGLConfig config) {
    return isUnityThread() ? replacementFor(display, config) : config;
}

EGLContext my_eglCreateContext(EGLDisplay d, EGLConfig c, EGLContext share, const EGLint *attribs) {
    return orig_eglCreateContext(d, maybeReplace(d, c), share, attribs);
}

EGLSurface my_eglCreateWindowSurface(EGLDisplay d, EGLConfig c, EGLNativeWindowType w, const EGLint *attribs) {
    EGLConfig replaced = maybeReplace(d, c);
    EGLSurface surface = orig_eglCreateWindowSurface(d, replaced, w, attribs);
    if (surface == EGL_NO_SURFACE && replaced != c) {
        LOGE("window surface with upgraded config failed (0x%x), retrying with the game's config",
             eglGetError());
        surface = orig_eglCreateWindowSurface(d, c, w, attribs);
    }
    return surface;
}

EGLSurface my_eglCreatePbufferSurface(EGLDisplay d, EGLConfig c, const EGLint *attribs) {
    return orig_eglCreatePbufferSurface(d, maybeReplace(d, c), attribs);
}

}  // namespace

void installEglConfigHooks() {
    if (config().colorDepth < 24 && config().msaa <= 1) {
        LOGI("colour/MSAA upgrade disabled in config");
        return;
    }
    hookFunction(findSymbol("libEGL.so", "eglCreateContext"), (void *) my_eglCreateContext,
                 (void **) &orig_eglCreateContext, "eglCreateContext");
    hookFunction(findSymbol("libEGL.so", "eglCreateWindowSurface"), (void *) my_eglCreateWindowSurface,
                 (void **) &orig_eglCreateWindowSurface, "eglCreateWindowSurface");
    hookFunction(findSymbol("libEGL.so", "eglCreatePbufferSurface"), (void *) my_eglCreatePbufferSurface,
                 (void **) &orig_eglCreatePbufferSurface, "eglCreatePbufferSurface");
}

}  // namespace fx
