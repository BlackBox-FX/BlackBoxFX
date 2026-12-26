#include "Common.h"
#include "ParticleFx.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <ctime>
#include <set>
#include <string>
#include <vector>

namespace fx {
thread_local ZoneFog drawFog{};
namespace {

void (*orig_glShaderSource)(GLuint, GLsizei, const GLchar *const *, const GLint *) = nullptr;

// Unity may compile on a worker context. Inspect only matching GLES fragments.
// Prepare both modes once so the menu never recompiles a live program.
void my_glShaderSource(GLuint shader, GLsizei n, const GLchar *const *parts, const GLint *lengths) {
    auto original = [&] { orig_glShaderSource(shader,n,parts,lengths); };
    if (!shader || !parts || n<1 || n>64) return original();
    std::string source;
    for (int i=0;i<n;++i) {
        if (!parts[i]) return original();
        const size_t len = lengths && lengths[i]>=0 ? size_t(lengths[i]) : strlen(parts[i]);
        if (len>65536-source.size()) return original();
        source.append(parts[i],len);
    }
    if (source.find("SV_Target0")!=std::string::npos) ++config().particleSources;
    if (!particle::enhance(source)) return original();
    GLint type=0;
    glGetShaderiv(shader, GL_SHADER_TYPE, &type);
    if (type!=GL_FRAGMENT_SHADER) return original();
    ++config().particleMatches;
    const char *text=source.c_str();
    orig_glShaderSource(shader,1,&text,nullptr);
    // Validate the opt-in variant. On a driver rejection Unity's subsequent
    // glCompileShader will see the original unmodified source.
    glCompileShader(shader);
    GLint ok=0;
    glGetShaderiv(shader,GL_COMPILE_STATUS,&ok);
    if (!ok) {
        ++config().particleRejects;
        original();
    }
}

void (*orig_glUseProgram)(GLuint) = nullptr;
void (*orig_glInvalidateFramebuffer)(GLenum, GLsizei, const GLenum *) = nullptr;
void (*orig_glDiscardFramebufferEXT)(GLenum, GLsizei, const GLenum *) = nullptr;
void *gSpare[32];

void (*orig_glUniformMatrix4fv)(GLint,GLsizei,GLboolean,const GLfloat *) = nullptr;
void (*orig_glUniform4fv)(GLint, GLsizei, const GLfloat *) = nullptr;
void (*orig_glUniform1fv)(GLint, GLsizei, const GLfloat *) = nullptr;

// What every draw touches lies together: on 32-bit each use of a thread_local is a lookup of its own.
constexpr int kMaxTrackedFbo = 64;
struct Hot {
    GLuint program = 0, drawFbo = 0;
    bool inHook = false, particleBound = false, particleOn = false;
    int particleDraws = 0, particleApplied = 0;
    int drawsSinceClear[kMaxTrackedFbo] = {};
};
thread_local Hot tHot;
#define tCurrentProgram (tHot.program)
#define tInHook (tHot.inHook)
#define tDrawFbo (tHot.drawFbo)
#define tDrawsSinceClear (tHot.drawsSinceClear)
// The particle effect needs the blend and depth state at every draw, the haze once a frame (asking the driver for it is a
// round trip each time). Without either the state is not followed. Decided once per frame.
std::atomic<bool> gFollowState{true};
std::atomic<bool> gParticleEffect{true};

void (*orig_glBindFramebuffer)(GLenum, GLuint) = nullptr;
void (*orig_glClear)(GLbitfield) = nullptr;
void (*orig_glDrawElements)(GLenum, GLsizei, GLenum, const void *) = nullptr;
void (*orig_glDrawArrays)(GLenum, GLint, GLsizei) = nullptr;
void (*orig_glDrawElementsInstanced)(GLenum, GLsizei, GLenum, const void *, GLsizei) = nullptr;
void (*orig_glDrawRangeElements)(GLenum, GLuint, GLuint, GLsizei, GLenum, const void *) = nullptr;

void (*orig_glDrawElementsBaseVertex[3])(GLenum, GLsizei, GLenum, const void *, GLint) = {};
void (*orig_glDrawElementsInstancedBaseVertex[3])(GLenum, GLsizei, GLenum, const void *, GLsizei, GLint) = {};
void (*orig_glDrawArraysInstanced)(GLenum, GLint, GLsizei, GLsizei) = nullptr;
void (*orig_glEnable)(GLenum) = nullptr;
void (*orig_glDisable)(GLenum) = nullptr;
void (*orig_glDepthMask)(GLboolean) = nullptr;
void (*orig_glBlendFunc)(GLenum, GLenum) = nullptr;
void (*orig_glBlendFuncSeparate)(GLenum, GLenum, GLenum, GLenum) = nullptr;
void (*orig_glBlendFuncSeparatei)(GLuint, GLenum, GLenum, GLenum, GLenum) = nullptr;
void (*orig_glBlendEquation)(GLenum) = nullptr;
void (*orig_glBlendEquationSeparate)(GLenum, GLenum) = nullptr;
void (*orig_glBlendEquationi)(GLuint, GLenum) = nullptr;
void (*orig_glBlendEquationSeparatei)(GLuint, GLenum, GLenum) = nullptr;

// The blend and depth state as last set on this thread, so a particle draw needn't ask the driver.
struct DrawState {
    enum { kBlend = 1, kDepth = 2, kWrites = 4, kFunc = 8, kEquation = 16, kAll = 31 };
    unsigned known = 0;
    bool blend = false, depth = false, writes = true;
    GLint src = 0, dst = 0, sa = 0, da = 0, eq = 0, eqA = 0;
    void query() {
        blend = glIsEnabled(GL_BLEND);
        depth = glIsEnabled(GL_DEPTH_TEST);
        GLboolean w = GL_TRUE;
        glGetBooleanv(GL_DEPTH_WRITEMASK, &w);
        writes = w;
        glGetIntegerv(GL_BLEND_SRC_RGB, &src);
        glGetIntegerv(GL_BLEND_DST_RGB, &dst);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &sa);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &da);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &eq);
        glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &eqA);
        known = kAll;
    }
    bool same(const DrawState &o) const {
        return blend == o.blend && depth == o.depth && writes == o.writes && src == o.src && dst == o.dst &&
               sa == o.sa && da == o.da && eq == o.eq && eqA == o.eqA;
    }
};
thread_local DrawState tState;

