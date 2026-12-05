#include "Common.h"
#include "DefaultShaders.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>
#include <dirent.h>
#include <jni.h>
#include <sys/prctl.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace fx {
namespace {

constexpr int kReloadCheckInterval = 30;
constexpr int kMaxConsecutiveFailures = 30;
constexpr double kStatsIntervalSec = 5.0;
constexpr int kBloomLevels = 6;
constexpr int kTimerQueries = 4;

enum TextureUnit { kUnitScene = 0, kUnitBloom = 1, kUnitDepth = 2, kUnitLut = 3, kUnitAo = 4, kUnitSky = 5, kUnitCount = 6 };
enum Stage { kStageCapture = 0, kStageBloom, kStageAo, kStageFinal, kStageCount };
const char *kStageNames[kStageCount] = {"capture", "bloom", "ao", "final"};

const char *kVertexShader = R"(#version 300 es
layout(location = 0) in vec2 aPos;
out vec2 vUv;
void main() {
    vUv = aPos * 0.5 + 0.5;
    gl_Position = vec4(aPos, 0.0, 1.0);
}
)";

const char *kFragmentHeader = R"(#version 300 es
precision mediump float;
in highp vec2 vUv;
out vec4 fragColor;
uniform sampler2D uTex;          // the game's 3D scene (mipmapped when mipmaps=1)
uniform highp vec2 uTexel;       // 1.0 / resolution
uniform highp vec2 uResolution;  // frame size in pixels
uniform highp float uTime;       // seconds since the effect started
uniform sampler2D uBloom;        // bloom (black when bloom=0)
uniform sampler2D uAO;           // ambient occlusion visibility, half resolution (1 = none)
uniform sampler2D uSky;          // remembered sky colour (1x1; alpha 0 until sky has been seen)
uniform highp sampler2D uDepth;  // scene depth buffer, raw 0..1
uniform float uDepthValid;       // 1.0 when uDepth holds this frame's scene depth
uniform highp float uNear;       // camera clip planes (config: camera_near / camera_far)
uniform highp float uFar;
uniform mediump sampler3D uLut;  // colour LUT (config: lut=<file>.cube)
uniform float uLutSize;
uniform float uLutStrength;      // 0 when no LUT is loaded

highp float rawDepth(highp vec2 uv) { return texture(uDepth, uv).r; }
highp float linearDepth(highp vec2 uv) {
    highp float z = rawDepth(uv) * 2.0 - 1.0;
    return 2.0 * uNear * uFar / (uFar + uNear - z * (uFar - uNear));
}
vec3 applyLut(vec3 c) {
    if (uLutStrength <= 0.0) return c;
    vec3 coord = clamp(c, 0.0, 1.0) * ((uLutSize - 1.0) / uLutSize) + 0.5 / uLutSize;
    return mix(c, texture(uLut, coord).rgb, uLutStrength);
}
#line 1
)";

// FXAA (after Timothy Lottes' FXAA 3.11 "quality" variant): finds high-contrast edges by luma,
// walks along them to estimate where the stair-step ends, and blends across the edge.
// Always samples mip level 0, since the scene texture may carry mipmaps.
const char *kFxaaShader = R"(#version 300 es
precision highp float;
in vec2 vUv;
out vec4 fragColor;
uniform sampler2D uSrc;
uniform vec2 uSrcTexel;

const float EDGE_THRESHOLD     = 0.125;   // minimum local contrast to count as an edge
const float EDGE_THRESHOLD_MIN = 0.0312;  // ignore dark areas below this contrast
const float SUBPIX             = 0.75;    // sub-pixel aliasing removal (0 = off, 1 = softest)
const int   SEARCH_STEPS       = 10;
const float STEP_SIZES[10] = float[10](1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 4.0, 8.0);

float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
vec3 tap(vec2 uv) { return textureLod(uSrc, uv, 0.0).rgb; }
float lumaAt(vec2 uv) { return luma(tap(uv)); }

void main() {
    vec2 px = uSrcTexel;
    vec3 rgbM = tap(vUv);
    float lM = luma(rgbM);
    float lN = lumaAt(vUv + vec2(0.0,  px.y));
    float lS = lumaAt(vUv + vec2(0.0, -px.y));
    float lE = lumaAt(vUv + vec2( px.x, 0.0));
    float lW = lumaAt(vUv + vec2(-px.x, 0.0));
    float lMin = min(lM, min(min(lN, lS), min(lE, lW)));
    float lMax = max(lM, max(max(lN, lS), max(lE, lW)));
    float range = lMax - lMin;
    if (range < max(EDGE_THRESHOLD_MIN, lMax * EDGE_THRESHOLD)) {
        fragColor = vec4(rgbM, 1.0);
        return;
    }

    float lNE = lumaAt(vUv + vec2( px.x,  px.y));
    float lNW = lumaAt(vUv + vec2(-px.x,  px.y));
    float lSE = lumaAt(vUv + vec2( px.x, -px.y));
    float lSW = lumaAt(vUv + vec2(-px.x, -px.y));

    // Sub-pixel blend amount from the 3x3 neighbourhood.
    float avg = (2.0 * (lN + lS + lE + lW) + lNE + lNW + lSE + lSW) / 12.0;
    float subpix = clamp(abs(avg - lM) / range, 0.0, 1.0);
    subpix = smoothstep(0.0, 1.0, subpix);
    subpix = subpix * subpix * SUBPIX;

    // Is the edge horizontal or vertical?
    float edgeH = abs(lNW + lNE - 2.0 * lN) + 2.0 * abs(lW + lE - 2.0 * lM) + abs(lSW + lSE - 2.0 * lS);
    float edgeV = abs(lNW + lSW - 2.0 * lW) + 2.0 * abs(lN + lS - 2.0 * lM) + abs(lNE + lSE - 2.0 * lE);
    bool horizontal = edgeH >= edgeV;

    float l1 = horizontal ? lS : lW;
    float l2 = horizontal ? lN : lE;
    float g1 = abs(l1 - lM);
    float g2 = abs(l2 - lM);
    bool side1 = g1 >= g2;
    float gradScaled = 0.25 * max(g1, g2);
    float stepLen = horizontal ? px.y : px.x;
    float lLocalAvg;
    if (side1) {
        stepLen = -stepLen;
        lLocalAvg = 0.5 * (l1 + lM);
    } else {
        lLocalAvg = 0.5 * (l2 + lM);
    }

    vec2 uv = vUv;
    if (horizontal) uv.y += stepLen * 0.5; else uv.x += stepLen * 0.5;
    vec2 off = horizontal ? vec2(px.x, 0.0) : vec2(0.0, px.y);

    // Walk both directions along the edge until the luma changes.
    vec2 uv1 = uv - off, uv2 = uv + off;
    float e1 = lumaAt(uv1) - lLocalAvg;
    float e2 = lumaAt(uv2) - lLocalAvg;
    bool done1 = abs(e1) >= gradScaled, done2 = abs(e2) >= gradScaled;
    for (int i = 1; i < SEARCH_STEPS && !(done1 && done2); i++) {
        if (!done1) {
            uv1 -= off * STEP_SIZES[i];
            e1 = lumaAt(uv1) - lLocalAvg;
            done1 = abs(e1) >= gradScaled;
        }
        if (!done2) {
            uv2 += off * STEP_SIZES[i];
            e2 = lumaAt(uv2) - lLocalAvg;
            done2 = abs(e2) >= gradScaled;
        }
    }

    float d1 = horizontal ? (vUv.x - uv1.x) : (vUv.y - uv1.y);
    float d2 = horizontal ? (uv2.x - vUv.x) : (uv2.y - vUv.y);
    bool closer1 = d1 < d2;
    float dMin = min(d1, d2);
    float edgeLen = d1 + d2;
    float pixelOffset = -dMin / edgeLen + 0.5;

    // Only blend if the end we stopped at is on the correct side of the edge.
    bool mLess = lM - lLocalAvg < 0.0;
    bool correct = ((closer1 ? e1 : e2) < 0.0) != mLess;
    float finalOffset = max(correct ? pixelOffset : 0.0, subpix);

    vec2 fuv = vUv;
    if (horizontal) fuv.y += finalOffset * stepLen; else fuv.x += finalOffset * stepLen;
    fragColor = vec4(tap(fuv), 1.0);
}
)";

// Temporal anti-aliasing without motion vectors: blend the current frame with the accumulated
// history, but first clip the history into the colour range of the current pixel's 3x3
// neighbourhood (mean +/- deviation, inside min/max, in YCoCg). Flicker that stays within the
// neighbourhood's range (shimmering texels, crawling thin edges) is averaged out; anything that
// really changed (movement) falls outside the range and is taken from the current frame, so
// there is no ghosting.
const char *kTaaShader = R"(#version 300 es
precision highp float;
in vec2 vUv;
out vec4 fragColor;
uniform sampler2D uCur;
uniform sampler2D uHist;
uniform vec2 uTexel;
uniform float uWeight;   // weight of the current frame (1 = history ignored)

vec3 toYCoCg(vec3 c) {
    return vec3(dot(c, vec3(0.25, 0.5, 0.25)), dot(c, vec3(0.5, 0.0, -0.5)), dot(c, vec3(-0.25, 0.5, -0.25)));
}
vec3 fromYCoCg(vec3 c) {
    return vec3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

void main() {
    vec3 cur = toYCoCg(textureLod(uCur, vUv, 0.0).rgb);
    vec3 lo = cur, hi = cur, m1 = cur, m2 = cur * cur;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            if (x == 0 && y == 0) continue;
            vec3 s = toYCoCg(textureLod(uCur, vUv + vec2(float(x), float(y)) * uTexel, 0.0).rgb);
            lo = min(lo, s);
            hi = max(hi, s);
            m1 += s;
            m2 += s * s;
        }
    }
    vec3 mean = m1 / 9.0;
    vec3 sigma = sqrt(max(m2 / 9.0 - mean * mean, 0.0));
    vec3 boxLo = max(lo, mean - 1.25 * sigma);
    vec3 boxHi = min(hi, mean + 1.25 * sigma);

    vec3 hist = toYCoCg(textureLod(uHist, vUv, 0.0).rgb);
    // Clip towards the box centre (keeps hue better than a per-channel clamp).
    vec3 centre = 0.5 * (boxHi + boxLo);
    vec3 extent = max(0.5 * (boxHi - boxLo), vec3(1e-4));
    vec3 d = hist - centre;
    vec3 unit = abs(d / extent);
    float m = max(unit.x, max(unit.y, unit.z));
    if (m > 1.0) hist = centre + d / m;

    fragColor = vec4(fromYCoCg(mix(hist, cur, uWeight)), 1.0);
}
)";

