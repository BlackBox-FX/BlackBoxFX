// ShaderFx core: client-side post-processing for OpenGL ES games running inside BlackBox.
//
// Each frame (on Unity's render thread) the finished 3D scene is captured from the window
// framebuffer - right before the HUD is drawn when HUD exclusion works, otherwise at
// eglSwapBuffers - and drawn back through the selected preset shader, with bloom, scene
// depth and an optional colour LUT available to it. Only what is displayed changes; the
// game's memory, logic and network traffic are untouched.
//
// Shaders and settings live in /sdcard/Download/ShaderFx and are hot-reloaded.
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

constexpr int kReloadCheckInterval = 30;     // frames between file change checks
constexpr int kMaxConsecutiveFailures = 30;  // failed captures before giving up on a context
constexpr double kStatsIntervalSec = 5.0;
constexpr int kBloomLevels = 6;
constexpr int kTimerQueries = 4;

enum TextureUnit { kUnitScene = 0, kUnitBloom = 1, kUnitDepth = 2, kUnitLut = 3, kUnitAo = 4, kUnitSky = 5, kUnitCount = 6 };
// GPU timing stages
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

// Prepended to preset files that do not declare their own #version.
// Colour maths runs at half precision (twice as fast on Adreno); screen coordinates and depth
// stay at full precision.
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

// Bloom chain: soft-threshold prefilter + 4-tap downsample, then 9-tap tent upsample.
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


// Ambient occlusion at half resolution: 8 depth samples on a rotated spiral.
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
    float radius = uRadius / max(dist, 0.5);
    vec2 aspect = vec2(uResolution.y / uResolution.x, 1.0);
    float occlusion = 0.0;
    for (int i = 0; i < 8; i++) {
        float a = (float(i) + noise) * 0.7853982;
        float r = radius * (0.35 + 0.65 * fract(float(i) * 0.618 + noise));
        float diff = dist - lin(vUv + vec2(cos(a), sin(a)) * r * aspect);
        occlusion += clamp(diff / uThickness, 0.0, 1.0) * (1.0 - smoothstep(uThickness, uThickness * 6.0, diff));
    }
    fragColor = vec4(vec3(1.0 - occlusion / 8.0), 1.0);
}
)";
// Sky colour memory (1x1): averages the sky pixels (empty depth) found at 16 points in the upper
// part of the screen and blends them into the previous value, so the haze colour follows the
// time of day but doesn't change when the camera looks away from the sky.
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
    if (count < 0.5) { fragColor = previous; return; }  // no sky visible: keep the memory
    vec3 current = sum / count;
    // First sighting: take it directly; afterwards ease towards it.
    float rate = previous.a > 0.5 ? uRate * clamp(count / 4.0, 0.25, 1.0) : 1.0;
    fragColor = vec4(mix(previous.rgb, current, rate), 1.0);
}
)";
// ---------------------------------------------------------------- per-context state

struct Target {
    GLuint texture = 0;
    GLuint fbo = 0;
    GLint width = 0, height = 0;
};

struct FxState {
    EGLContext context = EGL_NO_CONTEXT;
    bool failed = false;

    // surface format
    bool surfaceKnown = false;
    EGLint surfRed = 0, surfAlpha = 0, surfDepth = 0, surfStencil = 0, surfSamples = 0;

    // geometry + programs
    GLuint vao = 0, vbo = 0;
    GLuint program = 0;
    GLint uTex = -1, uTexel = -1, uResolution = -1, uTime = -1, uBloom = -1, uDepth = -1,
          uDepthValid = -1, uNear = -1, uFar = -1, uLut = -1, uLutSize = -1, uLutStrength = -1, uAO = -1;
    GLuint bloomPrefilter = 0, bloomDown = 0, bloomUp = 0;
    // cached uniform locations of the internal passes
    GLint preSrc = -1, preTexel = -1, preThreshold = -1, downSrc = -1, downTexel = -1,
          upSrc = -1, upTexel = -1, upRadius = -1;
    GLuint aoProgram = 0;
    GLint aoDepth = -1, aoResolution = -1, aoNear = -1, aoFar = -1, aoRadius = -1, aoThickness = -1;
    Target ao;
    Target sky[2];                    // ping-pong sky colour memory
    int skyIndex = 0;
    GLuint skyProgram = 0;
    GLint skyScene = -1, skyDepth = -1, skyPrevious = -1, skyRate = -1, uSky = -1;
    // AO settings read from the current preset's constants
    float presetAo = 0, presetAoRadius = 0.6f, presetAoThickness = 0.35f;