constexpr GLenum kCapNames[GameState::kCaps] = {GL_BLEND, GL_DEPTH_TEST, GL_SCISSOR_TEST, GL_STENCIL_TEST, GL_CULL_FACE,
                                                 GL_SAMPLE_ALPHA_TO_COVERAGE, GL_SAMPLE_COVERAGE, GL_RASTERIZER_DISCARD};
constexpr unsigned kAllCaps = (1u << GameState::kCaps) - 1;
thread_local unsigned tCaps = 0, tCapsKnown = 0;  // a bit for each of kCapNames

void noteCap(GLenum cap, bool on) {
    int i = 0;
    switch (cap) {
        case GL_BLEND: tState.blend = on; tState.known |= DrawState::kBlend; break;
        case GL_DEPTH_TEST: tState.depth = on; tState.known |= DrawState::kDepth; i = 1; break;
        case GL_SCISSOR_TEST: i = 2; break;
        case GL_STENCIL_TEST: i = 3; break;
        case GL_CULL_FACE: i = 4; break;
        case GL_SAMPLE_ALPHA_TO_COVERAGE: i = 5; break;
        case GL_SAMPLE_COVERAGE: i = 6; break;
        case GL_RASTERIZER_DISCARD: i = 7; break;
        default: return;
    }
    tCapsKnown |= 1u << i;
    tCaps = on ? tCaps | 1u << i : tCaps & ~(1u << i);
}
void my_glEnable(GLenum cap) { if (gFollowState.load(std::memory_order_relaxed)) noteCap(cap, true); orig_glEnable(cap); }
void my_glDisable(GLenum cap) { if (gFollowState.load(std::memory_order_relaxed)) noteCap(cap, false); orig_glDisable(cap); }
void my_glDepthMask(GLboolean on) {
    if (gFollowState.load(std::memory_order_relaxed)) {
        tState.writes = on;
        tState.known |= DrawState::kWrites;
    }
    orig_glDepthMask(on);
}
void noteFunc(GLenum s, GLenum d, GLenum sa, GLenum da) {
    if (!gFollowState.load(std::memory_order_relaxed)) return;
    tState.src = (GLint) s; tState.dst = (GLint) d; tState.sa = (GLint) sa; tState.da = (GLint) da;
    tState.known |= DrawState::kFunc;
}
void my_glBlendFunc(GLenum s, GLenum d) { noteFunc(s, d, s, d); orig_glBlendFunc(s, d); }
void my_glBlendFuncSeparate(GLenum s, GLenum d, GLenum sa, GLenum da) {
    noteFunc(s, d, sa, da);
    orig_glBlendFuncSeparate(s, d, sa, da);
}
void noteEquation(GLenum rgb, GLenum a) { if (!gFollowState.load(std::memory_order_relaxed)) return; tState.eq = (GLint) rgb; tState.eqA = (GLint) a; tState.known |= DrawState::kEquation; }
void my_glBlendEquation(GLenum e) { noteEquation(e, e); orig_glBlendEquation(e); }
void my_glBlendEquationSeparate(GLenum rgb, GLenum a) { noteEquation(rgb, a); orig_glBlendEquationSeparate(rgb, a); }
// Per-target versions: ask the driver again at the next particle draw.
void my_glBlendFuncSeparatei(GLuint i, GLenum s, GLenum d, GLenum sa, GLenum da) {
    tState.known &= ~DrawState::kFunc;
    orig_glBlendFuncSeparatei(i, s, d, sa, da);
}
void my_glBlendEquationi(GLuint i, GLenum e) { tState.known &= ~DrawState::kEquation; orig_glBlendEquationi(i, e); }
void my_glBlendEquationSeparatei(GLuint i, GLenum rgb, GLenum a) {
    tState.known &= ~DrawState::kEquation;
    orig_glBlendEquationSeparatei(i, rgb, a);
}