const char *kBloomPrefilter = R"(#version 300 es
precision mediump float;
in vec2 vUv;
out vec4 fragColor;
uniform sampler2D uSrc;
uniform vec2 uSrcTexel;
uniform float uThreshold;
void main() {
    vec3 c = texture(uSrc, vUv + vec2(-1.0, -1.0) * uSrcTexel).rgb
           + texture(uSrc, vUv + vec2( 1.0, -1.0) * uSrcTexel).rgb
           + texture(uSrc, vUv + vec2(-1.0,  1.0) * uSrcTexel).rgb
           + texture(uSrc, vUv + vec2( 1.0,  1.0) * uSrcTexel).rgb;
    c *= 0.25;
    float br = max(c.r, max(c.g, c.b));
    float knee = 0.5 * uThreshold + 1e-4;
    float soft = clamp(br - uThreshold + knee, 0.0, 2.0 * knee);
    soft = soft * soft / (4.0 * knee);
    c *= max(soft, br - uThreshold) / max(br, 1e-4);
    fragColor = vec4(c, 1.0);
}
)";

const char *kBloomDown = R"(#version 300 es
precision mediump float;
in vec2 vUv;
out vec4 fragColor;
uniform sampler2D uSrc;
uniform vec2 uSrcTexel;
void main() {
    vec3 c = texture(uSrc, vUv + vec2(-1.0, -1.0) * uSrcTexel).rgb
           + texture(uSrc, vUv + vec2( 1.0, -1.0) * uSrcTexel).rgb
           + texture(uSrc, vUv + vec2(-1.0,  1.0) * uSrcTexel).rgb
           + texture(uSrc, vUv + vec2( 1.0,  1.0) * uSrcTexel).rgb;
    fragColor = vec4(c * 0.25, 1.0);
}
)";

const char *kBloomUp = R"(#version 300 es
precision mediump float;
in vec2 vUv;
out vec4 fragColor;
uniform sampler2D uSrc;
uniform vec2 uSrcTexel;
uniform float uRadius;
void main() {
    vec2 o = uSrcTexel * uRadius;
    vec3 c = texture(uSrc, vUv).rgb * 4.0;
    c += (texture(uSrc, vUv + vec2(-o.x, 0.0)).rgb + texture(uSrc, vUv + vec2(o.x, 0.0)).rgb
        + texture(uSrc, vUv + vec2(0.0, -o.y)).rgb + texture(uSrc, vUv + vec2(0.0, o.y)).rgb) * 2.0;
    c += texture(uSrc, vUv - o).rgb + texture(uSrc, vUv + o).rgb
       + texture(uSrc, vUv + vec2(-o.x, o.y)).rgb + texture(uSrc, vUv + vec2(o.x, -o.y)).rgb;
    fragColor = vec4(c / 16.0, 1.0);
}
)";


const char *kAoShader = R"(#version 300 es
precision highp float;
in vec2 vUv;
out vec4 fragColor;
uniform highp sampler2D uDepth;
uniform vec2 uResolution;
uniform float uNear;
uniform float uFar;
uniform float uRadius;
uniform float uThickness;
float lin(vec2 uv) {
    float z = texture(uDepth, uv).r * 2.0 - 1.0;
    return 2.0 * uNear * uFar / (uFar + uNear - z * (uFar - uNear));
}
void main() {
    if (texture(uDepth, vUv).r >= 0.99999) { fragColor = vec4(1.0); return; }  // sky
    float dist = lin(vUv);
    float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    // Screen-space radius, capped: close to the camera (tight caves, zoomed in) the uncapped
    // radius spanned the whole screen, so the shading flipped as the camera moved.
    float radius = min(uRadius / max(dist, 0.5), 0.05);
    vec2 aspect = vec2(uResolution.y / uResolution.x, 1.0);
    float occlusion = 0.0, samples = 0.0;
    for (int i = 0; i < 8; i++) {
        float a = (float(i) + noise) * 0.7853982;
        float r = radius * (0.35 + 0.65 * fract(float(i) * 0.618 + noise));
        vec2 uv = vUv + vec2(cos(a), sin(a)) * r * aspect;
        // Off-screen samples would read the clamped edge pixels: skip them.
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) continue;
        float diff = dist - lin(uv);
        occlusion += clamp(diff / uThickness, 0.0, 1.0) * (1.0 - smoothstep(uThickness, uThickness * 6.0, diff));
        samples += 1.0;
    }
    fragColor = vec4(vec3(1.0 - occlusion / max(samples, 1.0)), 1.0);
}
)";
const char *kSkyShader = R"(#version 300 es
precision highp float;
out vec4 fragColor;
uniform sampler2D uScene;
uniform highp sampler2D uDepth;
uniform sampler2D uPrevious;
uniform float uRate;
void main() {
    vec3 sum = vec3(0.0);
    float count = 0.0;
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 4; x++) {
            vec2 uv = vec2((float(x) + 0.5) / 4.0, 0.45 + float(y) * 0.17);
            float sky = step(0.99999, texture(uDepth, uv).r);
            sum += textureLod(uScene, uv, 4.0).rgb * sky;
            count += sky;
        }
    }
    vec4 previous = texture(uPrevious, vec2(0.5));
    // Too little sky to trust: keep the memory. In caves a few "empty" pixels are just the void
    // past the draw distance or a bright exit, and following them made the haze colour snap.
    if (count < 3.5) { fragColor = previous; return; }
    vec3 current = sum / count;
    // First sighting: take it directly; afterwards ease towards it (uRate is time-based).
    float rate = previous.a > 0.5 ? uRate : 1.0;
    fragColor = vec4(mix(previous.rgb, current, rate), 1.0);
}
)";

struct Target {
    GLuint texture = 0;
    GLuint fbo = 0;
    GLint width = 0, height = 0;
};

struct FxState {
    EGLContext context = EGL_NO_CONTEXT;
    bool failed = false;

    bool surfaceKnown = false;
    EGLint surfRed = 0, surfAlpha = 0, surfDepth = 0, surfStencil = 0, surfSamples = 0;

    GLuint vao = 0, vbo = 0;
    GLuint program = 0;
    GLint uTex = -1, uTexel = -1, uResolution = -1, uTime = -1, uBloom = -1, uDepth = -1,
          uDepthValid = -1, uNear = -1, uFar = -1, uLut = -1, uLutSize = -1, uLutStrength = -1, uAO = -1;
    GLuint bloomPrefilter = 0, bloomDown = 0, bloomUp = 0;
    GLint preSrc = -1, preTexel = -1, preThreshold = -1, downSrc = -1, downTexel = -1,
          upSrc = -1, upTexel = -1, upRadius = -1;
    GLuint fxaaProgram = 0;
    GLint fxaaSrc = -1, fxaaTexel = -1;
    Target fxaa;
    GLenum fxaaFormat = 0;
    bool fxaaBroken = false;
    GLuint taaProgram = 0;
    GLint taaCur = -1, taaHist = -1, taaTexel = -1, taaWeight = -1;
    Target taa[2];
    GLenum taaFormat = 0;
    int taaIndex = 0;
    bool taaValid = false, taaBroken = false;
    GLuint aoProgram = 0;
    GLint aoDepth = -1, aoResolution = -1, aoNear = -1, aoFar = -1, aoRadius = -1, aoThickness = -1;
    Target ao;
    Target sky[2];
    int skyIndex = 0;
    GLuint skyProgram = 0;
    GLint skyScene = -1, skyDepth = -1, skyPrevious = -1, skyRate = -1, uSky = -1;
    float presetAo = 0, presetAoRadius = 0.6f, presetAoThickness = 0.35f;

    Target scene;
    bool sceneHasMips = false;
    GLenum sceneFormat = 0;
    GLuint depthTexture = 0, depthFbo = 0;
    GLenum depthFormat = 0;
    GLint depthWidth = 0, depthHeight = 0;
    GLint lastTargetFbo = -1, lastTargetWidth = -1;
    bool depthBroken = false;
    Target bloom[kBloomLevels];
    GLuint black2d = 0, white2d = 0, dummy3d = 0;

    GLuint lut = 0;
    float lutSize = 0;
    std::string loadedLut;
    long loadedLutMtime = -2;

    bool processedThisFrame = false;
    bool depthCapturedThisFrame = false;
    bool depthFromInvalidate = false;
    int depthSnapshotFbo = -1, depthSnapshotDraws = 0;
    int statsSnapshotFrames = 0;
    int consecutiveFailures = 0;

    int loadedGeneration = -1;
    std::string loadedPreset;
    long loadedPresetMtime = -2;
    long configMtime = -2;
    int framesSinceCheck = 0;

    double startTime = 0, statsStart = 0, statsFxTime = 0;
    double lastSkyTime = 0;
    float frameNear = 0.3f, frameFar = 500.0f;
    bool loggedClipSource = false;
    int statsFrames = 0, statsUiSplits = 0, statsDepthFrames = 0;
    bool timerSupported = false;
    GLuint timers[kTimerQueries][kStageCount] = {};
    bool timerPending[kTimerQueries][kStageCount] = {};
    bool slotBusy[kTimerQueries] = {};
    bool timingThisFrame = false;
    int timerIndex = 0;
    double gpuTimeSum = 0;
    int gpuTimeSamples = 0;
    double stageSum[kStageCount] = {};
    int stageSamples[kStageCount] = {};
    bool loggedActive = false;
};

// Per-thread state behind a plain pointer: a thread_local object with a constructor needs a
// dynamic TLS initialiser (__tls_init, emulated TLS on Android), and running that through
// BlueStacks' ARM translator on Unity's main thread at start-up crashed intermittently.
// A zero-initialised pointer needs no initialiser at all.
thread_local FxState *tFxState = nullptr;
inline FxState &fxState() {
    if (!tFxState) tFxState = new FxState();
    return *tFxState;
}
#define gFx (fxState())
thread_local bool gInSwap = false;