    // capture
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

    // LUT
    GLuint lut = 0;
    float lutSize = 0;
    std::string loadedLut;
    long loadedLutMtime = -2;

    // per frame
    bool processedThisFrame = false;
    bool depthCapturedThisFrame = false;
    bool depthFromInvalidate = false;  // captured right before Unity discarded the depth buffer
    int consecutiveFailures = 0;

    // hot reload
    int loadedGeneration = -1;
    std::string loadedPreset;
    long loadedPresetMtime = -2;
    long configMtime = -2;
    int framesSinceCheck = 0;

    // stats
    double startTime = 0, statsStart = 0, statsFxTime = 0;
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

thread_local FxState gFx;
thread_local bool gInSwap = false;

EGLBoolean (*orig_eglSwapBuffers)(EGLDisplay, EGLSurface) = nullptr;
EGLBoolean (*orig_eglSwapBuffersWithDamageKHR)(EGLDisplay, EGLSurface, EGLint *, EGLint) = nullptr;

PFNGLGENQUERIESEXTPROC pGenQueries = nullptr;
PFNGLBEGINQUERYEXTPROC pBeginQuery = nullptr;
PFNGLENDQUERYEXTPROC pEndQuery = nullptr;
PFNGLGETQUERYOBJECTUIVEXTPROC pGetQueryUiv = nullptr;
PFNGLGETQUERYOBJECTUI64VEXTPROC pGetQueryUi64v = nullptr;

// ---------------------------------------------------------------- GL helpers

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

// ---------------------------------------------------------------- saved GL state

// Everything this pass touches is saved and restored, so the game's renderer never sees a
// difference - important because the pass can run in the middle of a frame (before the HUD).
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

        // Neutral state for our passes.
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

// ---------------------------------------------------------------- presets / LUT / config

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

// The AO pass runs only when the preset uses it (AO > 0 and samples uAO).
void readPresetAoSettings(const std::string &source) {
    std::map<std::string, float> v = parseConstFloats(source);
    bool usesAo = source.find("uAO") != std::string::npos;
    gFx.presetAo = usesAo && v.count("AO") ? v["AO"] : 0.0f;
    if (v.count("AO_RADIUS")) gFx.presetAoRadius = v["AO_RADIUS"];
    if (v.count("AO_THICKNESS")) gFx.presetAoThickness = std::max(0.01f, v["AO_THICKNESS"]);
}

// Loads (or reloads) the selected preset. On error the previous program stays active.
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

// Parses an Adobe/Resolve .cube 3D LUT into a GL_TEXTURE_3D.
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

// Must be called with neutral GL state (inside SavedState save/restore).
void checkForChanges() {
    bool forced = config().forceReload.exchange(false);
    if (!forced && ++gFx.framesSinceCheck < kReloadCheckInterval && gFx.loadedGeneration >= 0) return;
    gFx.framesSinceCheck = 0;
    if (forced) {
        gFx.configMtime = -2;         // re-read config.txt
        gFx.loadedPresetMtime = -2;   // and recompile the preset
        gFx.loadedLutMtime = -2;
    }

    long configMtime = mtimeOf(path("config.txt"));
    if (configMtime != gFx.configMtime) {
        gFx.configMtime = configMtime;
        loadConfig();
    }
    std::string preset = currentPreset();
    int generation = config().generation.load();
    if (generation != gFx.loadedGeneration || preset != gFx.loadedPreset ||
        mtimeOf(path(preset + ".frag")) != gFx.loadedPresetMtime) {
        loadPreset(preset);
    }
    std::string lut = currentLut();
    if (lut != gFx.loadedLut || (!lut.empty() && mtimeOf(path(lut)) != gFx.loadedLutMtime)) {
        loadLut(lut);
    }
    gFx.loadedGeneration = generation;
}

// ---------------------------------------------------------------- resources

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
    // One oversized triangle covering the whole screen.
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
    // Cache uniform locations once instead of looking them up by name every frame.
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
        // Half float so slow blending doesn't stall on 8-bit rounding (RGBA8 if unsupported).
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

// Pixel transfer format/type for the sized internal formats we may need to mirror.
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

// Internal format of an attachment of the framebuffer bound to GL_READ_FRAMEBUFFER.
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
        glActiveTexture(GL_TEXTURE0);  // unit 0's binding is restored by SavedState
        glBindTexture(GL_TEXTURE_2D, name);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, level, GL_TEXTURE_INTERNAL_FORMAT, &format);
        if (glGetError() == GL_NO_ERROR) info.internal = format;
    }
    while (glGetError() != GL_NO_ERROR) {}
    return info;
}

