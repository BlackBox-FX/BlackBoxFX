#include "Common.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include <cstdio>
#include <cstring>
#include <vector>

namespace fx {
namespace {

void (*orig_glUseProgram)(GLuint) = nullptr;
void (*orig_glInvalidateFramebuffer)(GLenum, GLsizei, const GLenum *) = nullptr;
void (*orig_glDiscardFramebufferEXT)(GLenum, GLsizei, const GLenum *) = nullptr;
void *gSpare[32];

void (*orig_glUniform4fv)(GLint, GLsizei, const GLfloat *) = nullptr;

thread_local GLuint tCurrentProgram = 0;
thread_local bool tInHook = false;

void (*orig_glBindFramebuffer)(GLenum, GLuint) = nullptr;
void (*orig_glClear)(GLbitfield) = nullptr;
void (*orig_glDrawElements)(GLenum, GLsizei, GLenum, const void *) = nullptr;
void (*orig_glDrawArrays)(GLenum, GLint, GLsizei) = nullptr;
void (*orig_glDrawElementsInstanced)(GLenum, GLsizei, GLenum, const void *, GLsizei) = nullptr;
void (*orig_glDrawRangeElements)(GLenum, GLuint, GLuint, GLsizei, GLenum, const void *) = nullptr;

constexpr int kMaxTrackedFbo = 64;
constexpr int kSceneDrawsForSnapshot = 8;
thread_local int tDrawsSinceClear[kMaxTrackedFbo];
thread_local GLuint tDrawFbo = 0;

int slot(GLuint fbo) { return fbo < kMaxTrackedFbo ? (int) fbo : kMaxTrackedFbo - 1; }

void countDraw() {
    if (tInHook || tCurrentProgram == 0) return;
    tDrawsSinceClear[slot(tDrawFbo)]++;
}

void my_glBindFramebuffer(GLenum target, GLuint fbo) {
    if (!isUnityThread()) { orig_glBindFramebuffer(target, fbo); return; }
    // Only marks textures as drawn-into (no GL calls); their mipmaps are made at frame end.
    if ((target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER) && fbo != tDrawFbo && textureReplaceActive())
        texReplaceOnFramebufferLeave(tDrawFbo);
    if (target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER) tDrawFbo = fbo;
    orig_glBindFramebuffer(target, fbo);
}

void my_glClear(GLbitfield mask) {
    if (!isUnityThread()) { orig_glClear(mask); return; }
    if (!tInHook && tCurrentProgram != 0 && (mask & GL_DEPTH_BUFFER_BIT)) {
        int s = slot(tDrawFbo);
        if (tDrawsSinceClear[s] >= kSceneDrawsForSnapshot && config().depthEffects) {
            tInHook = true;
            captureDepthBeforeClear((int) tDrawFbo, tDrawsSinceClear[s]);
            tInHook = false;
        }
        tDrawsSinceClear[s] = 0;
    }
    orig_glClear(mask);
}

void my_glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices) {
    if (!isUnityThread()) { orig_glDrawElements(mode, count, type, indices); return; }
    countDraw();
    orig_glDrawElements(mode, count, type, indices);
}

void my_glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    if (!isUnityThread()) { orig_glDrawArrays(mode, first, count); return; }
    countDraw();
    orig_glDrawArrays(mode, first, count);
}

void my_glDrawElementsInstanced(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei n) {
    if (!isUnityThread()) { orig_glDrawElementsInstanced(mode, count, type, indices, n); return; }
    countDraw();
    orig_glDrawElementsInstanced(mode, count, type, indices, n);
}

void my_glDrawRangeElements(GLenum mode, GLuint start, GLuint end, GLsizei count, GLenum type, const void *indices) {
    if (!isUnityThread()) { orig_glDrawRangeElements(mode, start, end, count, type, indices); return; }
    countDraw();
    orig_glDrawRangeElements(mode, start, end, count, type, indices);
}