constexpr int kSceneDrawsForSnapshot = 8;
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
inline void countDraw(bool scene = true) {
    Hot &h = tHot;
    if (h.inHook) return;
    if (h.particleBound) {
        ++h.particleDraws;
        if (h.particleOn) ++h.particleApplied;
    }
    if (!scene || h.program == 0) return;
    if (h.drawFbo < kMaxTrackedFbo) ++h.drawsSinceClear[h.drawFbo];
    else ++drawCount(h.drawFbo);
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
#include "LinkedParticle.h"
thread_local GLuint skippedCurrent = 0;  // an effect-like shader the particle pass does not support
struct FogProgram {
    LinkedParticle particle{};
    bool checked = false, hasParams = false, hasColor = false, pushed = false, alpha = false, on = false;
    GLint params = -1, color = -1, ember = -1;
    float original[4]{}, rgb[3]{};
};
thread_local std::vector<FogProgram> *tFogPrograms = nullptr;
thread_local EGLContext tFogContext = EGL_NO_CONTEXT;
thread_local GLuint tFogProgram = 0;
void (*orig_glDeleteProgram)(GLuint) = nullptr;
// True from the early haze until the world camera is done: water, particles and other see-through things
// are drawn on top of the haze, so they need a distance fog of their own again.
thread_local bool tAlphaPhase = false;
// The game's own fog is only taken off while something draws the even haze instead. Decided once per frame.
thread_local bool tFogOn = false;

void decideFog() {
    const Config &c = config();
    const bool particles = c.enabled && c.particles, follow = particles || (c.zoneFogFix && earlyHazeWorking());
    gParticleEffect.store(particles, std::memory_order_relaxed);
    if (follow && !gFollowState.load(std::memory_order_relaxed)) { tState.known = 0; tCapsKnown = 0; }  // what was missed is unknown
    gFollowState.store(follow, std::memory_order_relaxed);
    tFogOn = c.zoneFogFix && (earlyHazeWorking() || (c.enabled && c.depthEffects && c.hudExclude));
}

void trackFogProgram(GLuint program) {
    tFogProgram = 0;
    if (!program) return;
    if (!tFogPrograms) tFogPrograms = new std::vector<FogProgram>();
    EGLContext ctx = eglGetCurrentContext();
    if (ctx != tFogContext) { tFogPrograms->clear(); tParticlePasses.clear(); tFogContext = ctx; tState.known = 0; }
    if (program >= tFogPrograms->size()) tFogPrograms->resize(program + 64);
    FogProgram &p = (*tFogPrograms)[program];
    if (!p.checked) {
        p.checked = true;
        p.ember = glGetUniformLocation(program,"bbfxEmber");
        if (p.ember<0) p.particle.inspect(program);
        if (p.particle.program && gParticleEffect.load(std::memory_order_relaxed)) {  // now, not when it is first drawn
            const bool was = tInHook;
            tInHook = true;
            p.particle.build();
            tInHook = was;
        }
        p.params = glGetUniformLocation(program, "unity_FogParams");
        p.color = glGetUniformLocation(program, "unity_FogColor");
    }
    if (p.params >= 0 || p.color >= 0) tFogProgram = program;
}

void my_glDeleteProgram(GLuint program) {
    // IDs are reused after a zone change: forget the old uniform locations.
    if (tFogPrograms && program < tFogPrograms->size() && eglGetCurrentContext()==tFogContext) {
        (*tFogPrograms)[program] = {};  // the effect's own program is shared: it stays
        if(linkedCurrent==program) linkedCurrent=0;
        if(skippedCurrent==program) skippedCurrent=0;
    }
    if (tFogProgram == program) tFogProgram = 0;
    orig_glDeleteProgram(program);
}

// unity_FogParams = density/sqrt(ln2), density/ln2, -1/(end-start), end/(end-start)
bool pushedFog(const FogProgram &p, float *out) {
    const float *v = p.original;
    if (!tFogOn || !p.hasParams || !p.hasColor) return false;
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
    p.on = tFogOn;
    return true;
}

// Unity uploads the fog only when it changes, so switch a program over when it is used in the other phase,
// or after the correction went on or off.
void syncFogPhase() {
    if (!tFogProgram || tInHook) return;
    FogProgram &p = (*tFogPrograms)[tFogProgram];
    if (p.params < 0 || !p.hasParams || (p.on == tFogOn && (!p.pushed || p.alpha == tAlphaPhase))) return;
    float out[4];
    const bool push = pushedFog(p, out);
    if (push || p.pushed) orig_glUniform4fv(p.params, 1, push ? out : p.original);
    p.pushed = push;
    p.alpha = tAlphaPhase;
    p.on = tFogOn;
}

void my_glUniform1fv(GLint location, GLsizei count, const GLfloat *value) {
    if (linkedCurrent && !tInHook && location >= 0 && value && count == 1 && tFogPrograms && linkedCurrent < tFogPrograms->size())
        (*tFogPrograms)[linkedCurrent].particle.noteFloat(location, *value);
    orig_glUniform1fv(location, count, value);
}

void my_glUniform4fv(GLint location, GLsizei count, const GLfloat *value) {
    if (linkedCurrent && !tInHook && location >= 0 && value && count >= 1 && tFogPrograms && linkedCurrent < tFogPrograms->size())
        (*tFogPrograms)[linkedCurrent].particle.note(location, count, value);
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
    }
    return kind == 1;
}