// Formats to mirror the colour and depth of framebuffer `fbo` (must be bound for reading).
// Blits from a multisampled source need an exact format match.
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

// (Re)allocates the scene capture texture in the given format.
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
        gFx.depthBroken = false;  // a new source format gets a fresh try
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

// ---------------------------------------------------------------- passes

void drawFullscreen() {
    glBindVertexArray(gFx.vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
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
    // Upsample back up, accumulating each level into the next larger one.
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

// Updates the sky colour memory from this frame (only where the depth shows open sky).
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
    glUniform1f(gFx.skyRate, 0.05f);
    drawFullscreen();
    gFx.skyIndex = 1 - gFx.skyIndex;
}

// Ambient occlusion into a half-resolution R8 target. Returns false when skipped.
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
    glUniform1f(gFx.aoNear, config().cameraNear.load());
    glUniform1f(gFx.aoFar, config().cameraFar.load());
    glUniform1f(gFx.aoRadius, gFx.presetAoRadius);
    glUniform1f(gFx.aoThickness, gFx.presetAoThickness);
    drawFullscreen();
    return true;
}

// Copies the depth buffer of framebuffer `fbo` (region x,y,w,h) into our depth texture while
// it still holds the scene. Later captures in a frame overwrite earlier ones.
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

// Per-stage GPU timing with EXT_disjoint_timer_query. A ring of kTimerQueries frames, each
// with one query per stage; results are collected a few frames later without stalling.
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
    if (gFx.slotBusy[gFx.timerIndex]) return;  // results still in flight: skip timing this frame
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

// The whole effect on framebuffer `fbo` (0 = window), region rx,ry,width,height: capture the
// scene (+depth), bloom, mipmaps, then the preset pass written back into the same region.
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
        // Our scene MSAA made Unity's framebuffer unusable; it is single-sample again now.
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

    // Before the HUD the window depth is intact. At swap it may already be discarded, in which
    // case the copy taken just before the discard is used.
    if (beforeUi || !gFx.depthFromInvalidate) captureDepth(fbo, rx, ry, width, height, depthFormat);
    bool depthValid = gFx.depthCapturedThisFrame && !gFx.depthBroken;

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

    // Final pass, back into the region the scene came from.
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
    glUniform1f(gFx.uNear, config().cameraNear.load());
    glUniform1f(gFx.uFar, config().cameraFar.load());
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

// Heat guard: steps the frame rate (and AO) down as the battery warms, back up as it cools.
// Level 1 at thermal_limit, level 2 at +2C; stepping back down needs ~1.5C of cooling.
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
        c.generation++;  // makes UnityFx re-apply the frame rate
        LOGW("heat guard: battery %.1fC -> level %d (%s)", temp, next,
             next == 0 ? "full settings" : next == 1 ? "45 fps" : "30 fps, AO off");
    }
}

std::atomic<bool> gLaunchHealthy{false};

// ~20 s of rendering = a healthy launch: clear the launch guard's pending marker.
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
            LOGI("stats: %.1f fps | effect %s '%s' | cpu %.2f ms gpu %.2f ms (%s) | before-HUD %d%% depth %d%% "
                 "| lut %s | battery %.1fC heat level %d",
                 gFx.statsFrames / elapsed, config().enabled ? "ON" : "OFF", gFx.loadedPreset.c_str(),
                 gFx.statsFxTime * 1000.0 / n,
                 gFx.gpuTimeSamples ? gFx.gpuTimeSum / gFx.gpuTimeSamples : -1.0, stages,
                 gFx.statsUiSplits * 100 / n, gFx.statsDepthFrames * 100 / n,
                 gFx.lut ? gFx.loadedLut.c_str() : "none", config().batteryTemp.load(), config().thermalLevel.load());
        }
        gFx.statsStart = now;
        gFx.statsFrames = gFx.statsUiSplits = gFx.statsDepthFrames = 0;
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
}