EGLBoolean (*orig_eglSwapBuffers)(EGLDisplay, EGLSurface) = nullptr;
EGLBoolean (*orig_eglSwapBuffersWithDamageKHR)(EGLDisplay, EGLSurface, EGLint *, EGLint) = nullptr;

PFNGLGENQUERIESEXTPROC pGenQueries = nullptr;
PFNGLBEGINQUERYEXTPROC pBeginQuery = nullptr;
PFNGLENDQUERYEXTPROC pEndQuery = nullptr;
PFNGLGETQUERYOBJECTUIVEXTPROC pGetQueryUiv = nullptr;
PFNGLGETQUERYOBJECTUI64VEXTPROC pGetQueryUi64v = nullptr;


GLuint compile(GLenum type, const std::string &src, std::string &error) {
    GLuint shader = glCreateShader(type);
    const char *s = src.c_str();
    glShaderSource(shader, 1, &s, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048] = {0};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        error = log;
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint link(const std::string &fragSource, std::string &error) {
    GLuint vs = compile(GL_VERTEX_SHADER, kVertexShader, error);
    if (!vs) return 0;
    GLuint fs = compile(GL_FRAGMENT_SHADER, fragSource, error);
    if (!fs) {
        glDeleteShader(vs);
        return 0;
    }
    GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint linked = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[2048] = {0};
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        error = log;
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

GLuint linkInternal(const char *source, const char *what) {
    std::string error;
    GLuint program = link(source, error);
    if (!program) LOGE("internal %s shader failed: %s", what, error.c_str());
    return program;
}

GLuint makeTexture2D(GLint internalFormat, GLsizei w, GLsizei h, GLenum format, GLenum type,
                     const void *data, GLint filter) {
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, w, h, 0, format, type, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return tex;
}


struct SavedState {
    GLint program, activeTexture, arrayBuffer, vao, unpackBuffer;
    GLint tex2d[kUnitCount], tex3d[kUnitCount], sampler[kUnitCount];
    GLint drawFbo, readFbo, viewport[4];
    GLint blendSrcRgb, blendDstRgb, blendSrcA, blendDstA, blendEqRgb, blendEqA;
    GLint unpackAlignment, unpackRowLength, unpackImageHeight, unpackSkipPixels, unpackSkipRows, unpackSkipImages;
    GLboolean blend, depth, scissor, stencil, cull, alphaToCoverage, sampleCoverage, rasterDiscard;
    GLboolean colorMask[4];

    void save() {
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
        for (int i = 0; i < kUnitCount; i++) {
            glActiveTexture(GL_TEXTURE0 + i);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex2d[i]);
            glGetIntegerv(GL_TEXTURE_BINDING_3D, &tex3d[i]);
            glGetIntegerv(GL_SAMPLER_BINDING, &sampler[i]);
        }
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &arrayBuffer);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuffer);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFbo);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_BLEND_SRC_RGB, &blendSrcRgb);
        glGetIntegerv(GL_BLEND_DST_RGB, &blendDstRgb);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &blendSrcA);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &blendDstA);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &blendEqRgb);
        glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &blendEqA);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpackAlignment);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &unpackRowLength);
        glGetIntegerv(GL_UNPACK_IMAGE_HEIGHT, &unpackImageHeight);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &unpackSkipPixels);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS, &unpackSkipRows);
        glGetIntegerv(GL_UNPACK_SKIP_IMAGES, &unpackSkipImages);
        blend = glIsEnabled(GL_BLEND);
        depth = glIsEnabled(GL_DEPTH_TEST);
        scissor = glIsEnabled(GL_SCISSOR_TEST);
        stencil = glIsEnabled(GL_STENCIL_TEST);
        cull = glIsEnabled(GL_CULL_FACE);
        alphaToCoverage = glIsEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE);
        sampleCoverage = glIsEnabled(GL_SAMPLE_COVERAGE);
        rasterDiscard = glIsEnabled(GL_RASTERIZER_DISCARD);
        glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);

        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, 0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        glPixelStorei(GL_UNPACK_SKIP_IMAGES, 0);
        glDisable(GL_BLEND);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
        glDisable(GL_SAMPLE_COVERAGE);
        glDisable(GL_RASTERIZER_DISCARD);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        for (int i = 0; i < kUnitCount; i++) glBindSampler(i, 0);
    }

    static void setEnabled(GLenum cap, GLboolean on) {
        if (on) glEnable(cap); else glDisable(cap);
    }

    void restore() {
        glUseProgram(program);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, arrayBuffer);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpackBuffer);
        for (int i = 0; i < kUnitCount; i++) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, tex2d[i]);
            glBindTexture(GL_TEXTURE_3D, tex3d[i]);
            glBindSampler(i, sampler[i]);
        }
        glActiveTexture(activeTexture);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawFbo);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, readFbo);
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glBlendFuncSeparate(blendSrcRgb, blendDstRgb, blendSrcA, blendDstA);
        glBlendEquationSeparate(blendEqRgb, blendEqA);
        glPixelStorei(GL_UNPACK_ALIGNMENT, unpackAlignment);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, unpackRowLength);
        glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, unpackImageHeight);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, unpackSkipPixels);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, unpackSkipRows);
        glPixelStorei(GL_UNPACK_SKIP_IMAGES, unpackSkipImages);
        setEnabled(GL_BLEND, blend);
        setEnabled(GL_DEPTH_TEST, depth);
        setEnabled(GL_SCISSOR_TEST, scissor);
        setEnabled(GL_STENCIL_TEST, stencil);
        setEnabled(GL_CULL_FACE, cull);
        setEnabled(GL_SAMPLE_ALPHA_TO_COVERAGE, alphaToCoverage);
        setEnabled(GL_SAMPLE_COVERAGE, sampleCoverage);
        setEnabled(GL_RASTERIZER_DISCARD, rasterDiscard);
        glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
    }
};


std::string bundledSource(const std::string &name) {
    for (const auto &p : kDefaultPresets) {
        if (name == p.name) return p.source;
    }
    return kDefaultPresets[0].source;
}

