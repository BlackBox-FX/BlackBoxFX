#pragma once


#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <string>


namespace fx {

using GLenumFx = unsigned int;  // GLenum, without pulling GL headers into every file

constexpr const char *kDir = "/sdcard/Download/ShaderFx";

struct ZoneFog {
    float rgb[3]{};
    float mode = 0, start = 0, end = 0, density = 0;
    double expires = 0;
    uintptr_t regionOwner = 0;  // identity only, never dereferenced on the render thread
};
struct ClipPlanes { float nearZ=0, farZ=0; };
// In GLES perspective projection, NDC z = a + b / eyeDistance.
// A rigid view transform preserves the proportional xyz parts of rows 2/3.
// Reject orthographic, oblique and reversed projections rather than guessing.
inline ClipPlanes perspectiveClip(const float *m) {
    double norm=0, dot=0;
    for (int i=0;i<12;i+=4) {
        norm+=double(m[i+3])*m[i+3];
        dot+=double(m[i+2])*m[i+3];
    }
    if (!(norm>0.9999 && norm<1.0001)) return {};
    const double a=dot/norm, b=m[14]-a*m[15];
    if (!(a>1.0 && a<1.2 && b<0)) return {};
    for (int i=0;i<12;i+=4)
        if (std::fabs(m[i+2]-a*m[i+3])>0.00001) return {};
    const double n=-b/(a+1), f=-b/(a-1);
    if (!(n>0.001 && n<10 && f>10 && f<100000 && f>n)) return {};
    return {float(n),float(f)};
}
struct SceneCamera {
    ClipPlanes clip{};
    double at=0;
};
inline SceneCamera sceneCamera;
inline std::mutex cameraLock;
ClipPlanes projectionForDepth(int fbo);
extern thread_local ZoneFog drawFog;
// The even haze over the solid scenery is for bright linear fog only.
inline bool hazeFor(const ZoneFog &f) { return f.mode == 1 && 0.299f * f.rgb[0] + 0.587f * f.rgb[1] + 0.114f * f.rgb[2] >= 0.5f; }
inline std::mutex zoneFogMutex;
inline ZoneFog zoneFog;
inline std::atomic<bool> zoneFogActive{false};

// Whose particles are drawn (HideFx.h), independent of the effects switch.
enum ParticleGroup { kParticlesYou, kParticlesOthers, kParticlesSpells, kParticlesOtherSpells, kParticlesMobSpells, kParticlesMounts, kParticlesScenery, kParticleGroups };

struct Config {
    std::atomic<bool> showParticles[kParticleGroups]{{true}, {true}, {true}, {true}, {true}, {true}, {true}};
    std::atomic<int> linkedPrograms{0}, linkedLayouts{0}, linkedParticles{0};
    std::atomic<int> particleSources{0}, particleMatches{0}, particleRejects{0};
    std::atomic<int> particleDraws{0}, particleApplied{0};
    std::atomic<int64_t> particlePreviewUntilMs{0};
    std::atomic<bool> particles{false}, particleFlow{true};
    std::atomic<float> particleStrength{0.8f};
    std::atomic<bool> zoneFogFix{true};
    std::atomic<bool> enabled{false};
    std::atomic<bool> mipmaps{true};
    // Post-process anti-aliasing on the 3D scene (works on any GPU, unlike MSAA).
    std::atomic<bool> enhancedSmaa{true};
    std::atomic<bool> fxaa{true};
    // Temporal anti-aliasing strength 0..1 (0 = off): blends with previous frames, clamped to
    // the current pixel's neighbourhood, to stop shimmering on fine detail and thin edges.
    std::atomic<float> temporalAa{0.0f};  // off by default: blurs the image while moving

    // HD texture replacement (Download/ShaderFx/textures). Applies next game launch.
    std::atomic<bool> textureReplace{true};
    std::atomic<bool> textureDump{false};
    std::atomic<int> textureBudgetMb{1024};
    std::atomic<bool> textureRtMips{true};    // mipmaps for textures the game renders into
    std::atomic<bool> textureAutoMips{true};  // mipmaps for uploaded textures that have none
    std::atomic<bool> textureBc7{true};       // use the BC7 .ktx replacements (else the PNGs)
    std::atomic<int> textureBc7Levels{0};     // most BC7 mip levels uploaded (0 = all)
    std::atomic<bool> textureBc7Mutable{false}; // upload BC7 levels with glCompressedTexImage2D