bool drawingToWindow() {
    GLint fbo = -1;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
    return fbo == 0;
}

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
    if (mainTarget && vp[2] > 0 && vp[3] > 0) runEffectBeforeUi(fbo, vp[0], vp[1], vp[2], vp[3]);
}

void my_glUseProgram(GLuint program) {
    if (!tInHook && isUnityThread()) {
        tCurrentProgram = 0;
        if (program && !effectAlreadyProcessed()) {
            tInHook = true;
            if (depthTrackingActive()) trackProgram(program);
            if (config().enabled && config().hudExclude && !tEventLastFrame && isUiProgram(program)) onUiProgram();
            if (effectAlreadyProcessed()) tCurrentProgram = 0;
            tInHook = false;
        }
        trackFogProgram(program);
        orig_glUseProgram(program);
        linkedCurrent=program && (*tFogPrograms)[program].particle.program ? program : 0;
        skippedCurrent=program && (*tFogPrograms)[program].particle.skip ? program : 0;
        tHot.particleBound = tHot.particleOn = false;
        if (program) {
            const GLint loc=(*tFogPrograms)[program].ember;
            if (loc>=0) {
                const Config &cfg=config();
                const float strength=cfg.enabled && cfg.particles && !effectAlreadyProcessed()
                    ? cfg.particleStrength.load() : 0.f;
                tHot.particleBound = true;
                tHot.particleOn = strength > 0.f;
                const bool flow=strength>0 && cfg.particleFlow;
                const bool mark=tHot.particleOn && int64_t(nowSec()*1000)<cfg.particlePreviewUntilMs.load();
                glUniform3f(loc,strength,flow ? float(fmod(nowSec()*1.9,6.28318530718)) : 0.f,mark ? -1.f : (flow ? 1.f : 0.f));
            }
        }
        syncFogPhase();
        return;
    }
    orig_glUseProgram(program);
}

enum DrawKind { kPlain = 0, kBaseVertex, kInstanced, kArrays, kDrawKinds };
thread_local unsigned tParticleChecks = 0;
// The tracked state was wrong: ask the driver at every draw, until tracking was right again for long enough. Each time it
// goes wrong that takes four times longer; the fourth time it stays with asking.
thread_local bool tAskDriver = false;
thread_local unsigned tTrackedRight = 0, tTrackedWrong = 0;

void trackingFailed() {
    tAskDriver = true;
    tTrackedRight = 0;
    ++tTrackedWrong;
}
void trackingChecked(bool right) {  // only while asking
    if (!right) { tTrackedRight = 0; return; }
    if (tTrackedWrong > 3 || ++tTrackedRight < 512u << 2 * (tTrackedWrong - 1)) return;
    tAskDriver = false;
    tParticleChecks = 0;
    tCapsKnown = 0;
    if (tFogPrograms) for (FogProgram &f : *tFogPrograms) f.particle.known = 0;  // may hold what was missed
}
void askState() {
    const DrawState had = tState;
    tState.query();
    if (tAskDriver && had.known == DrawState::kAll) trackingChecked(tState.same(had));
}