std::vector<std::string> listPresets() {
    std::vector<std::string> names;
    if (DIR *dir = opendir(kDir)) {
        while (dirent *e = readdir(dir)) {
            std::string f = e->d_name;
            if (f.size() > 5 && f.compare(f.size() - 5, 5, ".frag") == 0 && f.find("debug") == std::string::npos) {
                names.push_back(f.substr(0, f.size() - 5));
            }
        }
        closedir(dir);
    }
    if (names.empty()) {
        for (const auto &p : kDefaultPresets) names.emplace_back(p.name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

void cacheUniforms() {
    GLuint p = gFx.program;
    gFx.uTex = glGetUniformLocation(p, "uTex");
    gFx.uTexel = glGetUniformLocation(p, "uTexel");
    gFx.uResolution = glGetUniformLocation(p, "uResolution");
    gFx.uTime = glGetUniformLocation(p, "uTime");
    gFx.uBloom = glGetUniformLocation(p, "uBloom");
    gFx.uDepth = glGetUniformLocation(p, "uDepth");
    gFx.uDepthValid = glGetUniformLocation(p, "uDepthValid");
    gFx.uNear = glGetUniformLocation(p, "uNear");
    gFx.uFar = glGetUniformLocation(p, "uFar");
    gFx.uLut = glGetUniformLocation(p, "uLut");
    gFx.uLutSize = glGetUniformLocation(p, "uLutSize");
    gFx.uLutStrength = glGetUniformLocation(p, "uLutStrength");
    gFx.uAO = glGetUniformLocation(p, "uAO");
    gFx.uSky = glGetUniformLocation(p, "uSky");
}

void readPresetAoSettings(const std::string &source) {
    std::map<std::string, float> v = parseConstFloats(source);
    bool usesAo = source.find("uAO") != std::string::npos;
    gFx.presetAo = usesAo && v.count("AO") ? v["AO"] : 0.0f;
    if (v.count("AO_RADIUS")) gFx.presetAoRadius = v["AO_RADIUS"];
    if (v.count("AO_THICKNESS")) gFx.presetAoThickness = std::max(0.01f, v["AO_THICKNESS"]);
}

void loadPreset(const std::string &name) {
    std::string file = path(name + ".frag");
    std::string source;
    long mtime = mtimeOf(file);
    if (mtime < 0 || !readFile(file, source)) source = bundledSource(name);
    std::string fragSource = source.find("#version") != std::string::npos
                             ? source : std::string(kFragmentHeader) + source;
    std::string error;
    GLuint program = link(fragSource, error);
    gFx.loadedPreset = name;
    gFx.loadedPresetMtime = mtime;
    if (!program) {
        LOGE("preset '%s' failed to compile, keeping previous shader:\n%s", name.c_str(), error.c_str());
        writeFile(path("last_error.txt"), "Preset: " + name + "\n\n" + error);
        if (gFx.program == 0) {
            gFx.program = link(std::string(kFragmentHeader) + kDefaultPresets[0].source, error);
        }
    } else {
        if (gFx.program) glDeleteProgram(gFx.program);
        gFx.program = program;
        readPresetAoSettings(source);
        unlink(path("last_error.txt").c_str());
        LOGI("loaded preset '%s'", name.c_str());
    }
    if (gFx.program) cacheUniforms();
}

void loadLut(const std::string &name) {
    gFx.loadedLut = name;
    gFx.loadedLutMtime = name.empty() ? -1 : mtimeOf(path(name));
    if (gFx.lut) {
        glDeleteTextures(1, &gFx.lut);
        gFx.lut = 0;
        gFx.lutSize = 0;
    }
    if (name.empty()) return;
    std::string text;
    if (!readFile(path(name), text)) {
        LOGW("LUT '%s' not found", name.c_str());
        return;
    }
    int size = 0;
    std::vector<unsigned char> data;
    const char *p = text.c_str();
    while (*p) {
        const char *end = strchr(p, '\n');
        std::string line(p, end ? end - p : strlen(p));
        p = end ? end + 1 : p + line.size();
        if (line.empty() || line[0] == '#') continue;
        if (line.compare(0, 11, "LUT_3D_SIZE") == 0) {
            size = atoi(line.c_str() + 11);
            if (size < 2 || size > 128) {
                LOGW("LUT '%s' has unsupported size %d", name.c_str(), size);
                return;
            }
            data.reserve((size_t) size * size * size * 3);
            continue;
        }
        if (size == 0 || !(isdigit((unsigned char) line[0]) || line[0] == '-' || line[0] == '.')) continue;
        float r, g, b;
        if (sscanf(line.c_str(), "%f %f %f", &r, &g, &b) == 3) {
            data.push_back((unsigned char) std::lround(std::clamp(r, 0.f, 1.f) * 255.f));
            data.push_back((unsigned char) std::lround(std::clamp(g, 0.f, 1.f) * 255.f));
            data.push_back((unsigned char) std::lround(std::clamp(b, 0.f, 1.f) * 255.f));
        }
    }
    if (size == 0 || data.size() != (size_t) size * size * size * 3) {
        LOGW("LUT '%s' is malformed (%zu values)", name.c_str(), data.size() / 3);
        return;
    }
    glGenTextures(1, &gFx.lut);
    glBindTexture(GL_TEXTURE_3D, gFx.lut);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGB8, size, size, size, 0, GL_RGB, GL_UNSIGNED_BYTE, data.data());
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    gFx.lutSize = (float) size;
    LOGI("loaded LUT '%s' (%d^3)", name.c_str(), size);
}

// The settings files live on /sdcard, a FUSE filesystem: a stat() there can take milliseconds
// (BlueStacks especially), which is a hitch when done on the render thread. A background thread
// stats them once a second; the render thread only compares the numbers it left.
std::atomic<long> gWatchConfig{-2}, gWatchPreset{-2}, gWatchLut{-2};
std::mutex gWatchLock;
std::string gWatchPresetName, gWatchLutName;

void *fileWatcher(void *) {
    for (;;) {
        std::string preset, lut;
        {
            std::lock_guard<std::mutex> g(gWatchLock);
            preset = gWatchPresetName;
            lut = gWatchLutName;
        }
        gWatchConfig = mtimeOf(path("config.txt"));
        gWatchPreset = preset.empty() ? -2 : mtimeOf(path(preset + ".frag"));
        gWatchLut = lut.empty() ? -1 : mtimeOf(path(lut));
        sleep(1);
    }
    return nullptr;
}

void checkForChanges() {
    static bool watcherStarted = false;
    bool forced = config().forceReload.exchange(false);
    bool first = gFx.loadedGeneration < 0;
    if (!forced && !first && ++gFx.framesSinceCheck < kReloadCheckInterval) return;
    gFx.framesSinceCheck = 0;
    if (forced) {
        gFx.configMtime = -2;
        gFx.loadedPresetMtime = -2;
        gFx.loadedLutMtime = -2;
    }
    if (!watcherStarted) {
        watcherStarted = true;
        pthread_t t;
        if (pthread_create(&t, nullptr, fileWatcher, nullptr) == 0) pthread_detach(t);
    }

    // first check / forced reload: look at the files now; otherwise use the watcher's numbers
    long configMtime = (first || forced) ? mtimeOf(path("config.txt")) : gWatchConfig.load();
    if (configMtime != gFx.configMtime) {
        gFx.configMtime = configMtime;
        loadConfig();
    }
    std::string preset = currentPreset();
    int generation = config().generation.load();
    bool presetFileChanged = (first || forced) ? true : gWatchPreset.load() != gFx.loadedPresetMtime;
    if (generation != gFx.loadedGeneration || preset != gFx.loadedPreset || presetFileChanged) {
        if (generation != gFx.loadedGeneration || preset != gFx.loadedPreset || first || forced ||
            mtimeOf(path(preset + ".frag")) != gFx.loadedPresetMtime) {
            loadPreset(preset);
        }
    }
    std::string lut = currentLut();
    bool lutFileChanged = !lut.empty() && ((first || forced) || gWatchLut.load() != gFx.loadedLutMtime);
    if (lut != gFx.loadedLut || (lutFileChanged && mtimeOf(path(lut)) != gFx.loadedLutMtime)) {
        loadLut(lut);
    }
    {
        std::lock_guard<std::mutex> g(gWatchLock);
        gWatchPresetName = preset;
        gWatchLutName = lut;
    }
    gFx.loadedGeneration = generation;
}


void readSurfaceFormat() {
    EGLDisplay display = eglGetCurrentDisplay();
    EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
    EGLint configId = 0;
    eglQuerySurface(display, surface, EGL_CONFIG_ID, &configId);
    EGLint attribs[] = {EGL_CONFIG_ID, configId, EGL_NONE};
    EGLConfig cfg = nullptr;
    EGLint count = 0;
    if (eglChooseConfig(display, attribs, &cfg, 1, &count) && count > 0) {
        eglGetConfigAttrib(display, cfg, EGL_RED_SIZE, &gFx.surfRed);
        eglGetConfigAttrib(display, cfg, EGL_ALPHA_SIZE, &gFx.surfAlpha);
        eglGetConfigAttrib(display, cfg, EGL_DEPTH_SIZE, &gFx.surfDepth);
        eglGetConfigAttrib(display, cfg, EGL_STENCIL_SIZE, &gFx.surfStencil);
        eglGetConfigAttrib(display, cfg, EGL_SAMPLES, &gFx.surfSamples);
    }
    gFx.surfaceKnown = true;
    LOGI("window surface: R%d A%d depth %d stencil %d samples %d", gFx.surfRed, gFx.surfAlpha,
         gFx.surfDepth, gFx.surfStencil, gFx.surfSamples);
}

bool initResources() {
    const char *version = reinterpret_cast<const char *>(glGetString(GL_VERSION));
    if (version == nullptr || strstr(version, "OpenGL ES 3") == nullptr) {
        LOGE("unsupported GL context (%s), effect disabled", version ? version : "null");
        return false;
    }
    const GLfloat verts[] = {-1.f, -1.f, 3.f, -1.f, -1.f, 3.f};
    glGenVertexArrays(1, &gFx.vao);
    glBindVertexArray(gFx.vao);
    glGenBuffers(1, &gFx.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, gFx.vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);

    const unsigned char black[4] = {0, 0, 0, 255}, white[4] = {255, 255, 255, 255};
    gFx.black2d = makeTexture2D(GL_RGBA8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, black, GL_NEAREST);
    gFx.white2d = makeTexture2D(GL_RGBA8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, white, GL_NEAREST);
    glGenTextures(1, &gFx.dummy3d);
    glBindTexture(GL_TEXTURE_3D, gFx.dummy3d);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA8, 1, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, black);

    glGenTextures(1, &gFx.scene.texture);
    glGenFramebuffers(1, &gFx.scene.fbo);
    for (auto &level : gFx.bloom) {
        glGenTextures(1, &level.texture);
        glGenFramebuffers(1, &level.fbo);
    }
    gFx.bloomPrefilter = linkInternal(kBloomPrefilter, "bloom prefilter");
    gFx.bloomDown = linkInternal(kBloomDown, "bloom downsample");
    gFx.bloomUp = linkInternal(kBloomUp, "bloom upsample");
    gFx.aoProgram = linkInternal(kAoShader, "ambient occlusion");
    gFx.fxaaProgram = linkInternal(kFxaaShader, "fxaa");
    gFx.fxaaSrc = glGetUniformLocation(gFx.fxaaProgram, "uSrc");
    gFx.fxaaTexel = glGetUniformLocation(gFx.fxaaProgram, "uSrcTexel");
    glGenTextures(1, &gFx.fxaa.texture);
    glGenFramebuffers(1, &gFx.fxaa.fbo);
    gFx.taaProgram = linkInternal(kTaaShader, "temporal aa");
    gFx.taaCur = glGetUniformLocation(gFx.taaProgram, "uCur");
    gFx.taaHist = glGetUniformLocation(gFx.taaProgram, "uHist");
    gFx.taaTexel = glGetUniformLocation(gFx.taaProgram, "uTexel");
    gFx.taaWeight = glGetUniformLocation(gFx.taaProgram, "uWeight");
    for (auto &t : gFx.taa) {
        glGenTextures(1, &t.texture);
        glGenFramebuffers(1, &t.fbo);
    }
    gFx.preSrc = glGetUniformLocation(gFx.bloomPrefilter, "uSrc");
    gFx.preTexel = glGetUniformLocation(gFx.bloomPrefilter, "uSrcTexel");
    gFx.preThreshold = glGetUniformLocation(gFx.bloomPrefilter, "uThreshold");
    gFx.downSrc = glGetUniformLocation(gFx.bloomDown, "uSrc");
    gFx.downTexel = glGetUniformLocation(gFx.bloomDown, "uSrcTexel");
    gFx.upSrc = glGetUniformLocation(gFx.bloomUp, "uSrc");
    gFx.upTexel = glGetUniformLocation(gFx.bloomUp, "uSrcTexel");
    gFx.upRadius = glGetUniformLocation(gFx.bloomUp, "uRadius");
    gFx.aoDepth = glGetUniformLocation(gFx.aoProgram, "uDepth");
    gFx.aoResolution = glGetUniformLocation(gFx.aoProgram, "uResolution");
    gFx.aoNear = glGetUniformLocation(gFx.aoProgram, "uNear");
    gFx.aoFar = glGetUniformLocation(gFx.aoProgram, "uFar");
    gFx.aoRadius = glGetUniformLocation(gFx.aoProgram, "uRadius");
    gFx.aoThickness = glGetUniformLocation(gFx.aoProgram, "uThickness");
    glGenTextures(1, &gFx.ao.texture);
    glGenFramebuffers(1, &gFx.ao.fbo);
    gFx.skyProgram = linkInternal(kSkyShader, "sky colour");
    gFx.skyScene = glGetUniformLocation(gFx.skyProgram, "uScene");
    gFx.skyDepth = glGetUniformLocation(gFx.skyProgram, "uDepth");
    gFx.skyPrevious = glGetUniformLocation(gFx.skyProgram, "uPrevious");
    gFx.skyRate = glGetUniformLocation(gFx.skyProgram, "uRate");
    for (auto &t : gFx.sky) {
        const unsigned short zero[4] = {0, 0, 0, 0};
        glGenTextures(1, &t.texture);
        glBindTexture(GL_TEXTURE_2D, t.texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_HALF_FLOAT, zero);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glGenFramebuffers(1, &t.fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t.fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture, 0);
        if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            const unsigned char zero8[4] = {0, 0, 0, 0};
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, zero8);
        }
        t.width = t.height = 1;
    }
    const char *ext = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
    if (ext && strstr(ext, "GL_EXT_disjoint_timer_query")) {
        pGenQueries = (PFNGLGENQUERIESEXTPROC) eglGetProcAddress("glGenQueriesEXT");
        pBeginQuery = (PFNGLBEGINQUERYEXTPROC) eglGetProcAddress("glBeginQueryEXT");
        pEndQuery = (PFNGLENDQUERYEXTPROC) eglGetProcAddress("glEndQueryEXT");
        pGetQueryUiv = (PFNGLGETQUERYOBJECTUIVEXTPROC) eglGetProcAddress("glGetQueryObjectuivEXT");
        pGetQueryUi64v = (PFNGLGETQUERYOBJECTUI64VEXTPROC) eglGetProcAddress("glGetQueryObjectui64vEXT");
        if (pGenQueries && pBeginQuery && pEndQuery && pGetQueryUiv && pGetQueryUi64v) {
            pGenQueries(kTimerQueries * kStageCount, &gFx.timers[0][0]);
            gFx.timerSupported = true;
        }
    }
    gFx.startTime = gFx.statsStart = nowSec();
    return true;
}

