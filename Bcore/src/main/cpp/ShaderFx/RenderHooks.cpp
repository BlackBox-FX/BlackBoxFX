#include "Common.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include <cstdio>
#include <cstring>
#include <vector>

namespace fx {
thread_local ZoneFog drawFog{};
namespace {

void (*orig_glUseProgram)(GLuint) = nullptr;
void (*orig_glInvalidateFramebuffer)(GLenum, GLsizei, const GLenum *) = nullptr;
void (*orig_glDiscardFramebufferEXT)(GLenum, GLsizei, const GLenum *) = nullptr;
void *gSpare[32];

void (*orig_glUniformMatrix4fv)(GLint,GLsizei,GLboolean,const GLfloat *) = nullptr;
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
// Projection uniforms belong to a render target and a depth pass. A shadow
// camera on another target must not switch the scene to the fallback planes.
struct PassClip { int fbo=-1; ClipPlanes planes; };
thread_local PassClip tClips[64];
void rememberProjection(int fbo, float nearZ, float farZ) {
    if (fbo<0 || !(nearZ>0 && farZ>nearZ && std::isfinite(farZ))) return;
    tClips[fbo%64]={fbo,{nearZ,farZ}};
}

// Keep the common range allocation-free. Larger names are sparse GL IDs,
// not array indices. Never merge independent framebuffers into one counter.
thread_local std::map<GLuint, int> *tExtraDraws = nullptr;

int &drawCount(GLuint fbo) {
    if (fbo < kMaxTrackedFbo) return tDrawsSinceClear[fbo];
    if (!tExtraDraws) tExtraDraws = new std::map<GLuint, int>();
    return (*tExtraDraws)[fbo];
}

// Only my_glUseProgram on a Unity thread sets this thread-local ID. Checking
// it first avoids another thread-name lookup for every draw call.
inline void countDraw() {
    if (tCurrentProgram == 0 || tInHook) return;
    ++drawCount(tDrawFbo);
}

void my_glBindFramebuffer(GLenum target, GLuint fbo) {
    if (!isUnityThread()) { orig_glBindFramebuffer(target, fbo); return; }
    // Only marks textures as drawn-into (no GL calls); their mipmaps are made at frame end.
    if (!tInHook && (target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER) && fbo != tDrawFbo && textureReplaceActive())
        texReplaceOnFramebufferLeave(tDrawFbo);
    if (target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER) tDrawFbo = fbo;
    orig_glBindFramebuffer(target, fbo);
}

void my_glClear(GLbitfield mask) {
    if (!tInHook && tCurrentProgram != 0 && (mask & GL_DEPTH_BUFFER_BIT)) {
        int &draws = drawCount(tDrawFbo);
        if (draws >= kSceneDrawsForSnapshot && depthTrackingActive()) {
            tInHook = true;
            captureDepthBeforeClear((int) tDrawFbo, draws);
            tInHook = false;
        }
        if (tClips[tDrawFbo%64].fbo==(int)tDrawFbo) tClips[tDrawFbo%64]={};
        draws = 0;
    }
    orig_glClear(mask);
}

void my_glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices) {
    countDraw();
    orig_glDrawElements(mode, count, type, indices);
}

void my_glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    countDraw();
    orig_glDrawArrays(mode, first, count);
}

void my_glDrawElementsInstanced(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei n) {
    countDraw();
    orig_glDrawElementsInstanced(mode, count, type, indices, n);
}

void my_glDrawRangeElements(GLenum mode, GLuint start, GLuint end, GLsizei count, GLenum type, const void *indices) {
    countDraw();
    orig_glDrawRangeElements(mode, start, end, count, type, indices);
}