template<class Draw> void drawParticle(DrawKind kind, GLenum mode, Draw draw) {
    countDraw(kind == kPlain || kind == kArrays);
    if (!gParticleEffect.load(std::memory_order_relaxed)) return draw();
    if(tInHook || (!linkedCurrent && !skippedCurrent) || !tFogPrograms || mode!=GL_TRIANGLES || effectAlreadyProcessed()) return draw();
    Config &cfg=config();
    if(!cfg.enabled || !cfg.particles) return draw();
    if(!linkedCurrent) return draw();
    if(linkedCurrent>=tFogPrograms->size()) return draw();
    FogProgram &f=(*tFogPrograms)[linkedCurrent];
    LinkedParticle &p=f.particle;
    if(!p.program || p.failed) return draw();
    if(tState.known!=DrawState::kAll || tAskDriver) askState();
    const DrawState was=tState;
    if(!was.blend || !was.depth || was.writes) return draw();
    int look=-1;
    if(was.eq==GL_FUNC_ADD) {
        if(was.src==GL_SRC_ALPHA && (was.dst==GL_ONE || was.dst==GL_ONE_MINUS_SRC_ALPHA))
            look=p.lightning ? LinkedParticle::kLightning : LinkedParticle::kNormal;
        else if(was.src==GL_ONE && !p.lightning) {
            if(was.dst==GL_ONE_MINUS_SRC_COLOR && p.tint<0) look=LinkedParticle::kSoft;
            else if(was.dst==GL_ONE_MINUS_SRC_ALPHA) look=p.tint>=0 ? LinkedParticle::kAddMultiply : LinkedParticle::kPremultiplied;
        }
    }
    if(look<0) return draw();  // darkening and unknown blends stay as the game draws them
    ++tHot.particleDraws;
    const float strength=cfg.particleStrength.load();
    if(strength<=0) return draw();
    const double now=nowSec();
    tInHook=true;
    if(!p.pass && !p.build()) {tInHook=false;return draw();}
    if(p.known!=p.wanted()) p.query();
    else if(tAskDriver) {
        const LinkedParticle had=p;
        p.query();
        if(!had.sameInputs(p)) tTrackedRight=0;
    }
    if(p.sampler<0) glGetUniformiv(p.program,p.tex,&p.sampler);
    if(!tAskDriver && (++tParticleChecks & 511)==0) {  // now and then, compare with the driver
        DrawState real;
        real.query();
        LinkedParticle copy=p;
        copy.query();
        if(!real.same(was) || !copy.sameInputs(p)) {
            trackingFailed();
            p.known=0;
            tState=real;
            tInHook=false;
            return draw();
        }
    }
    const bool mark=int64_t(now*1000)<cfg.particlePreviewUntilMs.load();
    float fog[4]={0,0,0,1};
    if(f.hasParams && f.params>=0) {
        float used[4];
        if(!pushedFog(f,used)) memcpy(used,f.original,sizeof used);
        if(used[2]<0 && std::isfinite(used[2]) && std::isfinite(used[3])) memcpy(fog,used,sizeof fog);
    }
    if(!mark) draw();
    PerfScope perf(kPerfParticles,kPerfDrawing);
    orig_glUseProgram(p.pass);
    glUniformMatrix4fv(p.modelOut,1,GL_FALSE,p.m);glUniformMatrix4fv(p.vpOut,1,GL_FALSE,p.v);
    glUniform4fv(p.stOut,1,p.stIn);
    float tint[4];
    for(int i=0;i<4;++i) tint[i]=p.lightning ? p.boltIn[i]*p.brightIn*p.fadeIn*4.f : p.tintIn[i];
    glUniform4fv(p.tintOut,1,tint);
    glUniform1f(p.lookOut,(float)look);
    glUniform1f(p.rampOut,p.lightning && p.fade>=0 ? 1.f : 0.f);
    glUniform2f(p.fogOut,fog[2],fog[3]);
    glUniform1i(p.texOut,p.sampler);
    glUniform3f(p.fxOut,strength,float(fmod(now*1.9,6.28318530718)),mark?-1.f:(cfg.particleFlow?1.f:0.f));
    const GLenum from=mark || look==LinkedParticle::kNormal || look==LinkedParticle::kLightning ? GL_SRC_ALPHA :
                      look==LinkedParticle::kSoft ? GL_ONE_MINUS_DST_COLOR : GL_ONE;
    glBlendFuncSeparate(from,mark?GL_ONE_MINUS_SRC_ALPHA:GL_ONE,GL_ZERO,GL_ONE);
    draw();
    if(perfTimesThisParticle()) {  // the Performance page: the same work again, adding nothing to the picture
        GLfloat keep[4];
        glGetFloatv(GL_BLEND_COLOR,keep);
        glBlendColor(0,0,0,0);
        glBlendFuncSeparate(GL_CONSTANT_COLOR,GL_ONE,GL_ZERO,GL_ONE);
        {
            PerfScope timed(kPerfParticles,kPerfGpu);
            for(int i=0;i<kPerfRepeats;++i) draw();
        }
        glBlendColor(keep[0],keep[1],keep[2],keep[3]);
    }
    glBlendFuncSeparate(was.src,was.dst,was.sa,was.da);
    orig_glUseProgram(p.program);
    ++tHot.particleApplied;
    tInHook=false;
}