    // Individual hook groups, so a device that crashes with one of them can keep the rest
    // (safe mode turns all of them off). Apply next game launch.
    std::atomic<bool> hookEgl{true};            // 32-bit colour / MSAA window config
    std::atomic<bool> hookTextures{true};       // anisotropic + trilinear filtering
    std::atomic<bool> hookRenderTargets{true};  // 32-bit / MSAA scene render targets
    std::atomic<bool> spreadThreads{true};      // helper threads off the two fast cores (CoresFx.cpp)
    std::atomic<bool> gpuSkinning{true};        // characters bent into shape on the graphics chip (SkinningFx.cpp)
    std::atomic<bool> parallelOff{false};       // ParallelFx.cpp, read at the start
    std::atomic<bool> jobsOff{false};           // JobsFx.h
    std::atomic<bool> particlesOff{false};      // RestFx.h
    std::atomic<bool> batchOff{false};          // SkinningFx.cpp: characters bent one piece at a time again
    std::atomic<bool> directOff{false};         // PageFx.h: parts with the very same material drawn together
    std::atomic<bool> pagesOff{false};          // PageFx.h; the bits of the next one are all in use
    std::atomic<int> rewritesOff{0};            // parts of GameRewriteFx.h turned off (bits, -1 = all)
    std::atomic<bool> shaderTextLimit{true};     // little memory: the engine keeps less unpacked shader text (WorldFx.cpp)
    std::atomic<bool> hookDraws{true};          // HUD exclusion + depth capture
    std::atomic<bool> renderEvent{true};        // Unity calls us after the world camera (else: guess from UI shaders)
    std::atomic<bool> bloom{false};
    std::atomic<float> bloomThreshold{0.72f};
    std::atomic<float> bloomRadius{1.0f};
    std::atomic<float> lutStrength{1.0f};
    std::atomic<bool> hudExclude{true};
    std::atomic<bool> depthEffects{true};
    std::atomic<float> cameraNear{0.3f};
    std::atomic<float> cameraFar{500.0f};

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

    // World draw limits (WorldFx): entities/NPCs drawn at once, players drawn, draw distance scale.
    std::atomic<bool> worldTweaks{true};
    std::atomic<int> worldMobDraw{300};      // game: 6..25 by quality
    std::atomic<int> worldPlayerDraw{200};
    std::atomic<float> worldDrawMult{3.0f};  // game: 0.5..1.5 by quality
    std::atomic<bool> worldMaxDistance{true};
    std::atomic<float> worldEntityDistance{80.0f};  // metres; game: 45 (server sends ~420)
    std::atomic<float> worldTerrainDistance{600.0f};  // metres; game: max 200

    // Addons (AddonsFx in WorldFx.cpp + ShaderFxAddons.java): live on/off from the Addons tab.
    std::atomic<bool> addonNameplates{true};
    std::atomic<bool> addonPlatesPlayers{true};   // other players' plates
    std::atomic<bool> addonPlatesNpcs{false};     // friendly NPCs (shopkeepers, quest givers)
    std::atomic<bool> addonHideGameNames{true};   // hide the game's own name label where a plate replaces it
    std::atomic<float> addonPlateDistance{40.0f}; // metres
    std::atomic<bool> addonMeter{true};
    std::atomic<bool> addonParty{true};        // party frames (healing): you + party members, HoTs / debuffs
    std::atomic<bool> addonPartySolo{true};    // show your own frame when you're not in a party
    std::atomic<bool> addonPlatesMine{false};  // player nameplates: only effects your own skills apply
    std::atomic<bool> addonPlatesMineEnemies{false};  // enemy nameplates: only effects your own skills apply
    std::atomic<bool> addonPartyMine{false};   // party frames: only effects your own skills apply
    std::atomic<bool> addonHideGameParty{false};  // hide the game's own party list
    std::atomic<bool> addonMeterHeal{false};   // damage meter shows healing done instead of damage
    std::atomic<float> worldZoomOut{1.6667f};  // camera max zoom-out x this (game 4.2 -> 7)
    std::atomic<bool> addonRaid{false};        // raid mode: every player around you, as a grid
    std::atomic<float> addonRaidRange{60.0f};  // metres
    std::atomic<bool> addonThread{true};  // the overlays are worked out on our own thread; 0 = on the game's (to compare)
    std::atomic<bool> skipRepeats{true};   // leave out work the game does again with the same result
    std::atomic<bool> aggroPlates{true}, aggroParty{false}, addonAggro{true};        // threat colours on the party / raid frames
    std::atomic<bool> addonTimer{false};       // the timers panel (drawn in Java; needs to know you're in the world)
    std::atomic<bool> addonTimerBoss{false};   // start a boss's timer when you see it die (WorldFx watchBossDeaths)