struct ProgramInfo {
    signed char kind = 0;
    bool projChecked = false;
    GLint vpLoc = -1, zLoc = -1, projLoc = -1, fogParams = -1, fogColor = -1;
    float rgb[3]{};
    bool hasColor = false;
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
        for (auto &p:tClips) p={};
        drawFog = {};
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
        info.fogParams = glGetUniformLocation(program,"unity_FogParams");
        if (info.fogParams >= 0) info.fogColor = glGetUniformLocation(program,"unity_FogColor");
        info.vpLoc=glGetUniformLocation(program,"unity_MatrixVP");
        info.zLoc=glGetUniformLocation(program,"_ZBufferParams");
        info.projLoc = glGetUniformLocation(program, "_ProjectionParams");
        while (glGetError() != GL_NO_ERROR) {}
    }
}

void noteClipPlanes(float nearPlane, float farPlane) {
    GLint fbo = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
    rememberProjection(fbo,nearPlane,farPlane);
}

// Unity need not upload _ProjectionParams on every pass. Prefer a matrix
// sent to this framebuffer over a guess based on a previous frame.
void my_glUniformMatrix4fv(GLint loc, GLsizei count, GLboolean transpose, const GLfloat *m) {
    if (!tInHook && tCurrentProgram && loc>=0 && count==1 && m && !transpose &&
        tCurrentProgram<tPrograms.size() && tPrograms[tCurrentProgram].vpLoc==loc) {
        ClipPlanes p=perspectiveClip(m);
        if (p.nearZ) rememberProjection(tDrawFbo,p.nearZ,p.farZ);
    }
    orig_glUniformMatrix4fv(loc,count,transpose,m);
}

// ---- removing the game's uneven fog --------------------------------------------------------------
// Bright zones (e.g. winter zone 2) use linear fog that is solid by ~150 m, but the game only applies
// it to some objects: boulders, trees and fences turn into white cut-outs against unfogged cliffs.
// Switch that per-object fog off BEFORE the game's shaders run; evenZoneHaze (ShaderFx.cpp) then adds
// one haze by depth to everything. Never changes the draw distance. Tracked for every Unity program:
// Unity uploads a uniform only when it changes, so a missed upload would stay wrong.
struct FogProgram {
    bool checked = false, hasParams = false, hasColor = false, pushed = false, alpha = false;
    GLint params = -1, color = -1;
    float original[4]{}, rgb[3]{};
};
thread_local std::vector<FogProgram> *tFogPrograms = nullptr;
thread_local EGLContext tFogContext = EGL_NO_CONTEXT;
thread_local GLuint tFogProgram = 0;
void (*orig_glDeleteProgram)(GLuint) = nullptr;
// True from the early haze until the world camera is done: water, particles and other see-through things
// are drawn on top of the haze, so they need a distance fog of their own again.
thread_local bool tAlphaPhase = false;

void trackFogProgram(GLuint program) {
    tFogProgram = 0;
    if (!program) return;
    if (!tFogPrograms) tFogPrograms = new std::vector<FogProgram>();
    EGLContext ctx = eglGetCurrentContext();
    if (ctx != tFogContext) { tFogPrograms->clear(); tFogContext = ctx; }
    if (program >= tFogPrograms->size()) tFogPrograms->resize(program + 64);
    FogProgram &p = (*tFogPrograms)[program];
    if (!p.checked) {
        p.checked = true;
        p.params = glGetUniformLocation(program, "unity_FogParams");
        p.color = glGetUniformLocation(program, "unity_FogColor");
    }
    if (p.params >= 0 || p.color >= 0) tFogProgram = program;
}

void my_glDeleteProgram(GLuint program) {
    // IDs are reused after a zone change: forget the old uniform locations.
    if (tFogPrograms && program < tFogPrograms->size()) (*tFogPrograms)[program] = {};
    if (tFogProgram == program) tFogProgram = 0;
    orig_glDeleteProgram(program);
}