bool transferFormat(GLenum internal, GLenum &format, GLenum &type) {
    switch (internal) {
        case GL_RGBA8: format = GL_RGBA; type = GL_UNSIGNED_BYTE; return true;
        case GL_SRGB8_ALPHA8: format = GL_RGBA; type = GL_UNSIGNED_BYTE; return true;
        case GL_RGB8: format = GL_RGB; type = GL_UNSIGNED_BYTE; return true;
        case GL_RGB565: format = GL_RGB; type = GL_UNSIGNED_SHORT_5_6_5; return true;
        case GL_RGB10_A2: format = GL_RGBA; type = GL_UNSIGNED_INT_2_10_10_10_REV; return true;
        case GL_R11F_G11F_B10F: format = GL_RGB; type = GL_HALF_FLOAT; return true;
        case GL_RGBA16F: format = GL_RGBA; type = GL_HALF_FLOAT; return true;
        case GL_DEPTH_COMPONENT16: format = GL_DEPTH_COMPONENT; type = GL_UNSIGNED_SHORT; return true;
        case GL_DEPTH_COMPONENT24: format = GL_DEPTH_COMPONENT; type = GL_UNSIGNED_INT; return true;
        case GL_DEPTH_COMPONENT32F: format = GL_DEPTH_COMPONENT; type = GL_FLOAT; return true;
        case GL_DEPTH24_STENCIL8: format = GL_DEPTH_STENCIL; type = GL_UNSIGNED_INT_24_8; return true;
        case GL_DEPTH32F_STENCIL8: format = GL_DEPTH_STENCIL; type = GL_FLOAT_32_UNSIGNED_INT_24_8_REV; return true;
        default: return false;
    }
}

struct AttachmentInfo {
    GLenum internal = 0;
    GLint samples = 0;
};

AttachmentInfo readAttachment(GLenum attachment) {
    AttachmentInfo info;
    GLint type = GL_NONE, name = 0;
    glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, attachment,
                                          GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type);
    if (type == GL_RENDERBUFFER || type == GL_TEXTURE) {
        glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, attachment,
                                              GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &name);
    }
    if (type == GL_RENDERBUFFER) {
        GLint previous = 0, format = 0, samples = 0;
        glGetIntegerv(GL_RENDERBUFFER_BINDING, &previous);
        glBindRenderbuffer(GL_RENDERBUFFER, name);
        glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_INTERNAL_FORMAT, &format);
        glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_SAMPLES, &samples);
        glBindRenderbuffer(GL_RENDERBUFFER, previous);
        info.internal = format;
        info.samples = samples;
    } else if (type == GL_TEXTURE) {
        GLint level = 0, format = 0;
        glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, attachment,
                                              GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL, &level);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, name);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_INTERNAL_FORMAT, &format);
        if (glGetError() == GL_NO_ERROR) info.internal = format;
    }
    while (glGetError() != GL_NO_ERROR) {}
    return info;
}

void targetFormats(GLint fbo, GLenum &color, GLenum &depth) {
    GLenum f, t;
    if (fbo == 0) {
        color = GL_RGBA8;
        if (gFx.surfRed == 8 && gFx.surfAlpha == 0) color = GL_RGB8;
        else if (gFx.surfRed == 5 && gFx.surfSamples > 1) color = GL_RGB565;
        if (gFx.surfDepth == 0) depth = 0;
        else if (gFx.surfDepth >= 24 && gFx.surfStencil >= 8) depth = GL_DEPTH24_STENCIL8;
        else if (gFx.surfDepth >= 32) depth = GL_DEPTH_COMPONENT32F;
        else if (gFx.surfDepth >= 24) depth = GL_DEPTH_COMPONENT24;
        else depth = GL_DEPTH_COMPONENT16;
        return;
    }
    AttachmentInfo c = readAttachment(GL_COLOR_ATTACHMENT0);
    color = c.internal && transferFormat(c.internal, f, t) ? c.internal : GL_RGBA8;
    AttachmentInfo d = readAttachment(GL_DEPTH_ATTACHMENT);
    if (!d.internal) d = readAttachment(GL_DEPTH_STENCIL_ATTACHMENT);
    depth = d.internal && transferFormat(d.internal, f, t) ? d.internal : 0;
}

bool ensureSceneTarget(GLint width, GLint height, bool mips, GLenum internal) {
    GLenum format = GL_RGBA, type = GL_UNSIGNED_BYTE;
    transferFormat(internal, format, type);
    Target &t = gFx.scene;
    if (width == t.width && height == t.height && mips == gFx.sceneHasMips && internal == gFx.sceneFormat) return true;
    glBindTexture(GL_TEXTURE_2D, t.texture);
    GLint levels = 1;
    if (mips) {
        for (GLint s = std::max(width, height); s > 1; s >>= 1) levels++;
    }
    for (GLint level = 0, w = width, h = height; level < levels; level++) {
        glTexImage2D(GL_TEXTURE_2D, level, internal, w, h, 0, format, type, nullptr);
        w = std::max(1, w / 2);
        h = std::max(1, h / 2);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, levels - 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t.fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture, 0);
    GLenum status = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        LOGE("scene framebuffer incomplete (0x%x)", status);
        return false;
    }
    t.width = width;
    t.height = height;
    gFx.sceneHasMips = mips;
    gFx.sceneFormat = internal;
    return true;
}

bool ensureDepthTarget(GLint width, GLint height, GLenum internal) {
    if (internal == 0) return false;
    if (internal != gFx.depthFormat) {
        gFx.depthBroken = false;
        gFx.depthWidth = gFx.depthHeight = 0;
    }
    if (gFx.depthBroken) return false;
    if (gFx.depthTexture && width == gFx.depthWidth && height == gFx.depthHeight) return true;
    GLenum format = GL_DEPTH_COMPONENT, type = GL_UNSIGNED_INT;
    transferFormat(internal, format, type);
    GLenum attachment = format == GL_DEPTH_STENCIL ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT;
    gFx.depthFormat = internal;
    if (!gFx.depthTexture) glGenTextures(1, &gFx.depthTexture);
    if (!gFx.depthFbo) glGenFramebuffers(1, &gFx.depthFbo);
    glBindTexture(GL_TEXTURE_2D, gFx.depthTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, internal, width, height, 0, format, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gFx.depthFbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, attachment, GL_TEXTURE_2D, gFx.depthTexture, 0);
    GLenum none = GL_NONE;
    glDrawBuffers(1, &none);
    GLenum status = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        LOGE("depth framebuffer incomplete (0x%x), depth effects unavailable", status);
        gFx.depthBroken = true;
        return false;
    }
    gFx.depthWidth = width;
    gFx.depthHeight = height;
    return true;
}

bool ensureBloomTargets(GLint width, GLint height) {
    GLint w = std::max(1, width / 2), h = std::max(1, height / 2);
    if (gFx.bloom[0].width == w && gFx.bloom[0].height == h) return true;
    for (auto &level : gFx.bloom) {
        glBindTexture(GL_TEXTURE_2D, level.texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, level.fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, level.texture, 0);
        level.width = w;
        level.height = h;
        w = std::max(1, w / 2);
        h = std::max(1, h / 2);
    }
    return glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}


void drawFullscreen() {
    glBindVertexArray(gFx.vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

// Anti-aliases the captured scene in place: scene -> fxaa target (FXAA pass) -> blit back
// into the scene's level 0, so bloom, AO, sky and the preset all see the smoothed image.
void runFxaa() {
    if (!config().fxaa || !gFx.fxaaProgram || gFx.fxaaBroken) return;
    Target &s = gFx.scene;
    Target &t = gFx.fxaa;
    if (t.width != s.width || t.height != s.height || gFx.fxaaFormat != gFx.sceneFormat) {
        GLenum format = GL_RGBA, type = GL_UNSIGNED_BYTE;
        transferFormat(gFx.sceneFormat, format, type);
        glBindTexture(GL_TEXTURE_2D, t.texture);
        glTexImage2D(GL_TEXTURE_2D, 0, gFx.sceneFormat, s.width, s.height, 0, format, type, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t.fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture, 0);
        if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            LOGE("fxaa framebuffer incomplete, fxaa disabled for this context");
            gFx.fxaaBroken = true;
            return;
        }
        t.width = s.width;
        t.height = s.height;
        gFx.fxaaFormat = gFx.sceneFormat;
        LOGI("fxaa enabled at %dx%d", t.width, t.height);
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t.fbo);
    glViewport(0, 0, t.width, t.height);
    glUseProgram(gFx.fxaaProgram);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s.texture);
    glUniform1i(gFx.fxaaSrc, 0);
    glUniform2f(gFx.fxaaTexel, 1.0f / s.width, 1.0f / s.height);
    drawFullscreen();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, t.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s.fbo);
    glBlitFramebuffer(0, 0, t.width, t.height, 0, 0, s.width, s.height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        LOGE("fxaa pass failed (0x%x), fxaa disabled for this context", err);
        gFx.fxaaBroken = true;
    }
}