    std::atomic<bool> thermalGuard{false};  // heat guard removed (always off)
    std::atomic<float> thermalLimit{43.0f};
    std::atomic<int> thermalLevel{0};
    std::atomic<float> batteryTemp{NAN};

    std::atomic<int> generation{0};
    std::atomic<bool> forceReload{false}, reloadSettings{false};

    std::atomic<float> lastFps{0};

    std::mutex lock;
    std::string preset = "clarity";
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

void startParallelDrawing();  // ParallelFx.cpp
bool parallelDrawing();
void installEglConfigHooks();
void installTextureHooks();
void installRenderHooks();
void installRenderTargetHooks();

// Texture replacement (TextureReplace.cpp). The two upload entry points below are called from
// RenderTargetFx's glTexStorage2D / glTexImage2D hooks; they return true when they handled
// the call themselves (the caller must then not call the original).
void installTextureReplaceHooks();
bool textureReplaceActive();
bool texturesReplaced();  // at least one texture is a bigger one from textures/replace
void texReplaceMaterialize(unsigned int texture);
bool texReplaceIsReplaced(unsigned int texture);
void texReplaceAfterTexImage2D(GLenumFx target, int level, int internal, int w, int h, const void *data, bool screenSized);
void texReplaceOnAttach(unsigned int fbo, unsigned int texture, int w, int h);
void texReplaceFlushMips();
void texReplaceOnFramebufferLeave(unsigned int fbo);
bool texReplaceTexStorage2D(GLenumFx target, int levels, GLenumFx internal, int w, int h,
                            void (*orig)(GLenumFx, int, GLenumFx, int, int));
bool texReplaceTexImage2D(GLenumFx target, int level, int internal, int w, int h, int border,
                          GLenumFx format, GLenumFx type, const void *data,
                          void (*orig)(GLenumFx, int, int, int, int, int, GLenumFx, GLenumFx, const void *));
bool repairFramebuffer(int fbo);
void startUnityTweaks();
bool unityScriptsRunning();
void startDetectorHooks();
void startSkinningFix();  // SkinningFx.cpp
void skinningTick();      // game thread: follows "batch" in rewrites_off while playing
void startCoreSpread();   // CoresFx.cpp
void coresGameThread();   // called from the game thread / the drawing thread
void coresDrawThread();
void startBigFileFix();  // 32-bit: files over 2 GB (BigFileFx.cpp)
void startWorldTweaks();
void worldTick();  // called once per game frame from CController.Update (WorldFx hooks it)
int addonsVersion();  // another number whenever addonsSnapshot has something new
std::string addonsSnapshot();  // nameplates + damage meter, for the Java overlay (see WorldFx.cpp)
void addonsMeterReset();
void addonsSelectMember(int serverId);  // party frame tapped: select that member (game thread, checked)
void addonsChatFlags(const std::string &list);  // names to flag in chat rolls: "key\tLABEL" lines
void addonsRollWatch(const std::string &spec);  // roll check: "B boss ids\nH haste effect ids"

void runEffectBeforeUi(int fbo, int x, int y, int width, int height);
void captureDepthNow();
constexpr int kEventWorldDone = 0, kEventOpaqueDone = 1;
void onWorldCameraEvent(int eventId);  // render thread, from Unity's command buffers
bool runEarlyHaze(int fbo, int x, int y, int width, int height);
// Zone fog correction is not one of the effects: it works with them switched off.
bool earlyHazeWorking();
bool frameUsedRenderEvent();

bool depthTrackingActive();
bool effectAlreadyProcessed();
void renderHooksEndFrame();
void installJoined(uintptr_t unity);
void noteBuffersDeleted(int count, const unsigned *buffers);  // for JoinFx.h, from whoever holds the hook
void noteBufferWritten(unsigned target);
bool dietSeesBuffers();
int drawsSinceDepthClear(int fbo);
void captureDepthBeforeClear(int fbo, int sceneDraws);

bool renderHooksBusy();
// The buffer bound to GL_PIXEL_UNPACK_BUFFER. Tracked, because BlueStacks logs an error for every query.
int unpackBufferBinding();
// Blending and the on/off switches as the game last set them on this thread (tracked; the driver is asked only
// when they aren't known).
struct GameState {
    enum { kBlend, kDepth, kScissor, kStencil, kCull, kAlphaToCoverage, kSampleCoverage, kRasterDiscard, kCaps };
    bool on[kCaps];
    int blendSrcRgb, blendDstRgb, blendSrcA, blendDstA, blendEqRgb, blendEqA;
};
GameState gameState();
// Goes up whenever a 2D texture gets new storage. Always 0 when that can't be seen (hooks off).
unsigned textureStorageGeneration();
// Goes up whenever a render target may have got other contents: new storage, another attachment, a deleted
// framebuffer. Always 0 when that can't be seen (hooks off).
unsigned renderTargetGeneration();

// Smaller sizes for textures that come without them (MipFx.cpp); called by whoever holds the hook.
void *rtOrigTexStorage2D();  // null: storage calls are not seen
void installMips(bool storageSeen);
int mipsStorage(unsigned target, int levels, unsigned internal, int w, int h, bool screenSized);
void mipsUploaded(unsigned target, int level, int x, int y, int w, int h, int size, const void *data);
void mipsCopied(unsigned to, unsigned target, int level, int w, int h);
void mipsDeleted(int n, const unsigned *textures);
void mipsAttached(unsigned texture);
bool mipsKeep(unsigned texture);
void mipsFlush();
// The full size of a texture into a new buffer, as RGBA. False: it can't be read.
bool readTexture(unsigned texture, int w, int h, bool srgb, unsigned &buffer);

bool lowMemoryDevice();       // under 4 GB (TextureDiet.cpp)
bool dietSeesUploads();       // compressed uploads and deletions are passed on from there
bool dietSeesCopies();
void installTextureDiet();
void dietStorage(unsigned target, int &levels, unsigned format, int &w, int &h);
void setRenderHooksBusy(bool busy);

// Performance page (Perf.cpp): what each addon and graphics setting costs, measured while the page is open.
enum PerfPart { kPerfLook, kPerfEdges, kPerfTaa, kPerfBloom, kPerfDepth, kPerfFog, kPerfParticles, kPerfTextures, kPerfWorld,
                kPerfPlates, kPerfMeter, kPerfParty, kPerfTimer, kPerfAggro, kPerfShared, kPerfParts };
extern std::atomic<bool> gPerfOn;
enum PerfKind { kPerfCpu, kPerfDrawing, kPerfGpu };  // plain work, work on the drawing thread, work for the GPU too
struct PerfScope {  // this thread works on `part` until the end of the block
    bool on = false, gpu = false, beforeDrawing = false;
    int before = -1, beforeGpu = -1;
    explicit PerfScope(int part, PerfKind kind = kPerfCpu) { if (gPerfOn.load(std::memory_order_relaxed)) enter(part, kind); }
    ~PerfScope() { if (on) leave(); }
    PerfScope(const PerfScope &) = delete;
    void enter(int part, PerfKind kind);
    void leave();
};
bool perfTimesThisParticle();      // a particle draw: true if this one is picked for measuring its GPU time
constexpr int kPerfRepeats = 8;    // ... by drawing it this often, without a trace on the picture
void perfGameTick();
void perfFrameEnd();
std::string perfSnapshot();

}
