// Items 5 + 8: scene depth capture and HUD exclusion.
//
// HUD: Unity's UI shaders (uGUI and TextMeshPro) all declare a "_ClipRect" uniform. When a
// Unity render thread first switches to such a program while drawing to the window, the 3D
// scene is complete, so the post-processing pass runs right then - before the HUD is drawn
// on top. If no UI program shows up in a frame, the pass falls back to running at swap.
//
// Depth: the window's depth buffer still holds the scene at that point. It is also grabbed
// just before Unity invalidates (discards) it at the end of the frame, whichever is first.
#include "Common.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include <vector>

namespace fx {
namespace {

void (*orig_glUseProgram)(GLuint) = nullptr;
void (*orig_glInvalidateFramebuffer)(GLenum, GLsizei, const GLenum *) = nullptr;
void (*orig_glDiscardFramebufferEXT)(GLenum, GLsizei, const GLenum *) = nullptr;
void *gSpare[8];

// Per render thread: which programs are UI (index = program id). 0 unknown, 1 UI, 2 not UI.
thread_local std::vector<signed char> tProgramKind;
thread_local EGLContext tKindContext = EGL_NO_CONTEXT;
thread_local bool tInHook = false;
std::atomic<int> gUiProgramsSeen{0};

bool isUiProgram(GLuint program) {
    EGLContext ctx = eglGetCurrentContext();
    if (ctx != tKindContext) {
        tProgramKind.clear();
        tKindContext = ctx;
    }
    if (program >= tProgramKind.size()) tProgramKind.resize(program + 64, 0);
    signed char &kind = tProgramKind[program];
    if (kind == 0) {
        // Covers plain uniforms and members of uniform blocks.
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

// A UI shader is about to be used. If it draws into the window or into a render target
// that covers most of the screen (Unity's main camera target), the 3D scene in it is done:
// run the effect on that target now, before the HUD goes on top.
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
    if (!tInHook && program != 0 && config().enabled && config().hudExclude && isUnityThread()) {
        tInHook = true;
        if (isUiProgram(program)) onUiProgram();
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

}  // namespace

// Lets the core skip its own hooks while it issues GL calls.
bool renderHooksBusy() { return tInHook; }
void setRenderHooksBusy(bool busy) { tInHook = busy; }

void installRenderHooks() {
    int spare = 0;
    hookAll("glUseProgram", (void *) my_glUseProgram, (void **) &orig_glUseProgram, spare);
    hookAll("glInvalidateFramebuffer", (void *) my_glInvalidateFramebuffer,
            (void **) &orig_glInvalidateFramebuffer, spare);
    hookAll("glDiscardFramebufferEXT", (void *) my_glDiscardFramebufferEXT,
            (void **) &orig_glDiscardFramebufferEXT, spare);
}

}  // namespace fx