// Temporal AA (anti-shimmer): scene + taa[prev] -> taa[next] -> blit back into the scene.
void runTaa() {
    float strength = config().temporalAa.load();
    if (strength <= 0.0f || !gFx.taaProgram || gFx.taaBroken) {
        gFx.taaValid = false;
        return;
    }
    Target &s = gFx.scene;
    // History in RGBA8 (or the scene's float format): a 16-bit scene would band as it accumulates.
    GLenum internal = (gFx.sceneFormat == GL_RGBA16F || gFx.sceneFormat == GL_R11F_G11F_B10F) ? gFx.sceneFormat
                                                                                              : GL_RGBA8;
    if (gFx.taa[0].width != s.width || gFx.taa[0].height != s.height || gFx.taaFormat != internal) {
        GLenum format = GL_RGBA, type = GL_UNSIGNED_BYTE;
        transferFormat(internal, format, type);
        for (auto &t : gFx.taa) {
            glBindTexture(GL_TEXTURE_2D, t.texture);
            glTexImage2D(GL_TEXTURE_2D, 0, internal, s.width, s.height, 0, format, type, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t.fbo);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture, 0);
            if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                LOGE("temporal aa framebuffer incomplete, disabled for this context");
                gFx.taaBroken = true;
                return;
            }
            t.width = s.width;
            t.height = s.height;
        }
        gFx.taaFormat = internal;
        gFx.taaValid = false;
        LOGI("temporal aa enabled at %dx%d (strength %.2f)", s.width, s.height, strength);
    }
    Target &prev = gFx.taa[gFx.taaIndex];
    Target &next = gFx.taa[gFx.taaIndex ^ 1];
    // Weight of the current frame: 1 = no smoothing, 0.12 at full strength.
    float weight = gFx.taaValid ? 1.0f - 0.88f * strength : 1.0f;

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, next.fbo);
    glViewport(0, 0, next.width, next.height);
    glUseProgram(gFx.taaProgram);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s.texture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, prev.texture);
    glUniform1i(gFx.taaCur, 0);
    glUniform1i(gFx.taaHist, 1);
    glUniform2f(gFx.taaTexel, 1.0f / s.width, 1.0f / s.height);
    glUniform1f(gFx.taaWeight, weight);
    drawFullscreen();
    glActiveTexture(GL_TEXTURE0);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, next.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s.fbo);
    glBlitFramebuffer(0, 0, next.width, next.height, 0, 0, s.width, s.height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        LOGE("temporal aa pass failed (0x%x), disabled for this context", err);
        gFx.taaBroken = true;
        gFx.taaValid = false;
        return;
    }
    gFx.taaIndex ^= 1;
    gFx.taaValid = true;
}

void bloomPass(GLuint program, GLint srcLoc, GLint texelLoc, GLuint src, GLint srcW, GLint srcH, const Target &dst) {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dst.fbo);
    glViewport(0, 0, dst.width, dst.height);
    glUseProgram(program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, src);
    glUniform1i(srcLoc, 0);
    glUniform2f(texelLoc, 1.0f / srcW, 1.0f / srcH);
    drawFullscreen();
}

void runBloom() {
    if (!gFx.bloomPrefilter || !gFx.bloomDown || !gFx.bloomUp) return;
    if (!ensureBloomTargets(gFx.scene.width, gFx.scene.height)) return;
    glUseProgram(gFx.bloomPrefilter);
    glUniform1f(gFx.preThreshold, config().bloomThreshold.load());
    bloomPass(gFx.bloomPrefilter, gFx.preSrc, gFx.preTexel, gFx.scene.texture, gFx.scene.width, gFx.scene.height,
              gFx.bloom[0]);
    for (int i = 1; i < kBloomLevels; i++) {
        const Target &src = gFx.bloom[i - 1];
        bloomPass(gFx.bloomDown, gFx.downSrc, gFx.downTexel, src.texture, src.width, src.height, gFx.bloom[i]);
    }
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glUseProgram(gFx.bloomUp);
    glUniform1f(gFx.upRadius, config().bloomRadius.load());
    for (int i = kBloomLevels - 1; i > 0; i--) {
        const Target &src = gFx.bloom[i];
        bloomPass(gFx.bloomUp, gFx.upSrc, gFx.upTexel, src.texture, src.width, src.height, gFx.bloom[i - 1]);
    }
    glDisable(GL_BLEND);
}

void runSky(bool depthValid) {
    if (!depthValid || !gFx.skyProgram) return;
    const Target &previous = gFx.sky[gFx.skyIndex];
    const Target &next = gFx.sky[1 - gFx.skyIndex];
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, next.fbo);
    glViewport(0, 0, 1, 1);
    glUseProgram(gFx.skyProgram);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gFx.scene.texture);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, gFx.depthTexture);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, previous.texture);
    glUniform1i(gFx.skyScene, 0);
    glUniform1i(gFx.skyDepth, 1);
    glUniform1i(gFx.skyPrevious, 2);
    double now = nowSec();
    double dt = gFx.lastSkyTime > 0 ? std::min(now - gFx.lastSkyTime, 0.5) : 0.016;
    gFx.lastSkyTime = now;
    glUniform1f(gFx.skyRate, (float) (1.0 - std::exp(-dt / 4.0)));
    drawFullscreen();
    gFx.skyIndex = 1 - gFx.skyIndex;
}

bool runAo(bool depthValid) {
    bool wanted = depthValid && gFx.aoProgram && gFx.presetAo > 0.0f &&
                  !(config().thermalGuard && config().thermalLevel >= 2);
    if (!wanted) return false;
    GLint w = std::max(1, gFx.scene.width / 2), h = std::max(1, gFx.scene.height / 2);
    if (gFx.ao.width != w || gFx.ao.height != h) {
        glBindTexture(GL_TEXTURE_2D, gFx.ao.texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gFx.ao.fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gFx.ao.texture, 0);
        if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            LOGE("AO target incomplete, ambient occlusion disabled");
            glDeleteProgram(gFx.aoProgram);
            gFx.aoProgram = 0;
            return false;
        }
        gFx.ao.width = w;
        gFx.ao.height = h;
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gFx.ao.fbo);
    glViewport(0, 0, w, h);
    glUseProgram(gFx.aoProgram);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gFx.depthTexture);
    glUniform1i(gFx.aoDepth, 0);
    glUniform2f(gFx.aoResolution, (float) gFx.scene.width, (float) gFx.scene.height);
    glUniform1f(gFx.aoNear, gFx.frameNear);
    glUniform1f(gFx.aoFar, gFx.frameFar);
    glUniform1f(gFx.aoRadius, gFx.presetAoRadius);
    glUniform1f(gFx.aoThickness, gFx.presetAoThickness);
    drawFullscreen();
    return true;
}

void captureDepth(GLint fbo, GLint x, GLint y, GLint w, GLint h, GLenum internal) {
    if (!config().depthEffects) return;
    if (!ensureDepthTarget(w, h, internal)) return;
    while (glGetError() != GL_NO_ERROR) {}
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gFx.depthFbo);
    glBlitFramebuffer(x, y, x + w, y + h, 0, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        LOGE("depth capture from fbo %d (format 0x%x) failed (0x%x), depth effects unavailable",
             fbo, internal, err);
        gFx.depthBroken = true;
        return;
    }
    gFx.depthCapturedThisFrame = true;
}

void collectTimers() {
    for (int slot = 0; slot < kTimerQueries; slot++) {
        if (!gFx.slotBusy[slot]) continue;
        bool ready = true;
        for (int s = 0; s < kStageCount && ready; s++) {
            if (!gFx.timerPending[slot][s]) continue;
            GLuint available = 0;
            pGetQueryUiv(gFx.timers[slot][s], GL_QUERY_RESULT_AVAILABLE_EXT, &available);
            ready = available != 0;
        }
        if (!ready) continue;
        GLint disjoint = 0;
        glGetIntegerv(GL_GPU_DISJOINT_EXT, &disjoint);
        double frameTotal = 0;
        for (int s = 0; s < kStageCount; s++) {
            if (!gFx.timerPending[slot][s]) continue;
            GLuint64 ns = 0;
            pGetQueryUi64v(gFx.timers[slot][s], GL_QUERY_RESULT_EXT, &ns);
            if (!disjoint) {
                gFx.stageSum[s] += ns / 1e6;
                gFx.stageSamples[s]++;
                frameTotal += ns / 1e6;
            }
            gFx.timerPending[slot][s] = false;
        }
        if (!disjoint) {
            gFx.gpuTimeSum += frameTotal;
            gFx.gpuTimeSamples++;
        }
        gFx.slotBusy[slot] = false;
    }
}

void beginFrameTiming() {
    gFx.timingThisFrame = false;
    if (!gFx.timerSupported || !config().stats) return;
    collectTimers();
    if (gFx.slotBusy[gFx.timerIndex]) return;
    gFx.slotBusy[gFx.timerIndex] = true;
    gFx.timingThisFrame = true;
}

void beginStage(Stage s) {
    if (!gFx.timingThisFrame) return;
    pBeginQuery(GL_TIME_ELAPSED_EXT, gFx.timers[gFx.timerIndex][s]);
    gFx.timerPending[gFx.timerIndex][s] = glGetError() == GL_NO_ERROR;
}

void endStage(Stage s) {
    if (!gFx.timingThisFrame || !gFx.timerPending[gFx.timerIndex][s]) return;
    pEndQuery(GL_TIME_ELAPSED_EXT);
}

void endFrameTiming() {
    if (!gFx.timingThisFrame) return;
    bool any = false;
    for (int s = 0; s < kStageCount; s++) any |= gFx.timerPending[gFx.timerIndex][s];
    if (!any) gFx.slotBusy[gFx.timerIndex] = false;
    gFx.timerIndex = (gFx.timerIndex + 1) % kTimerQueries;
    gFx.timingThisFrame = false;
}

bool ensureContext() {
    EGLContext context = eglGetCurrentContext();
    if (context == EGL_NO_CONTEXT) return false;
    if (gFx.context != context) {
        gFx = FxState();
        gFx.context = context;
        gFx.failed = !initResources();
    }
    return !gFx.failed;
}