// unity_FogParams = density/sqrt(ln2), density/ln2, -1/(end-start), end/(end-start)
bool pushedFog(const FogProgram &p, float *out) {
    const float *v = p.original;
    if (!config().enabled || !config().zoneFogFix || !p.hasParams || !p.hasColor) return false;
    for (int i = 0; i < 4; i++) if (!std::isfinite(v[i])) return false;
    if (v[0] < 0 || std::fabs(v[1] - v[0] * 1.2011224f) > 0.01f * v[1] + 0.00001f) return false;
    if (!(v[2] < -0.00001f && v[3] > 0)) return false;
    if (0.299f * p.rgb[0] + 0.587f * p.rgb[1] + 0.114f * p.rgb[2] < 0.5f) return false;  // caves stay dark
    const float end = -v[3] / v[2], start = end + 1.f / v[2];
    if (!(end > start + 1.f)) return false;
    out[0] = out[1] = out[2] = 0;  // factor = z*0 + 1: this object keeps its full colour
    out[3] = 1;
    if (tAlphaPhase) {  // straight line close to the haze curve, instead of the game's solid white at 150 m
        const float far = std::max(end, config().worldTerrainDistance.load() * 0.4f), near = -5.f;
        out[0] = v[0];
        out[1] = v[1];
        out[2] = -1.f / (far - near);
        out[3] = far / (far - near);
        return true;
    }
    static std::atomic<int> logs{0};
    static thread_local float lastEnd = -1, lastStart = -1;
    if ((std::fabs(end - lastEnd) > 1 || std::fabs(start - lastStart) > 1) && logs++ < 40)
        LOGI("fog push: game fog %.1f..%.1f m -> off, colour %.2f %.2f %.2f", start, end, p.rgb[0], p.rgb[1], p.rgb[2]);
    lastEnd = end;
    lastStart = start;
    return true;
}

// True when the upload was handled here.
bool uploadFog(GLint location, GLsizei count, const GLfloat *value) {
    if (!tFogProgram || tInHook || !value || count != 1 || location < 0) return false;
    FogProgram &p = (*tFogPrograms)[tFogProgram];
    const bool isParams = location == p.params, isColor = location == p.color;
    if (!isParams && !isColor) return false;
    if (isParams) { memcpy(p.original, value, sizeof(p.original)); p.hasParams = true; }
    else { memcpy(p.rgb, value, sizeof(p.rgb)); p.hasColor = true; orig_glUniform4fv(location, 1, value); }
    if (p.params < 0) return true;
    // Colour and range arrive in either order; re-decide on both.
    float out[4];
    const bool push = pushedFog(p, out);
    if (push) orig_glUniform4fv(p.params, 1, out);
    else if (isParams || p.pushed) orig_glUniform4fv(p.params, 1, p.original);
    p.pushed = push;
    p.alpha = tAlphaPhase;
    return true;
}

// Unity uploads the fog only when it changes, so switch a program over when it is used in the other phase.
void syncFogPhase() {
    if (!tFogProgram || tInHook) return;
    FogProgram &p = (*tFogPrograms)[tFogProgram];
    if (!p.pushed || p.alpha == tAlphaPhase || p.params < 0) return;
    float out[4];
    const bool push = pushedFog(p, out);
    orig_glUniform4fv(p.params, 1, push ? out : p.original);
    p.pushed = push;
    p.alpha = tAlphaPhase;
}