void (*orig_glBindBuffer)(GLenum, GLuint) = nullptr;
thread_local int64_t tBoundBuffers[2] = {-1, -1};  // corners, copy target; -1: not known
}
#include <zlib.h>
namespace {
#include "JoinFx.h"

void my_glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices) {
#if defined(__arm__) || defined(__aarch64__)
    if (gJoin.pieces && !gJoin.done && mode == GL_TRIANGLES && indices == (const void *) (uintptr_t) gJoin.pieces[0].first && drawJoined(type)) {
        gJoin.done = true;
        countDraw();
        return;
    }
#endif
    drawParticle(kPlain, mode, [&]{ orig_glDrawElements(mode, count, type, indices); });
}

void my_glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    drawParticle(kArrays, mode, [&]{ orig_glDrawArrays(mode, first, count); });
}

void my_glDrawElementsInstanced(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei n) {
    drawParticle(kPlain, mode, [&]{ orig_glDrawElementsInstanced(mode, count, type, indices, n); });
}

void my_glDrawRangeElements(GLenum mode, GLuint start, GLuint end, GLsizei count, GLenum type, const void *indices) {
    drawParticle(kPlain, mode, [&]{ orig_glDrawRangeElements(mode, start, end, count, type, indices); });
}

// Unity draws everything that sits further along in a shared buffer with these: most particles.
// The core, OES and EXT names are kept apart, since a device may implement only one of them.
template<int N> void my_glDrawElementsBaseVertex(GLenum mode, GLsizei count, GLenum type, const void *indices, GLint base) {
#if defined(__arm__) || defined(__aarch64__)
    if (gJoin.pieces && !gJoin.done && mode == GL_TRIANGLES && indices == (const void *) (uintptr_t) gJoin.pieces[0].first && base == gJoin.pieces[0].base &&
        drawJoined(type, orig_glDrawElementsBaseVertex[N], base)) {
        gJoin.done = true;
        countDraw();
        return;
    }
#endif
    drawParticle(kBaseVertex, mode, [&]{ orig_glDrawElementsBaseVertex[N](mode, count, type, indices, base); });
}

template<int N> void my_glDrawElementsInstancedBaseVertex(GLenum mode, GLsizei count, GLenum type, const void *indices,
                                                          GLsizei n, GLint base) {
    drawParticle(kInstanced, mode, [&]{ orig_glDrawElementsInstancedBaseVertex[N](mode, count, type, indices, n, base); });
}