void processFrame(bool beforeUi, GLint fbo, GLint rx, GLint ry, GLint width, GLint height) {
    if (gFx.processedThisFrame || !ensureContext()) return;
    gFx.processedThisFrame = true;
    double start = nowSec();
    if (width <= 0 || height <= 0) return;

    setRenderHooksBusy(true);
    SavedState saved{};
    saved.save();
    while (glGetError() != GL_NO_ERROR) {}

    if (!gFx.surfaceKnown) readSurfaceFormat();
    checkForChanges();
    if (!config().enabled || gFx.program == 0) {
        saved.restore();
        setRenderHooksBusy(false);
        return;
    }
    beginFrameTiming();
    beginStage(kStageCapture);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    GLenum colorFormat = GL_RGBA8, depthFormat = 0;
    targetFormats(fbo, colorFormat, depthFormat);
    if (fbo != gFx.lastTargetFbo || width != gFx.lastTargetWidth) {
        gFx.lastTargetFbo = fbo;
        gFx.lastTargetWidth = width;
        LOGI("effect target: fbo %d %dx%d at %d,%d | colour 0x%x depth 0x%x | %s", fbo, width, height,
             rx, ry, colorFormat, depthFormat, beforeUi ? "before HUD" : "at swap");
    }

    bool mips = config().mipmaps;
    bool ok = ensureSceneTarget(width, height, mips, colorFormat);
    if (ok) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gFx.scene.fbo);
        glBlitFramebuffer(rx, ry, rx + width, ry + height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    GLenum err = glGetError();
    if (err == GL_INVALID_FRAMEBUFFER_OPERATION && fbo != 0 && repairFramebuffer(fbo)) {
        gFx.scene.width = gFx.scene.height = 0;
        endStage(kStageCapture);
        endFrameTiming();
        saved.restore();
        setRenderHooksBusy(false);
        return;
    }
    if (!ok || err != GL_NO_ERROR) {
        gFx.consecutiveFailures++;
        LOGE("frame capture failed (0x%x) %dx%d, attempt %d", err, width, height, gFx.consecutiveFailures);
        if (gFx.consecutiveFailures >= kMaxConsecutiveFailures) {
            LOGE("too many failures, effect disabled for this context");
            gFx.failed = true;
        }
        gFx.scene.width = gFx.scene.height = 0;
        endStage(kStageCapture);
        endFrameTiming();
        saved.restore();
        setRenderHooksBusy(false);
        return;
    }
    gFx.consecutiveFailures = 0;

    bool useSnapshot = beforeUi && gFx.depthSnapshotFbo == fbo && gFx.depthCapturedThisFrame &&
                       drawsSinceDepthClear(fbo) < gFx.depthSnapshotDraws;
    if (useSnapshot) gFx.statsSnapshotFrames++;
    else if (beforeUi || !gFx.depthFromInvalidate) captureDepth(fbo, rx, ry, width, height, depthFormat);
    bool depthValid = gFx.depthCapturedThisFrame && !gFx.depthBroken;

    bool fromGame = config().sceneFbo.load() == fbo && config().sceneNear.load() > 0.0f;
    gFx.frameNear = fromGame ? config().sceneNear.load() : config().cameraNear.load();
    gFx.frameFar = fromGame ? config().sceneFar.load() : config().cameraFar.load();
    if (!gFx.loggedClipSource && fromGame) {
        gFx.loggedClipSource = true;
        LOGI("depth effects use the game's camera clip planes (camera_near/camera_far are a fallback)");
    }

    runFxaa();
    runTaa();

    if (mips) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, gFx.scene.texture);
        glGenerateMipmap(GL_TEXTURE_2D);
    }
    endStage(kStageCapture);

    bool bloom = config().bloom;
    if (bloom) {
        beginStage(kStageBloom);
        runBloom();
        endStage(kStageBloom);
    }
    runSky(depthValid);
    beginStage(kStageAo);
    bool ao = runAo(depthValid);
    endStage(kStageAo);

    beginStage(kStageFinal);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
    glViewport(rx, ry, width, height);
    glUseProgram(gFx.program);
    glActiveTexture(GL_TEXTURE0 + kUnitScene);
    glBindTexture(GL_TEXTURE_2D, gFx.scene.texture);
    glActiveTexture(GL_TEXTURE0 + kUnitBloom);
    glBindTexture(GL_TEXTURE_2D, bloom ? gFx.bloom[0].texture : gFx.black2d);
    glActiveTexture(GL_TEXTURE0 + kUnitDepth);
    glBindTexture(GL_TEXTURE_2D, depthValid ? gFx.depthTexture : gFx.white2d);
    glActiveTexture(GL_TEXTURE0 + kUnitLut);
    glBindTexture(GL_TEXTURE_3D, gFx.lut ? gFx.lut : gFx.dummy3d);
    glActiveTexture(GL_TEXTURE0 + kUnitAo);
    glBindTexture(GL_TEXTURE_2D, ao ? gFx.ao.texture : gFx.white2d);
    glUniform1i(gFx.uAO, kUnitAo);
    glActiveTexture(GL_TEXTURE0 + kUnitSky);
    glBindTexture(GL_TEXTURE_2D, gFx.sky[gFx.skyIndex].texture);
    glUniform1i(gFx.uSky, kUnitSky);
    glUniform1i(gFx.uTex, kUnitScene);
    glUniform1i(gFx.uBloom, kUnitBloom);
    glUniform1i(gFx.uDepth, kUnitDepth);
    glUniform1i(gFx.uLut, kUnitLut);
    glUniform2f(gFx.uTexel, 1.0f / width, 1.0f / height);
    glUniform2f(gFx.uResolution, (float) width, (float) height);
    glUniform1f(gFx.uTime, (float) (nowSec() - gFx.startTime));
    glUniform1f(gFx.uDepthValid, depthValid ? 1.0f : 0.0f);
    glUniform1f(gFx.uNear, gFx.frameNear);
    glUniform1f(gFx.uFar, gFx.frameFar);
    glUniform1f(gFx.uLutSize, gFx.lutSize);
    glUniform1f(gFx.uLutStrength, gFx.lut ? config().lutStrength.load() : 0.0f);
    drawFullscreen();
    endStage(kStageFinal);

    endFrameTiming();
    saved.restore();
    setRenderHooksBusy(false);

    gFx.statsFxTime += nowSec() - start;
    if (beforeUi) gFx.statsUiSplits++;
    if (depthValid) gFx.statsDepthFrames++;
    if (!gFx.loggedActive) {
        char name[17] = {0};
        prctl(PR_GET_NAME, name, 0, 0, 0);
        LOGI("effect active on '%s', %dx%d, %s", name, width, height,
             reinterpret_cast<const char *>(glGetString(GL_RENDERER)));
        gFx.loggedActive = true;
    }
}

float readBatteryTemp() {
    const char *paths[] = {"/sys/class/power_supply/battery/temp", "/sys/class/power_supply/battery/batt_temp"};
    for (const char *p : paths) {
        std::string text;
        if (readFile(p, text) && !text.empty()) return atoi(text.c_str()) / 10.0f;
    }
    return NAN;
}

void updateHeatGuard() {
    Config &c = config();
    float temp = readBatteryTemp();
    c.batteryTemp = temp;
    if (std::isnan(temp)) return;
    int level = c.thermalLevel.load();
    int next = level;
    if (!c.thermalGuard) {
        next = 0;
    } else {
        float limit = c.thermalLimit.load();
        if (temp >= limit + 2.0f) next = 2;
        else if (temp >= limit) next = std::max(level, 1);
        if (level == 2 && temp < limit + 0.5f) next = 1;
        if (level >= 1 && next >= 1 && temp < limit - 1.5f) next = 0;
    }
    if (next != level) {
        c.thermalLevel = next;
        c.generation++;
        LOGW("heat guard: battery %.1fC -> level %d (%s)", temp, next,
             next == 0 ? "full settings" : next == 1 ? "45 fps" : "30 fps, AO off");
    }
}

std::atomic<bool> gLaunchHealthy{false};

void markLaunchHealthy() {
    if (gLaunchHealthy.load() || gFx.startTime <= 0 || nowSec() - gFx.startTime < 20.0) return;
    if (gLaunchHealthy.exchange(true)) return;
    unlink(path(".launch_pending").c_str());
    writeFile(path(".launch_failures"), "0");
    LOGI("launch healthy (20 s of rendering)%s", config().safeMode ? " - still in safe mode until you leave it" : "");
}

void endFrame() {
    markLaunchHealthy();
    gFx.statsFrames++;
    double now = nowSec();
    double elapsed = now - gFx.statsStart;
    if (elapsed >= kStatsIntervalSec && gFx.statsStart > 0) {
        config().lastFps = (float) (gFx.statsFrames / elapsed);
        config().lastGpuMs = gFx.gpuTimeSamples ? (float) (gFx.gpuTimeSum / gFx.gpuTimeSamples) : -1.0f;
        config().lastCpuMs = (float) (gFx.statsFxTime * 1000.0 / std::max(gFx.statsFrames, 1));
        updateHeatGuard();
        if (config().stats) {
            int n = std::max(gFx.statsFrames, 1);
            char stages[160] = {0};
            size_t len = 0;
            for (int s = 0; s < kStageCount; s++) {
                if (!gFx.stageSamples[s]) continue;
                len += snprintf(stages + len, sizeof(stages) - len, "%s%s %.2f", len ? ", " : "", kStageNames[s],
                                gFx.stageSum[s] / gFx.stageSamples[s]);
            }
            LOGI("stats: %.1f fps | effect %s '%s' | cpu %.2f ms gpu %.2f ms (%s) | before-HUD %d%% depth %d%% (saved %d%%) "
                 "| lut %s | battery %.1fC heat level %d",
                 gFx.statsFrames / elapsed, config().enabled ? "ON" : "OFF", gFx.loadedPreset.c_str(),
                 gFx.statsFxTime * 1000.0 / n,
                 gFx.gpuTimeSamples ? gFx.gpuTimeSum / gFx.gpuTimeSamples : -1.0, stages,
                 gFx.statsUiSplits * 100 / n, gFx.statsDepthFrames * 100 / n, gFx.statsSnapshotFrames * 100 / n,
                 gFx.lut ? gFx.loadedLut.c_str() : "none", config().batteryTemp.load(), config().thermalLevel.load());
        }
        gFx.statsStart = now;
        gFx.statsFrames = gFx.statsUiSplits = gFx.statsDepthFrames = gFx.statsSnapshotFrames = 0;
        gFx.statsFxTime = gFx.gpuTimeSum = 0;
        gFx.gpuTimeSamples = 0;
        for (int s = 0; s < kStageCount; s++) {
            gFx.stageSum[s] = 0;
            gFx.stageSamples[s] = 0;
        }
    }
    gFx.processedThisFrame = false;
    gFx.depthCapturedThisFrame = false;
    gFx.depthFromInvalidate = false;
    gFx.depthSnapshotFbo = -1;
    gFx.depthSnapshotDraws = 0;
}