struct ProgramInfo {
    signed char kind = 0;
    bool projChecked = false;
    GLint projLoc = -1;
};
// Pointer instead of a thread_local vector: no dynamic TLS initialiser (see ShaderFx.cpp).
thread_local std::vector<ProgramInfo> *tProgramsPtr = nullptr;
inline std::vector<ProgramInfo> &programsTls() {
    if (!tProgramsPtr) tProgramsPtr = new std::vector<ProgramInfo>();
    return *tProgramsPtr;
}
#define tPrograms (programsTls())
thread_local EGLContext tKindContext = EGL_NO_CONTEXT;
std::atomic<int> gUiProgramsSeen{0};

ProgramInfo &programInfo(GLuint program) {
    EGLContext ctx = eglGetCurrentContext();
    if (ctx != tKindContext) {
        tPrograms.clear();
        tKindContext = ctx;
    }
    if (program >= tPrograms.size()) tPrograms.resize(program + 64);
    return tPrograms[program];
}

void trackProgram(GLuint program) {
    tCurrentProgram = program;
    ProgramInfo &info = programInfo(program);
    if (!info.projChecked) {
        info.projChecked = true;
        info.projLoc = glGetUniformLocation(program, "_ProjectionParams");
        while (glGetError() != GL_NO_ERROR) {}
    }
}

thread_local int tClipLogs = 0;

void noteClipPlanes(float nearPlane, float farPlane) {
    if (!(nearPlane > 0.0f) || !(farPlane > nearPlane)) return;
    GLint fbo = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
    Config &c = config();
    float oldNear = c.sceneNear.load(), oldFar = c.sceneFar.load();
    bool changed = std::fabs(nearPlane - oldNear) > 0.001f * nearPlane || std::fabs(farPlane - oldFar) > 0.001f * farPlane;
    if (!changed && c.sceneFbo.load() == fbo) return;
    c.sceneNear = nearPlane;
    c.sceneFar = farPlane;
    c.sceneFbo = fbo;
    if (changed && tClipLogs < 40) {
        tClipLogs++;
        LOGI("game camera clip planes: near %.3f far %.1f (fbo %d)", nearPlane, farPlane, fbo);
    }
}

void my_glUniform4fv(GLint location, GLsizei count, const GLfloat *value) {
    if (!isUnityThread()) { orig_glUniform4fv(location, count, value); return; }
    if (tCurrentProgram != 0 && !tInHook && location >= 0 && value && count >= 1 &&
        tCurrentProgram < tPrograms.size()) {
        const ProgramInfo &info = tPrograms[tCurrentProgram];
        if (info.projLoc == location) noteClipPlanes(value[1], value[2]);
    }
    orig_glUniform4fv(location, count, value);
}

bool isUiProgram(GLuint program) {
    signed char &kind = programInfo(program).kind;
    if (kind == 0) {
        const GLchar *names[] = {"_ClipRect"};
        GLuint index = GL_INVALID_INDEX;
        glGetUniformIndices(program, 1, names, &index);
        bool ui = index != GL_INVALID_INDEX || glGetUniformLocation(program, "_ClipRect") >= 0;
        while (glGetError() != GL_NO_ERROR) {}
        kind = ui ? 1 : 2;
        if (ui) {
            int n = ++gUiProgramsSeen;
            if (n <= 3) LOGI("UI shader program detected (id %u)", program);
        }
    }
    return kind == 1;
}

bool drawingToWindow() {
    GLint fbo = -1;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
    return fbo == 0;
}

thread_local int tSplitLogs = 0;