void my_glDrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei n) {
    drawParticle(kInstanced, mode, [&]{ orig_glDrawArraysInstanced(mode, first, count, n); });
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

void (*orig_glDeleteBuffers)(GLsizei, const GLuint *) = nullptr;
thread_local EGLContext tUnpackContext = EGL_NO_CONTEXT;
thread_local GLint tUnpackBuffer = -1;  // -1: not known yet

void my_glBindBuffer(GLenum target, GLuint buffer) {
    if (target == GL_PIXEL_UNPACK_BUFFER) {
        tUnpackContext = eglGetCurrentContext();
        tUnpackBuffer = (GLint) buffer;
    }
    if (target == GL_ARRAY_BUFFER) tBoundBuffers[0] = buffer;  // for JoinFx.h, which would have to ask the driver
    else if (target == GL_COPY_WRITE_BUFFER) tBoundBuffers[1] = buffer;
    orig_glBindBuffer(target, buffer);
}

void my_glDeleteBuffers(GLsizei n, const GLuint *buffers) {
    noteBuffersDeleted(n, buffers);
    if (tUnpackBuffer > 0 && buffers && tUnpackContext == eglGetCurrentContext())
        for (GLsizei i = 0; i < n; i++)
            if ((GLint) buffers[i] == tUnpackBuffer) tUnpackBuffer = 0;  // deleting a bound buffer unbinds it
    orig_glDeleteBuffers(n, buffers);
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

int unpackBufferBinding() {
    EGLContext context = eglGetCurrentContext();
    if (orig_glBindBuffer && orig_glDeleteBuffers && tUnpackBuffer >= 0 && tUnpackContext == context) return tUnpackBuffer;
    GLint buffer = 0;
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &buffer);
    tUnpackContext = context;
    tUnpackBuffer = buffer;
    return buffer;
}

GameState gameState() {
    static thread_local EGLContext context = EGL_NO_CONTEXT;
    static thread_local unsigned uses = 0;
    const EGLContext now = eglGetCurrentContext();
    if (now != context) {
        context = now;
        tState.known = 0;
        tCapsKnown = 0;
    }
    constexpr unsigned kBlending = DrawState::kFunc | DrawState::kEquation;
    const bool hooked = orig_glEnable && orig_glDisable && orig_glBlendFuncSeparate && orig_glBlendEquationSeparate;
    const bool known = hooked && gFollowState.load(std::memory_order_relaxed) && !tAskDriver && tCapsKnown == kAllCaps && (tState.known & kBlending) == kBlending;
    const bool check = known && (++uses & 511) == 0;  // now and then, compare with the driver
    if (!known || check) {
        const DrawState had = tState;
        const unsigned hadCaps = tCaps;
        askState();
        tCaps = 0;
        for (int i = 0; i < GameState::kCaps; i++)
            if (glIsEnabled(kCapNames[i])) tCaps |= 1u << i;
        tCapsKnown = kAllCaps;
        if (check && (hadCaps != tCaps || had.src != tState.src || had.dst != tState.dst || had.sa != tState.sa ||
                      had.da != tState.da || had.eq != tState.eq || had.eqA != tState.eqA)) {
            trackingFailed();
        }
    }
    GameState s{};
    for (int i = 0; i < GameState::kCaps; i++) s.on[i] = tCaps >> i & 1;
    s.blendSrcRgb = tState.src;
    s.blendDstRgb = tState.dst;
    s.blendSrcA = tState.sa;
    s.blendDstA = tState.da;
    s.blendEqRgb = tState.eq;
    s.blendEqA = tState.eqA;
    return s;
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
        if (tInHook || !isUnityThread() || !config().zoneFogFix || !config().renderEvent || effectAlreadyProcessed())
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
    joinEndFrame();
    config().particleDraws = tHot.particleDraws;
    config().particleApplied = tHot.particleApplied;
    tHot.particleDraws = tHot.particleApplied = 0;
    tEventLastFrame = tEventThisFrame;
    tEventThisFrame = false;
    tAlphaPhase = false;
    decideFog();
    for (auto &p:tClips) p={};
    memset(tDrawsSinceClear, 0, sizeof(tDrawsSinceClear));
    if (tExtraDraws) tExtraDraws->clear();
}

bool renderHooksBusy() { return tInHook; }
void setRenderHooksBusy(bool busy) { tInHook = busy; }

void noteBuffersDeleted(int count, const unsigned *buffers) {
#if defined(__arm__) || defined(__aarch64__)
    if (!buffers || gJoin.lists.empty() || !isUnityThread()) return;
    for (int i = 0; i < count; i++) { forgetList(buffers[i]); gJoin.lists.erase(buffers[i]); }
#endif
}
void noteBufferWritten(unsigned target) {
#if defined(__arm__) || defined(__aarch64__)
    noteWrite(target);
#endif
}

// From the game thread, once libunity.so is there (WorldFx.cpp).
void installJoined(uintptr_t unity) {
#if defined(__arm__) || defined(__aarch64__)
    const int off = config().rewritesOff.load();
    if (off == -1 || (off & kJoined)) return;
    constexpr bool k64 = sizeof(void *) == 8;
    void *draw = (void *) (unity + (k64 ? 0xdc5e30 : 0x91bc38));  // 32-bit: ARM code
    if ((uint32_t) crc32(0, (const Bytef *) draw, k64 ? 0x508 : 0x520) != (k64 ? 0xc3f0d023 : 0xef1eaa2c)) { return; }
    const bool ok = (dietSeesBuffers() || (orig_glBufferData && orig_glDeleteBuffers)) && orig_glBufferSubData && orig_glMapBufferRange && orig_glCopyBufferSubData && orig_glBindBuffer &&
                    orig_glDrawElements && hookFunction(draw, (void *) my_DrawPieces, (void **) &orig_DrawPieces, "drawing of groups");
    gJoin.ready = ok;
#endif
}

void installRenderHooks() {
    int spare = 0;
#if defined(__arm__) || defined(__aarch64__)
    // before the drawing thread runs; they only pass the call on until JoinFx.h keeps copies
    hookAll("glBufferData", (void *) my_glBufferData, (void **) &orig_glBufferData, spare);
    hookAll("glBufferSubData", (void *) my_glBufferSubData, (void **) &orig_glBufferSubData, spare);
    hookAll("glMapBufferRange", (void *) my_glMapBufferRange, (void **) &orig_glMapBufferRange, spare);
    hookAll("glCopyBufferSubData", (void *) my_glCopyBufferSubData, (void **) &orig_glCopyBufferSubData, spare);
#endif
    hookAll("glShaderSource", (void *) my_glShaderSource, (void **) &orig_glShaderSource, spare);
    hookAll("glUseProgram", (void *) my_glUseProgram, (void **) &orig_glUseProgram, spare);
    hookAll("glInvalidateFramebuffer", (void *) my_glInvalidateFramebuffer,
            (void **) &orig_glInvalidateFramebuffer, spare);
    hookAll("glDiscardFramebufferEXT", (void *) my_glDiscardFramebufferEXT,
            (void **) &orig_glDiscardFramebufferEXT, spare);
    hookAll("glDeleteProgram", (void *) my_glDeleteProgram, (void **) &orig_glDeleteProgram, spare);
    hookAll("glUniformMatrix4fv", (void *) my_glUniformMatrix4fv, (void **) &orig_glUniformMatrix4fv, spare);
    hookAll("glUniform4fv", (void *) my_glUniform4fv, (void **) &orig_glUniform4fv, spare);
    hookAll("glUniform1fv", (void *) my_glUniform1fv, (void **) &orig_glUniform1fv, spare);
    hookAll("glBindFramebuffer", (void *) my_glBindFramebuffer, (void **) &orig_glBindFramebuffer, spare);
    hookAll("glBindBuffer", (void *) my_glBindBuffer, (void **) &orig_glBindBuffer, spare);
    hookAll("glDeleteBuffers", (void *) my_glDeleteBuffers, (void **) &orig_glDeleteBuffers, spare);
    hookAll("glClear", (void *) my_glClear, (void **) &orig_glClear, spare);
    hookAll("glDrawElements", (void *) my_glDrawElements, (void **) &orig_glDrawElements, spare);
    hookAll("glDrawArrays", (void *) my_glDrawArrays, (void **) &orig_glDrawArrays, spare);
    hookAll("glDrawElementsInstanced", (void *) my_glDrawElementsInstanced,
            (void **) &orig_glDrawElementsInstanced, spare);
    hookAll("glDrawRangeElements", (void *) my_glDrawRangeElements, (void **) &orig_glDrawRangeElements, spare);
    hookAll("glDrawElementsBaseVertex", (void *) my_glDrawElementsBaseVertex<0>, (void **) &orig_glDrawElementsBaseVertex[0], spare);
    hookAll("glDrawElementsInstancedBaseVertex", (void *) my_glDrawElementsInstancedBaseVertex<0>, (void **) &orig_glDrawElementsInstancedBaseVertex[0], spare);
    hookAll("glDrawElementsBaseVertexOES", (void *) my_glDrawElementsBaseVertex<1>, (void **) &orig_glDrawElementsBaseVertex[1], spare);
    hookAll("glDrawElementsInstancedBaseVertexOES", (void *) my_glDrawElementsInstancedBaseVertex<1>, (void **) &orig_glDrawElementsInstancedBaseVertex[1], spare);
    hookAll("glDrawElementsBaseVertexEXT", (void *) my_glDrawElementsBaseVertex<2>, (void **) &orig_glDrawElementsBaseVertex[2], spare);
    hookAll("glDrawElementsInstancedBaseVertexEXT", (void *) my_glDrawElementsInstancedBaseVertex<2>, (void **) &orig_glDrawElementsInstancedBaseVertex[2], spare);
    hookAll("glDrawArraysInstanced", (void *) my_glDrawArraysInstanced, (void **) &orig_glDrawArraysInstanced, spare);
    hookAll("glEnable", (void *) my_glEnable, (void **) &orig_glEnable, spare);
    hookAll("glDisable", (void *) my_glDisable, (void **) &orig_glDisable, spare);
    hookAll("glDepthMask", (void *) my_glDepthMask, (void **) &orig_glDepthMask, spare);
    hookAll("glBlendFunc", (void *) my_glBlendFunc, (void **) &orig_glBlendFunc, spare);
    hookAll("glBlendFuncSeparate", (void *) my_glBlendFuncSeparate, (void **) &orig_glBlendFuncSeparate, spare);
    hookAll("glBlendFuncSeparatei", (void *) my_glBlendFuncSeparatei, (void **) &orig_glBlendFuncSeparatei, spare);
    hookAll("glBlendEquation", (void *) my_glBlendEquation, (void **) &orig_glBlendEquation, spare);
    hookAll("glBlendEquationSeparate", (void *) my_glBlendEquationSeparate, (void **) &orig_glBlendEquationSeparate, spare);
    hookAll("glBlendEquationi", (void *) my_glBlendEquationi, (void **) &orig_glBlendEquationi, spare);
    hookAll("glBlendEquationSeparatei", (void *) my_glBlendEquationSeparatei, (void **) &orig_glBlendEquationSeparatei, spare);
}

}