void onSwap() {
    if (!isUnityThread()) return;
    EGLint width = 0, height = 0;
    eglQuerySurface(eglGetCurrentDisplay(), eglGetCurrentSurface(EGL_DRAW), EGL_WIDTH, &width);
    eglQuerySurface(eglGetCurrentDisplay(), eglGetCurrentSurface(EGL_DRAW), EGL_HEIGHT, &height);
    if (textureReplaceActive()) {
        setRenderHooksBusy(true);
        texReplaceFlushMips();  // mipmaps for textures the game rendered into this frame
        setRenderHooksBusy(false);
    }
    processFrame(false, 0, 0, 0, width, height);
    renderHooksEndFrame();
    if (gFx.context != EGL_NO_CONTEXT) endFrame();
}

EGLBoolean my_eglSwapBuffers(EGLDisplay display, EGLSurface surface) {
    if (gInSwap) return orig_eglSwapBuffers(display, surface);
    gInSwap = true;
    onSwap();
    EGLBoolean result = orig_eglSwapBuffers(display, surface);
    gInSwap = false;
    return result;
}

EGLBoolean my_eglSwapBuffersWithDamageKHR(EGLDisplay display, EGLSurface surface, EGLint *rects, EGLint nRects) {
    if (gInSwap) return orig_eglSwapBuffersWithDamageKHR(display, surface, rects, nRects);
    gInSwap = true;
    onSwap();
    EGLBoolean result = orig_eglSwapBuffersWithDamageKHR(display, surface, nullptr, 0);
    gInSwap = false;
    return result;
}

}

void runEffectBeforeUi(int fbo, int x, int y, int width, int height) {
    processFrame(true, fbo, x, y, width, height);
}

void captureDepthBeforeClear(int fbo, int sceneDraws) {
    if (gFx.processedThisFrame || !config().depthEffects || !ensureContext()) return;
    if (gFx.depthSnapshotFbo == fbo && sceneDraws <= gFx.depthSnapshotDraws) return;
    EGLint width = 0, height = 0;
    eglQuerySurface(eglGetCurrentDisplay(), eglGetCurrentSurface(EGL_DRAW), EGL_WIDTH, &width);
    eglQuerySurface(eglGetCurrentDisplay(), eglGetCurrentSurface(EGL_DRAW), EGL_HEIGHT, &height);
    if (width <= 0 || height <= 0) return;
    setRenderHooksBusy(true);
    SavedState saved{};
    saved.save();
    if (!gFx.surfaceKnown) readSurfaceFormat();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    GLenum colorFormat = 0, depthFormat = 0;
    targetFormats(fbo, colorFormat, depthFormat);
    bool before = gFx.depthCapturedThisFrame;
    gFx.depthCapturedThisFrame = false;
    if (depthFormat) captureDepth(fbo, 0, 0, width, height, depthFormat);
    if (gFx.depthCapturedThisFrame) {
        static int logs = 0;
        if (logs < 5) {
            logs++;
            LOGI("scene depth saved before a mid-frame depth clear on fbo %d (%d draws)", fbo, sceneDraws);
        }
        gFx.depthSnapshotFbo = fbo;
        gFx.depthSnapshotDraws = sceneDraws;
    } else {
        gFx.depthCapturedThisFrame = before;
    }
    saved.restore();
    setRenderHooksBusy(false);
}

void captureDepthNow() {
    if (gFx.processedThisFrame || !config().depthEffects || !ensureContext()) return;
    EGLint width = 0, height = 0;
    eglQuerySurface(eglGetCurrentDisplay(), eglGetCurrentSurface(EGL_DRAW), EGL_WIDTH, &width);
    eglQuerySurface(eglGetCurrentDisplay(), eglGetCurrentSurface(EGL_DRAW), EGL_HEIGHT, &height);
    if (width <= 0 || height <= 0) return;
    setRenderHooksBusy(true);
    SavedState saved{};
    saved.save();
    if (!gFx.surfaceKnown) readSurfaceFormat();
    GLenum colorFormat = 0, depthFormat = 0;
    targetFormats(0, colorFormat, depthFormat);
    captureDepth(0, 0, 0, width, height, depthFormat);
    if (gFx.depthCapturedThisFrame) gFx.depthFromInvalidate = true;
    saved.restore();
    setRenderHooksBusy(false);
}

}


extern "C" JNIEXPORT jboolean JNICALL
Java_top_niunaijun_blackbox_closecode_ShaderFxNative_toggle(JNIEnv *, jclass) {
    bool enabled = !fx::config().enabled.load();
    fx::config().enabled = enabled;
    LOGI("toggled %s", enabled ? "ON" : "OFF");
    return enabled;
}

extern "C" JNIEXPORT jstring JNICALL
Java_top_niunaijun_blackbox_closecode_ShaderFxNative_nextPreset(JNIEnv *env, jclass) {
    std::vector<std::string> presets = fx::listPresets();
    std::string current = fx::currentPreset();
    auto it = std::find(presets.begin(), presets.end(), current);
    std::string next = (it == presets.end() || it + 1 == presets.end()) ? presets.front() : *(it + 1);
    fx::setPreset(next);
    fx::config().enabled = true;
    LOGI("switching to preset '%s'", next.c_str());
    return env->NewStringUTF(next.c_str());
}

extern "C" JNIEXPORT jstring JNICALL
Java_top_niunaijun_blackbox_closecode_ShaderFxNative_currentPreset(JNIEnv *env, jclass) {
    return env->NewStringUTF(fx::currentPreset().c_str());
}

extern "C" JNIEXPORT jboolean JNICALL
Java_top_niunaijun_blackbox_closecode_ShaderFxNative_isEnabled(JNIEnv *, jclass) {
    return fx::config().enabled.load();
}

extern "C" JNIEXPORT jstring JNICALL
Java_top_niunaijun_blackbox_closecode_ShaderFxNative_stats(JNIEnv *env, jclass) {
    char buf[96];
    snprintf(buf, sizeof(buf), "%.1f;%.2f;%.2f;%d;%.1f", fx::config().lastFps.load(), fx::config().lastGpuMs.load(),
             fx::config().lastCpuMs.load(),
             fx::config().thermalGuard ? fx::config().thermalLevel.load() : 0, fx::config().batteryTemp.load());
    return env->NewStringUTF(buf);
}

extern "C" JNIEXPORT jstring JNICALL
Java_top_niunaijun_blackbox_closecode_ShaderFxNative_presets(JNIEnv *env, jclass) {
    std::string out;
    for (const auto &name : fx::listPresets()) out += name + "\n";
    return env->NewStringUTF(out.c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_closecode_ShaderFxNative_reload(JNIEnv *, jclass) {
    fx::config().forceReload = true;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_top_niunaijun_blackbox_closecode_ShaderFxNative_resetPreset(JNIEnv *env, jclass, jstring jname) {
    const char *name = env->GetStringUTFChars(jname, nullptr);
    bool found = false;
    for (const auto &p : kDefaultPresets) {
        if (strcmp(p.name, name) == 0) {
            fx::writeFile(fx::path(std::string(name) + ".frag"), p.source);
            found = true;
        }
    }
    env->ReleaseStringUTFChars(jname, name);
    fx::config().forceReload = true;
    return found;
}

extern "C" JNIEXPORT jstring JNICALL
Java_top_niunaijun_blackbox_closecode_ShaderFxNative_addonFrame(JNIEnv *env, jclass) {
    return env->NewStringUTF(fx::addonsSnapshot().c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_closecode_ShaderFxNative_addonMeterReset(JNIEnv *, jclass) {
    fx::addonsMeterReset();
}

extern "C" JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_closecode_ShaderFxNative_addonSelectMember(JNIEnv *, jclass, jint serverId) {
    fx::addonsSelectMember(serverId);
}

__attribute__((constructor)) static void shaderfx_init() {
    fx::installDefaults();
    fx::loadConfig();

    fx::config().safeMode = false;  // safe mode removed: hooks are controlled by the hook_* settings
    if (fx::config().safeMode) {
        LOGW("SAFE MODE: engine, render-target and texture hooks are not installed "
             "(see Download/ShaderFx/safe_mode)");
    } else {
        // Each hook group can be switched off on its own (config hook_*), e.g. on an emulator
        // where one of them is unstable, without falling back to full safe mode.
        if (fx::config().hookEgl) fx::installEglConfigHooks();
        if (fx::config().hookTextures) fx::installTextureHooks();
        fx::installRenderTargetHooks();     // also carries the texture-upload hooks
        fx::installTextureReplaceHooks();  // needs the render-target hooks above
        if (fx::config().hookDraws) fx::installRenderHooks();
        LOGI("hook groups: egl %d textures %d render_targets %d draws %d | texture replacement %d",
             (int) fx::config().hookEgl, (int) fx::config().hookTextures, (int) fx::config().hookRenderTargets,
             (int) fx::config().hookDraws, (int) fx::textureReplaceActive());
        fx::startUnityTweaks();
        fx::startDetectorHooks();  // game anti-cheat detector hooks
        fx::startWorldTweaks();  // draw limits; independent of the Unity engine tweaks
    }

    fx::hookFunction(fx::findSymbol("libEGL.so", "eglSwapBuffers"), (void *) fx::my_eglSwapBuffers,
                     (void **) &fx::orig_eglSwapBuffers, "eglSwapBuffers");
    fx::hookFunction(fx::findSymbol("libEGL.so", "eglSwapBuffersWithDamageKHR"),
                     (void *) fx::my_eglSwapBuffersWithDamageKHR,
                     (void **) &fx::orig_eglSwapBuffersWithDamageKHR, "eglSwapBuffersWithDamageKHR");
}