void onUiProgram() {
    GLint fbo = 0, vp[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
    glGetIntegerv(GL_VIEWPORT, vp);
    EGLint winW = 0, winH = 0;
    EGLDisplay display = eglGetCurrentDisplay();
    EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
    eglQuerySurface(display, surface, EGL_WIDTH, &winW);
    eglQuerySurface(display, surface, EGL_HEIGHT, &winH);
    if (fbo == 0) {
        vp[0] = vp[1] = 0;
        vp[2] = winW;
        vp[3] = winH;
    }
    bool mainTarget = fbo == 0 || (float) vp[2] * vp[3] >= 0.4f * winW * winH;
    if (tSplitLogs < 6) {
        tSplitLogs++;
        LOGI("UI draw into fbo %d viewport %dx%d at %d,%d (window %dx%d) -> %s", fbo, vp[2], vp[3],
             vp[0], vp[1], winW, winH, mainTarget ? "effect before HUD" : "ignored (small target)");
    }
    if (mainTarget && vp[2] > 0 && vp[3] > 0) runEffectBeforeUi(fbo, vp[0], vp[1], vp[2], vp[3]);
}

void my_glUseProgram(GLuint program) {
    if (!tInHook && program != 0 && config().enabled && isUnityThread()) {
        tInHook = true;
        trackProgram(program);
        if (config().hudExclude && isUiProgram(program)) onUiProgram();
        tInHook = false;
    }
    orig_glUseProgram(program);
}

bool discardsWindowDepth(GLenum target, GLsizei count, const GLenum *attachments) {
    if (target != GL_FRAMEBUFFER && target != GL_DRAW_FRAMEBUFFER) return false;
    if (!drawingToWindow()) return false;
    for (GLsizei i = 0; i < count; i++) {
        if (attachments[i] == GL_DEPTH || attachments[i] == GL_DEPTH_EXT ||
            attachments[i] == GL_DEPTH_ATTACHMENT || attachments[i] == GL_DEPTH_STENCIL_ATTACHMENT) {
            return true;
        }
    }
    return false;
}

void my_glInvalidateFramebuffer(GLenum target, GLsizei count, const GLenum *attachments) {
    if (!tInHook && config().enabled && config().depthEffects && isUnityThread() &&
        discardsWindowDepth(target, count, attachments)) {
        tInHook = true;
        captureDepthNow();
        tInHook = false;
    }
    orig_glInvalidateFramebuffer(target, count, attachments);
}

void my_glDiscardFramebufferEXT(GLenum target, GLsizei count, const GLenum *attachments) {
    if (!tInHook && config().enabled && config().depthEffects && isUnityThread() &&
        discardsWindowDepth(target, count, attachments)) {
        tInHook = true;
        captureDepthNow();
        tInHook = false;
    }
    orig_glDiscardFramebufferEXT(target, count, attachments);
}

void hookAll(const char *name, void *replacement, void **orig, int &spare) {
    void *addresses[] = {findSymbol("libGLESv3.so", name), findSymbol("libGLESv2.so", name),
                         (void *) eglGetProcAddress(name)};
    for (void *address : addresses) {
        if (!address) continue;
        void **slot = *orig == nullptr ? orig : &gSpare[spare++ % 8];
        hookFunction(address, replacement, slot, name);
    }
}

}

int drawsSinceDepthClear(int fbo) {
    return fbo < 0 ? 0 : tDrawsSinceClear[slot((GLuint) fbo)];
}

void renderHooksEndFrame() {
    memset(tDrawsSinceClear, 0, sizeof(tDrawsSinceClear));
}

bool renderHooksBusy() { return tInHook; }
void setRenderHooksBusy(bool busy) { tInHook = busy; }

void installRenderHooks() {
    int spare = 0;
    hookAll("glUseProgram", (void *) my_glUseProgram, (void **) &orig_glUseProgram, spare);
    hookAll("glInvalidateFramebuffer", (void *) my_glInvalidateFramebuffer,
            (void **) &orig_glInvalidateFramebuffer, spare);
    hookAll("glDiscardFramebufferEXT", (void *) my_glDiscardFramebufferEXT,
            (void **) &orig_glDiscardFramebufferEXT, spare);
    hookAll("glUniform4fv", (void *) my_glUniform4fv, (void **) &orig_glUniform4fv, spare);
    hookAll("glBindFramebuffer", (void *) my_glBindFramebuffer, (void **) &orig_glBindFramebuffer, spare);
    hookAll("glClear", (void *) my_glClear, (void **) &orig_glClear, spare);
    hookAll("glDrawElements", (void *) my_glDrawElements, (void **) &orig_glDrawElements, spare);
    hookAll("glDrawArrays", (void *) my_glDrawArrays, (void **) &orig_glDrawArrays, spare);
    hookAll("glDrawElementsInstanced", (void *) my_glDrawElementsInstanced,
            (void **) &orig_glDrawElementsInstanced, spare);
    hookAll("glDrawRangeElements", (void *) my_glDrawRangeElements, (void **) &orig_glDrawRangeElements, spare);
}

}