void onSwap() {
    if (!isUnityThread()) return;
    EGLint width = 0, height = 0;
    eglQuerySurface(eglGetCurrentDisplay(), eglGetCurrentSurface(EGL_DRAW), EGL_WIDTH, &width);
    eglQuerySurface(eglGetCurrentDisplay(), eglGetCurrentSurface(EGL_DRAW), EGL_HEIGHT, &height);
    processFrame(false, 0, 0, 0, width, height);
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
    // The effect redraws the whole frame, so report full-surface damage.
    EGLBoolean result = orig_eglSwapBuffersWithDamageKHR(display, surface, nullptr, 0);
    gInSwap = false;
    return result;
}

}  // namespace

void runEffectBeforeUi(int fbo, int x, int y, int width, int height) {
    processFrame(true, fbo, x, y, width, height);
}

// The window's depth is about to be discarded: keep a copy for the swap-time pass.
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

}  // namespace fx

// ---------------------------------------------------------------- JNI (in-game gestures)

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

// "fps;gpuMs;cpuMs" from the most recent 5-second stats window (gpu -1 = unknown).
extern "C" JNIEXPORT jstring JNICALL
Java_top_niunaijun_blackbox_closecode_ShaderFxNative_stats(JNIEnv *env, jclass) {
    char buf[96];
    snprintf(buf, sizeof(buf), "%.1f;%.2f;%.2f;%d;%.1f", fx::config().lastFps.load(), fx::config().lastGpuMs.load(),
             fx::config().lastCpuMs.load(),
             fx::config().thermalGuard ? fx::config().thermalLevel.load() : 0, fx::config().batteryTemp.load());
    return env->NewStringUTF(buf);
}

// Newline-separated preset names found in the ShaderFx folder.
extern "C" JNIEXPORT jstring JNICALL
Java_top_niunaijun_blackbox_closecode_ShaderFxNative_presets(JNIEnv *env, jclass) {
    std::string out;
    for (const auto &name : fx::listPresets()) out += name + "\n";
    return env->NewStringUTF(out.c_str());
}

// Re-reads config.txt and the current preset/LUT on the next frame.
extern "C" JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_closecode_ShaderFxNative_reload(JNIEnv *, jclass) {
    fx::config().forceReload = true;
}

// Restores a bundled preset file to its default. Returns false for non-bundled names.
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

__attribute__((constructor)) static void shaderfx_init() {
    fx::installDefaults();
    fx::loadConfig();

    // Safe mode (after repeated early exits, e.g. a game update that disagrees with a hook):
    // only the swap-time shader pass below is installed.
    fx::config().safeMode = fx::mtimeOf(fx::path("safe_mode")) >= 0;
    if (fx::config().safeMode) {
        LOGW("SAFE MODE: engine, render-target and texture hooks are not installed "
             "(see Download/ShaderFx/safe_mode)");
    } else {
        fx::installEglConfigHooks();   // 1 + 3: 32-bit colour, MSAA
        fx::installTextureHooks();     // 2: anisotropic/trilinear filtering
        fx::installRenderTargetHooks(); // 1 + 3 for Unity's scene render target
        fx::installRenderHooks();      // 5 + 8: depth capture, HUD exclusion
        fx::startUnityTweaks();        // 4: Unity quality settings
    }

    fx::hookFunction(fx::findSymbol("libEGL.so", "eglSwapBuffers"), (void *) fx::my_eglSwapBuffers,
                     (void **) &fx::orig_eglSwapBuffers, "eglSwapBuffers");
    fx::hookFunction(fx::findSymbol("libEGL.so", "eglSwapBuffersWithDamageKHR"),
                     (void *) fx::my_eglSwapBuffersWithDamageKHR,
                     (void **) &fx::orig_eglSwapBuffersWithDamageKHR, "eglSwapBuffersWithDamageKHR");
}