void my_glUniform4fv(GLint location, GLsizei count, const GLfloat *value) {
    if (tCurrentProgram != 0 && !tInHook && location >= 0 && value && count >= 1 &&
        tCurrentProgram < tPrograms.size()) {
        ProgramInfo &info = tPrograms[tCurrentProgram];
        if (location == info.fogColor) {
            memcpy(info.rgb,value,sizeof(info.rgb));
            info.hasColor=true;
        } else if (location == info.fogParams && info.hasColor && zoneFogActive) {
            ZoneFog f;
            memcpy(f.rgb,info.rgb,sizeof(f.rgb));
            if (value[2]<-0.00001f && value[3]>0) {
                f.start=(1.f-value[3])/value[2];
                f.end=-value[3]/value[2];
                if (f.start>=0 && f.end>f.start+1 && f.end<10000) f.mode=1;
            } else if (value[1]>0 && value[1]<1.44f) {
                f.mode=2;
                f.density=value[1]*0.69314718f;
            }
            for (float v:f.rgb) if (!(v>=0 && v<=1)) f.mode=0;
            f.expires=nowSec()+0.35;
            drawFog=f;
        }
        if (info.zLoc==location && value[2]<0 && value[3]>0 &&
            std::isfinite(value[2]) && value[3]+value[2]>0)
            noteClipPlanes(1.f/value[3],1.f/(value[2]+value[3]));
        if (info.projLoc == location) noteClipPlanes(value[1], value[2]);
    }
    if (!uploadFog(location, count, value)) orig_glUniform4fv(location, count, value);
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
// Unity's own call after the world camera (onWorldCameraDone). While it arrives every frame there is no
// need to guess the start of the HUD from its shaders, which world-space UI could trigger too early.
thread_local bool tEventThisFrame = false, tEventLastFrame = false;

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
    if (!tInHook && isUnityThread()) {
        tCurrentProgram = 0;
        if (program && config().enabled && !effectAlreadyProcessed()) {
            tInHook = true;
            if (depthTrackingActive()) trackProgram(program);
            if (config().hudExclude && !tEventLastFrame && isUiProgram(program)) onUiProgram();
            if (effectAlreadyProcessed()) tCurrentProgram = 0;
            tInHook = false;
        }
        trackFogProgram(program);
        orig_glUseProgram(program);
        syncFogPhase();
        return;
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
    if (!tInHook && config().enabled && depthTrackingActive() && isUnityThread() &&
        discardsWindowDepth(target, count, attachments)) {
        tInHook = true;
        captureDepthNow();
        tInHook = false;
    }
    orig_glInvalidateFramebuffer(target, count, attachments);
}

void my_glDiscardFramebufferEXT(GLenum target, GLsizei count, const GLenum *attachments) {
    if (!tInHook && config().enabled && depthTrackingActive() && isUnityThread() &&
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

ClipPlanes projectionForDepth(int fbo) {
    if (fbo<0 || tClips[fbo%64].fbo!=fbo) return {};
    return tClips[fbo%64].planes;
}

int drawsSinceDepthClear(int fbo) {
    return fbo < 0 ? 0 : drawCount((GLuint) fbo);
}

// Called by Unity on its render thread, right after the world camera and before the HUD (overlay canvases
// are drawn after every camera, and Unity clears the depth for them only then).
void onWorldCameraEvent(int eventId) {
    if (eventId == kEventOpaqueDone) {
        if (tInHook || !isUnityThread() || !config().enabled || !config().hudExclude || !config().renderEvent ||
            effectAlreadyProcessed())
            return;
        tInHook = true;
        GLint fbo = 0, vp[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
        glGetIntegerv(GL_VIEWPORT, vp);
        tAlphaPhase = runEarlyHaze(fbo, vp[0], vp[1], vp[2], vp[3]);
        tInHook = false;
        return;
    }
    tAlphaPhase = false;
    if (tInHook || !isUnityThread() || !config().enabled || !config().hudExclude || !config().renderEvent ||
        effectAlreadyProcessed())
        return;
    tInHook = true;
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) {
        GLint fbo = 0, vp[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
        glGetIntegerv(GL_VIEWPORT, vp);
        LOGI("render event: world camera done, fbo %d viewport %dx%d at %d,%d", fbo, vp[2], vp[3], vp[0], vp[1]);
    }
    onUiProgram();
    if (effectAlreadyProcessed()) {
        tEventThisFrame = true;
        tCurrentProgram = 0;
    }
    tInHook = false;
}

bool frameUsedRenderEvent() { return tEventThisFrame; }

void renderHooksEndFrame() {
    tEventLastFrame = tEventThisFrame;
    tEventThisFrame = false;
    tAlphaPhase = false;
    for (auto &p:tClips) p={};
    memset(tDrawsSinceClear, 0, sizeof(tDrawsSinceClear));
    if (tExtraDraws) tExtraDraws->clear();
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
    hookAll("glDeleteProgram", (void *) my_glDeleteProgram, (void **) &orig_glDeleteProgram, spare);
    hookAll("glUniformMatrix4fv", (void *) my_glUniformMatrix4fv, (void **) &orig_glUniformMatrix4fv, spare);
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
