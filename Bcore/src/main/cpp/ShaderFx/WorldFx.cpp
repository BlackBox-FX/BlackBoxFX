// World draw distance / entity draw limits (Celtic Heroes).
//
// The server streams NPCs, mobs and players to the client (an "interest list"); the client then
// draws only the nearest GameQuality.MobDrawCount creatures (6..25 by quality) and a limited number
// of players (CGame.m_maxNearbyPCs), within GameSettings' draw distance x DrawDistanceMultiplier.
// In towns with more than 25 NPCs that cap makes them pop in and out as you walk.
//
// This module raises those limits through the game's own objects: it sets the game's limit values
// and lets the game apply them itself (CGame.setDrawDistance), from the game's main thread
// (CController.Update, a large method that is safe to hook). Only that one method is hooked.
//
// world_dump.txt (written once) maps the classes involved for diagnosis.
// Config: world_tweaks (on/off), world_mob_draw, world_player_draw, world_draw_mult, world_max_distance.

#include "Common.h"

#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "xdl.h"

namespace fx {
namespace {

struct Api {
    void *(*domain_get)() = nullptr;
    void *(*thread_attach)(void *) = nullptr;
    const void **(*domain_get_assemblies)(const void *, size_t *) = nullptr;
    const void *(*assembly_get_image)(const void *) = nullptr;
    const char *(*image_get_name)(const void *) = nullptr;
    size_t (*image_get_class_count)(const void *) = nullptr;
    void *(*image_get_class)(const void *, size_t) = nullptr;
    const char *(*class_get_name)(void *) = nullptr;
    const char *(*class_get_namespace)(void *) = nullptr;
    void *(*class_get_parent)(void *) = nullptr;
    const void *(*class_get_methods)(void *, void **) = nullptr;
    void *(*class_get_fields)(void *, void **) = nullptr;
    const char *(*method_get_name)(const void *) = nullptr;
    uint32_t (*method_get_param_count)(const void *) = nullptr;
    const void *(*method_get_param)(const void *, uint32_t) = nullptr;
    const void *(*method_get_return_type)(const void *) = nullptr;
    uint32_t (*method_get_flags)(const void *, uint32_t *) = nullptr;
    const char *(*field_get_name)(void *) = nullptr;
    const void *(*field_get_type)(void *) = nullptr;
    int (*field_get_flags)(void *) = nullptr;
    size_t (*field_get_offset)(void *) = nullptr;
    void (*field_static_get_value)(void *, void *) = nullptr;
    char *(*type_get_name)(const void *) = nullptr;
    void (*free)(void *) = nullptr;
    void *(*runtime_invoke)(const void *, void *, void **, void **) = nullptr;
    void *(*object_unbox)(void *) = nullptr;
};
Api gA;
constexpr uint32_t kMethodStatic = 0x10;
constexpr int kFieldStatic = 0x10;
constexpr int kFieldLiteral = 0x40;

template<typename T>
bool load(void *h, const char *name, T &out) {
    void *p = xdl_sym(h, name, nullptr);
    if (!p) p = xdl_dsym(h, name, nullptr);
    out = reinterpret_cast<T>(p);
    return p != nullptr;
}

bool loadApi(void *h) {
    bool ok = true;
    ok &= load(h, "il2cpp_domain_get", gA.domain_get);
    ok &= load(h, "il2cpp_thread_attach", gA.thread_attach);
    ok &= load(h, "il2cpp_domain_get_assemblies", gA.domain_get_assemblies);
    ok &= load(h, "il2cpp_assembly_get_image", gA.assembly_get_image);
    ok &= load(h, "il2cpp_image_get_name", gA.image_get_name);
    ok &= load(h, "il2cpp_image_get_class_count", gA.image_get_class_count);
    ok &= load(h, "il2cpp_image_get_class", gA.image_get_class);
    ok &= load(h, "il2cpp_class_get_name", gA.class_get_name);
    ok &= load(h, "il2cpp_class_get_namespace", gA.class_get_namespace);
    ok &= load(h, "il2cpp_class_get_parent", gA.class_get_parent);
    ok &= load(h, "il2cpp_class_get_methods", gA.class_get_methods);
    ok &= load(h, "il2cpp_class_get_fields", gA.class_get_fields);
    ok &= load(h, "il2cpp_method_get_name", gA.method_get_name);
    ok &= load(h, "il2cpp_method_get_param_count", gA.method_get_param_count);
    ok &= load(h, "il2cpp_method_get_param", gA.method_get_param);
    ok &= load(h, "il2cpp_method_get_return_type", gA.method_get_return_type);
    ok &= load(h, "il2cpp_method_get_flags", gA.method_get_flags);
    ok &= load(h, "il2cpp_field_get_name", gA.field_get_name);
    ok &= load(h, "il2cpp_field_get_type", gA.field_get_type);
    ok &= load(h, "il2cpp_field_get_flags", gA.field_get_flags);
    ok &= load(h, "il2cpp_field_get_offset", gA.field_get_offset);
    ok &= load(h, "il2cpp_field_static_get_value", gA.field_static_get_value);
    ok &= load(h, "il2cpp_type_get_name", gA.type_get_name);
    load(h, "il2cpp_free", gA.free);
    ok &= load(h, "il2cpp_runtime_invoke", gA.runtime_invoke);
    ok &= load(h, "il2cpp_object_unbox", gA.object_unbox);
    return ok;
}

std::string typeName(const void *t) {
    if (!t) return "?";
    char *n = gA.type_get_name(t);
    if (!n) return "?";
    std::string s(n);
    if (gA.free) gA.free(n);
    return s;
}

std::string className(void *k) {
    const char *ns = gA.class_get_namespace(k);
    std::string n = gA.class_get_name(k);
    return (ns && *ns) ? std::string(ns) + "." + n : n;
}

void describe(void *k, std::string &out) {
    out += "class " + className(k);
    if (void *p = gA.class_get_parent(k)) out += " : " + className(p);
    out += "\n";
    void *it = nullptr;
    while (void *f = gA.class_get_fields(k, &it)) {
        int fl = gA.field_get_flags(f);
        char buf[48];
        if (fl & kFieldLiteral) snprintf(buf, sizeof(buf), "  const        ");
        else if (fl & kFieldStatic) snprintf(buf, sizeof(buf), "  static       ");
        else snprintf(buf, sizeof(buf), "  field 0x%04zx ", gA.field_get_offset(f));
        out += buf + typeName(gA.field_get_type(f)) + " " + gA.field_get_name(f) + "\n";
    }
    it = nullptr;
    while (const void *m = gA.class_get_methods(k, &it)) {
        uint32_t ifl = 0;
        bool st = gA.method_get_flags(m, &ifl) & kMethodStatic;
        out += std::string("  method ") + (st ? "static " : "") + typeName(gA.method_get_return_type(m)) + " " +
               gA.method_get_name(m) + "(";
        for (uint32_t i = 0, n = gA.method_get_param_count(m); i < n; i++) {
            if (i) out += ", ";
            out += typeName(gA.method_get_param(m, i));
        }
        out += ")\n";
    }
    out += "\n";
}

const void *gGame = nullptr;  // Assembly-CSharp image

void *findClass(const char *name) {
    size_t n = gA.image_get_class_count(gGame);
    for (size_t i = 0; i < n; i++) {
        void *k = gA.image_get_class(gGame, i);
        if (k && strcmp(gA.class_get_name(k), name) == 0) return k;
    }
    return nullptr;
}

const void *findMethod(void *k, const char *name, int params) {
    for (void *c = k; c; c = gA.class_get_parent(c)) {
        void *it = nullptr;
        while (const void *m = gA.class_get_methods(c, &it)) {
            if (strcmp(gA.method_get_name(m), name) == 0 && (params < 0 || (int) gA.method_get_param_count(m) == params))
                return m;
        }
    }
    return nullptr;
}

void *findField(void *k, const char *name) {
    for (void *c = k; c; c = gA.class_get_parent(c)) {
        void *it = nullptr;
        while (void *f = gA.class_get_fields(c, &it)) {
            if (strcmp(gA.field_get_name(f), name) == 0) return f;
        }
    }
    return nullptr;
}

// Diagnostic map of the classes involved + every static field anywhere that holds one of them.
void writeDump() {
    if (!config().debugFiles || mtimeOf(path("world_dump.txt")) >= 0) return;
    static const char *kClasses[] = {"GameQuality", "GameSettings", "CGame", "CController", "CRendererQuadTreeNode",
                                     "CQuadTreeNode", "CQuadTreeObject", "CompanionDrawDistanceComponent",
                                     "CBasicNPC", "CBasicPC",
                                     "AtmosphericManager"};
    std::string out = "# ShaderFx world map (WorldFx)\n\n";
    for (const char *c : kClasses) {
        if (void *k = findClass(c)) describe(k, out);
        else out += std::string("# ") + c + " not found\n\n";
    }
    out += "# static fields holding GameQuality / GameSettings / CGame / CController\n";
    size_t n = gA.image_get_class_count(gGame);
    for (size_t i = 0; i < n; i++) {
        void *k = gA.image_get_class(gGame, i);
        if (!k) continue;
        void *it = nullptr;
        while (void *f = gA.field_get_name ? gA.class_get_fields(k, &it) : nullptr) {
            if (!(gA.field_get_flags(f) & kFieldStatic) || (gA.field_get_flags(f) & kFieldLiteral)) continue;
            std::string t = typeName(gA.field_get_type(f));
            if (t == "GameQuality" || t == "GameSettings" || t == "CGame" || t == "CController")
                out += "  " + className(k) + "." + gA.field_get_name(f) + " : " + t + "\n";
        }
    }
    out += "\n# methods anywhere mentioning draw/detail distance or mob draw count\n";
    for (size_t i = 0; i < n; i++) {
        void *k = gA.image_get_class(gGame, i);
        if (!k) continue;
        void *it = nullptr;
        while (const void *m = gA.class_get_methods(k, &it)) {
            std::string mn = gA.method_get_name(m), lm = mn;
            for (char &ch : lm) ch = (char) tolower((unsigned char) ch);
            if (lm.find("drawdistance") != std::string::npos || lm.find("detaildistance") != std::string::npos ||
                lm.find("mobdraw") != std::string::npos || lm.find("farclip") != std::string::npos ||
                lm.find("nearbypc") != std::string::npos || lm.find("rendercount") != std::string::npos)
                out += "  " + className(k) + "." + mn + "(" + std::to_string(gA.method_get_param_count(m)) + ")\n";
        }
    }
    writeFile(path("world_dump.txt"), out);
    LOGI("world: class map written to Download/ShaderFx/world_dump.txt");
}

// ---- applying the limits (on the game's main thread, from CController.Update) ---------------
//
// GameQuality (all static): mobDrawCount = most creatures/NPCs drawn, drawDistanceMultiplier.
// GameSettings.instance: m_drawDistance / m_detailDistance (the options sliders), impostor switches.
// CGame.Instance: m_maxNearbyPCs; setDrawDistance(draw, detail) turns the settings x multiplier into
// its visible distances (m_mobVisibleDistanceSQR, m_otherPlayerVisibleDistanceSQR) and the terrain /
// fog range (AtmosphericManager), and changedSettingsAffectingMobsAndPlayers() refreshes who is shown.
// The game recalculates GameQuality when quality changes, so values are checked every ~2 s and the
// game's own setDrawDistance is called only when something had to be put back.

void (*field_static_set_value)(void *, void *) = nullptr;

void *gKQ = nullptr, *gKS = nullptr, *gKG = nullptr;
void *fQMob = nullptr, *fQMult = nullptr, *fSInst = nullptr, *fGInst = nullptr;
size_t oSDraw = 0, oSDetail = 0, oSPlayerImp = 0, oSGraphicImp = 0;
size_t oGMaxPCs = 0, oGMobDist = 0, oGPlayerDist = 0;
const void *mSetDrawDistance = nullptr, *mChangedMobs = nullptr;
float gMaxDraw = 0, gMaxDetail = 0;
bool gResolved = false, gResolveFailed = false;

size_t instOff(void *k, const char *n) {
    void *f = k ? findField(k, n) : nullptr;
    return (f && !(gA.field_get_flags(f) & kFieldStatic)) ? gA.field_get_offset(f) : 0;  // 0 = missing
}
void *staticField(void *k, const char *n) {
    void *f = k ? findField(k, n) : nullptr;
    return (f && (gA.field_get_flags(f) & kFieldStatic)) ? f : nullptr;
}
void *staticObj(void *f) {
    void *v = nullptr;
    if (f) gA.field_static_get_value(f, &v);
    return v;
}
template<typename T>
T &at(void *o, size_t off) { return *reinterpret_cast<T *>(reinterpret_cast<uint8_t *>(o) + off); }

bool resolve() {
    if (gResolved || gResolveFailed) return gResolved;
    gKQ = findClass("GameQuality");
    gKS = findClass("GameSettings");
    gKG = findClass("CGame");
    fQMob = staticField(gKQ, "mobDrawCount");
    fQMult = staticField(gKQ, "drawDistanceMultiplier");
    fSInst = staticField(gKS, "instance");
    fGInst = staticField(gKG, "Instance");
    oSDraw = instOff(gKS, "m_drawDistance");
    oSDetail = instOff(gKS, "m_detailDistance");
    oSPlayerImp = instOff(gKS, "m_bPlayerImpostors");
    oSGraphicImp = instOff(gKS, "m_bGraphicImpostors");
    oGMaxPCs = instOff(gKG, "m_maxNearbyPCs");
    oGMobDist = instOff(gKG, "m_mobVisibleDistanceSQR");
    oGPlayerDist = instOff(gKG, "m_otherPlayerVisibleDistanceSQR");
    mSetDrawDistance = gKG ? findMethod(gKG, "setDrawDistance", 2) : nullptr;
    mChangedMobs = gKG ? findMethod(gKG, "changedSettingsAffectingMobsAndPlayers", 0) : nullptr;
    if (void *f = staticField(gKS, "DRAWDISTANCE_MAX")) gA.field_static_get_value(f, &gMaxDraw);
    gMaxDetail = gMaxDraw;
    if (!(gMaxDraw > 0)) gMaxDraw = gMaxDetail = 1.0f;
    LOGI("world: setup quality %d/%d settings %d (draw %zx detail %zx impostors %zx/%zx, max %.2f) game %d "
         "(pcs %zx dist %zx/%zx setDrawDistance %d refresh %d)",
         !!fQMob, !!fQMult, !!fSInst, oSDraw, oSDetail, oSPlayerImp, oSGraphicImp, gMaxDraw, !!fGInst, oGMaxPCs,
         oGMobDist, oGPlayerDist, !!mSetDrawDistance, !!mChangedMobs);
    if (!fQMob || !fSInst || !fGInst || !oSDraw || !field_static_set_value) {
        gResolveFailed = true;
        LOGW("world: game layout not as expected - draw limits left alone");
        return false;
    }
    gResolved = true;
    return true;
}

// ---- terrain / scenery distance (AtmosphericManager) ----------------------------------------
// m_drawDistance (0x20) is the scenery range the game uses for the camera far plane, fog and the
// environment render quadtree; the game caps it at TERRAIN_MAX_RANGE (200 m, compiled in).
// UpdateDistances(draw, detail, force) is the game's own routine that applies a new range.
void *gKAtmo = nullptr, *fAtmoInst = nullptr;
size_t oAtmoDraw = 0, oAtmoBuild = 0, oAtmoDetail = 0, oAtmoCam = 0;
const void *mUpdateDistances = nullptr, *mGetFar = nullptr, *mSetFar = nullptr;
bool gAtmoLooked = false;

void *findClassIn(const char *image, const char *ns, const char *name) {
    void *domain = gA.domain_get();
    size_t count = 0;
    const void **as = gA.domain_get_assemblies(domain, &count);
    for (size_t a = 0; a < count; a++) {
        const void *img = gA.assembly_get_image(as[a]);
        const char *nm = gA.image_get_name(img);
        if (!nm || strcmp(nm, image) != 0) continue;
        size_t n = gA.image_get_class_count(img);
        for (size_t i = 0; i < n; i++) {
            void *k = gA.image_get_class(img, i);
            if (k && strcmp(gA.class_get_name(k), name) == 0 && strcmp(gA.class_get_namespace(k), ns) == 0) return k;
        }
    }
    return nullptr;
}

float cameraFar(void *cam) {
    if (!cam || !mGetFar) return -1;
    void *exc = nullptr;
    void *boxed = gA.runtime_invoke(mGetFar, cam, nullptr, &exc);
    return (!exc && boxed) ? *reinterpret_cast<float *>(gA.object_unbox(boxed)) : -1;
}

void applyTerrain() {
    float want = config().worldTerrainDistance.load();
    if (want <= 0) return;
    if (!gAtmoLooked) {
        gAtmoLooked = true;
        gKAtmo = findClass("AtmosphericManager");
        fAtmoInst = staticField(gKAtmo, "s_instance");
        oAtmoDraw = instOff(gKAtmo, "m_drawDistance");
        oAtmoBuild = instOff(gKAtmo, "m_buildingsFadeStart");
        oAtmoDetail = instOff(gKAtmo, "m_detailFadeStart");
        oAtmoCam = instOff(gKAtmo, "m_camera");
        mUpdateDistances = gKAtmo ? findMethod(gKAtmo, "UpdateDistances", 3) : nullptr;
        if (void *kCam = findClassIn("UnityEngine.CoreModule.dll", "UnityEngine", "Camera")) {
            mGetFar = findMethod(kCam, "get_farClipPlane", 0);
            mSetFar = findMethod(kCam, "set_farClipPlane", 1);
        }
        LOGI("world: terrain setup atmo %d draw %zx UpdateDistances %d camera far get/set %d/%d", !!gKAtmo, oAtmoDraw,
             !!mUpdateDistances, !!mGetFar, !!mSetFar);
    }
    void *a = staticObj(fAtmoInst);
    if (!a || !oAtmoDraw) return;
    float cur = at<float>(a, oAtmoDraw);
    void *cam = oAtmoCam ? at<void *>(a, oAtmoCam) : nullptr;
    float farBefore = cameraFar(cam);
    // the camera's far plane is what actually cuts the scenery off; the range fields are held per frame
    if (!cam || farBefore < 0 || farBefore >= want - 1.0f) return;
    // Once per camera: the game's own UpdateDistances with a slider value past its max, so fog and
    // the other distance-driven effects are pushed out too (measured: 2.85 -> far plane 400 m).
    // It also resets the scenery range fields, which holdScenery() puts back every frame.
    static void *doneFor = nullptr;
    if (mUpdateDistances && doneFor != cam) {
        doneFor = cam;
        float setting = std::max(1.0f, (want - 30.0f) / 200.0f);
        bool force = true;
        void *args[3] = {&setting, &setting, &force};
        void *exc = nullptr;
        gA.runtime_invoke(mUpdateDistances, a, args, &exc);
        if (exc) LOGW("world: UpdateDistances threw an exception");
    }
    // then the far plane itself, exactly where we want it
    if (mSetFar && cameraFar(cam) < want - 1.0f) {
        float f = want;
        void *fargs[1] = {&f};
        void *exc = nullptr;
        gA.runtime_invoke(mSetFar, cam, fargs, &exc);
    }
    static int logs = 0;
    if (logs++ < 6)
        LOGI("world: scenery distance %.0f -> %.0f m (camera far plane %.0f -> %.0f m)", cur, at<float>(a, oAtmoDraw),
             farBefore, cameraFar(cam));
}

// The scenery range is recomputed by the game; keep it at world_terrain_distance every frame and
// count how often that was needed (world_status.txt: scenery_resets_per_10s).
std::atomic<int> gSceneryResets{0};
void holdScenery() {
    if (!gAtmoLooked || !oAtmoDraw || !config().worldTweaks) return;
    float want = config().worldTerrainDistance.load();
    void *a = staticObj(fAtmoInst);
    if (!a || want <= 0) return;
    if (at<float>(a, oAtmoDraw) < want) { at<float>(a, oAtmoDraw) = want; gSceneryResets++; }
    if (oAtmoBuild && at<float>(a, oAtmoBuild) < want) at<float>(a, oAtmoBuild) = want;
    if (oAtmoDetail && at<float>(a, oAtmoDetail) < want) at<float>(a, oAtmoDetail) = want;
}

// Every float / int field of the AtmosphericManager instance (terrain range, fog), for tuning.
std::string atmosphereStatus() {
    static void *kA = nullptr, *fInst = nullptr;
    static bool looked = false;
    if (!looked) {
        looked = true;
        kA = findClass("AtmosphericManager");
        fInst = staticField(kA, "s_instance");
    }
    std::string out = "# AtmosphericManager\n";
    if (!kA) return out + "not found\n";
    void *inst = staticObj(fInst);
    void *it = nullptr;
    while (void *f = gA.class_get_fields(kA, &it)) {
        int fl = gA.field_get_flags(f);
        std::string t = typeName(gA.field_get_type(f));
        if (t != "System.Single" && t != "System.Int32") continue;
        char buf[160];
        if (fl & (kFieldStatic | kFieldLiteral)) {
            if (t == "System.Single") { float v = 0; gA.field_static_get_value(f, &v); snprintf(buf, sizeof(buf), "%s %.2f (static)\n", gA.field_get_name(f), v); }
            else { int32_t v = 0; gA.field_static_get_value(f, &v); snprintf(buf, sizeof(buf), "%s %d (static)\n", gA.field_get_name(f), v); }
        } else if (inst) {
            size_t o = gA.field_get_offset(f);
            if (t == "System.Single") snprintf(buf, sizeof(buf), "%s %.2f\n", gA.field_get_name(f), at<float>(inst, o));
            else snprintf(buf, sizeof(buf), "%s %d\n", gA.field_get_name(f), at<int32_t>(inst, o));
        } else continue;
        out += buf;
    }
    return out;
}

// ---- entity show / delete ranges + what the client actually knows -----------------------------
// CGame keeps per-instance ranges (HW_C_GAME_HIGH_{PLAYER,MOB}_{MIN,MAX}_RANGE and
// HW_C_GAME_CHARACTER_{MIN,MAX}_DELETION_VAL) that decide when known characters are shown and
// when they are deleted again. m_basicMobs / m_basicPCs = everything the server has told us about;
// m_theMobs / m_otherPlayers = the ones built as 3D characters.
const char *kRangeNames[6] = {"HW_C_GAME_HIGH_PLAYER_MIN_RANGE", "HW_C_GAME_HIGH_PLAYER_MAX_RANGE",
                              "HW_C_GAME_HIGH_MOB_MIN_RANGE",    "HW_C_GAME_HIGH_MOB_MAX_RANGE",
                              "HW_C_GAME_CHARACTER_MIN_DELETION_VAL", "HW_C_GAME_CHARACTER_MAX_DELETION_VAL"};
size_t oRange[6] = {0, 0, 0, 0, 0, 0};
float gRangeOrig[6] = {-1, -1, -1, -1, -1, -1};
bool gRangeLooked = false;
void *gRangeGame = nullptr;
size_t oBasicMobs = 0, oTheMobs = 0, oBasicPCs = 0, oOtherPlayers = 0, oPlayerPos = 0, oNpcPos = 0, oPcPos = 0;
std::string gNpcPosName, gPcPosName;

// The position field of an entity class: a Vector3 whose name mentions "pos" (else the first Vector3).
size_t positionField(void *k, std::string &name) {
    size_t first = 0;
    for (void *c = k; c; c = gA.class_get_parent(c)) {
        void *it = nullptr;
        while (void *f = gA.class_get_fields(c, &it)) {
            if (gA.field_get_flags(f) & kFieldStatic) continue;
            if (typeName(gA.field_get_type(f)) != "UnityEngine.Vector3") continue;
            std::string n = gA.field_get_name(f), l = n;
            for (char &ch : l) ch = (char) tolower((unsigned char) ch);
            if (l.find("pos") != std::string::npos) { name = n; return gA.field_get_offset(f); }
            if (!first) { first = gA.field_get_offset(f); name = n; }
        }
    }
    return first;
}

int listCount(void *list) { return list ? at<int32_t>(list, 0x18) : 0; }
void *listItem(void *list, int i) {
    void *arr = list ? at<void *>(list, 0x10) : nullptr;
    return arr ? at<void *>(arr, 0x20 + (size_t) i * 8) : nullptr;
}

void lookRanges() {
    if (gRangeLooked) return;
    gRangeLooked = true;
    for (int i = 0; i < 6; i++) oRange[i] = instOff(gKG, kRangeNames[i]);
    oBasicMobs = instOff(gKG, "m_basicMobs");
    oTheMobs = instOff(gKG, "m_theMobs");
    oBasicPCs = instOff(gKG, "m_basicPCs");
    oOtherPlayers = instOff(gKG, "m_otherPlayers");
    oPlayerPos = instOff(gKG, "m_lastPlayerPos");
    if (void *k = findClass("CBasicNPC")) oNpcPos = positionField(k, gNpcPosName);
    if (void *k = findClass("CBasicPC")) oPcPos = positionField(k, gPcPosName);
}

// Show / keep characters out to world_entity_distance (deletion a bit further, so they don't flicker).
void applyRanges(void *g, float want) {
    lookRanges();
    if (g != gRangeGame) {  // a new CGame: remember the game's own values for the report
        gRangeGame = g;
        for (int i = 0; i < 6; i++) gRangeOrig[i] = oRange[i] ? at<float>(g, oRange[i]) : -1;
        LOGI("world: game ranges player %.1f..%.1f mob %.1f..%.1f deletion %.1f..%.1f", gRangeOrig[0], gRangeOrig[1],
             gRangeOrig[2], gRangeOrig[3], gRangeOrig[4], gRangeOrig[5]);
    }
    for (int i = 0; i < 6; i++) {
        if (!oRange[i] || gRangeOrig[i] <= 0) continue;
        // values much bigger than the wanted metres are squared distances: scale those as squares
        // show ranges are metres (game 10..45); deletion values are squared metres (game 1600..3600 = 40..60 m)
        bool squared = i >= 4;
        float target = (i >= 4 ? want * 1.2f : want);
        if (squared) target *= target;
        if (fabsf(at<float>(g, oRange[i]) - target) > 0.5f) at<float>(g, oRange[i]) = target;  // follows the menu both ways
    }
}

void distances(void *list, size_t posOff, const float *me, int &n, float &far, float &avg) {
    n = listCount(list);
    far = 0;
    avg = 0;
    if (!posOff || !me) return;
    int counted = 0;
    for (int i = 0; i < n && i < 2000; i++) {
        void *e = listItem(list, i);
        if (!e) continue;
        const float *p = &at<float>(e, posOff);
        float dx = p[0] - me[0], dz = p[2] - me[2];
        float d = sqrtf(dx * dx + dz * dz);
        if (d > 5000) continue;  // not placed yet
        far = std::max(far, d);
        avg += d;
        counted++;
    }
    if (counted) avg /= counted;
}

std::string entityStatus(void *g) {
    if (!g || !gRangeLooked) return "";
    const float *me = oPlayerPos ? &at<float>(g, oPlayerPos) : nullptr;
    int nb = 0, np = 0;
    float fb = 0, ab = 0, fp = 0, ap = 0;
    distances(oBasicMobs ? at<void *>(g, oBasicMobs) : nullptr, oNpcPos, me, nb, fb, ab);
    distances(oBasicPCs ? at<void *>(g, oBasicPCs) : nullptr, oPcPos, me, np, fp, ap);
    char buf[700];
    snprintf(buf, sizeof(buf),
             "# entities (known = sent by the server, built = 3D characters on screen)\n"
             "npcs_known %d  farthest %.0f m  average %.0f m  (position field %s)\n"
             "npcs_built %d\n"
             "players_known %d  farthest %.0f m  average %.0f m  (position field %s)\n"
             "players_built %d\n"
             "game_ranges player %.1f..%.1f  mob %.1f..%.1f  deletion %.1f..%.1f\n"
             "ranges_now player %.1f..%.1f  mob %.1f..%.1f  deletion %.1f..%.1f\n",
             nb, fb, ab, gNpcPosName.c_str(), listCount(oTheMobs ? at<void *>(g, oTheMobs) : nullptr), np, fp, ap,
             gPcPosName.c_str(), listCount(oOtherPlayers ? at<void *>(g, oOtherPlayers) : nullptr), gRangeOrig[0],
             gRangeOrig[1], gRangeOrig[2], gRangeOrig[3], gRangeOrig[4], gRangeOrig[5],
             oRange[0] ? at<float>(g, oRange[0]) : -1.f, oRange[1] ? at<float>(g, oRange[1]) : -1.f,
             oRange[2] ? at<float>(g, oRange[2]) : -1.f, oRange[3] ? at<float>(g, oRange[3]) : -1.f,
             oRange[4] ? at<float>(g, oRange[4]) : -1.f, oRange[5] ? at<float>(g, oRange[5]) : -1.f);
    return buf;
}

void applyOnMainThread() {
    if (!config().worldTweaks || !resolve()) return;
    int32_t mobs = config().worldMobDraw.load(), players = config().worldPlayerDraw.load();
    float mult = config().worldDrawMult.load();
    bool changed = false;
    static int logs = 0;
    int32_t qm = 0;
    gA.field_static_get_value(fQMob, &qm);
    if (qm != mobs) {
        field_static_set_value(fQMob, &mobs);
        if (logs < 6) LOGI("world: creatures drawn at once %d -> %d", qm, mobs);
        changed = true;
    }
    if (fQMult) {
        float qf = 0;
        gA.field_static_get_value(fQMult, &qf);
        if (qf != mult) {
            field_static_set_value(fQMult, &mult);
            if (logs < 6) LOGI("world: draw distance multiplier x%.2f -> x%.2f", qf, mult);
            changed = true;
        }
    }
    void *s = staticObj(fSInst);
    if (s && config().worldMaxDistance) {
        if (at<float>(s, oSDraw) < gMaxDraw) {
            if (logs < 6) LOGI("world: draw distance setting %.2f -> %.2f (max)", at<float>(s, oSDraw), gMaxDraw);
            at<float>(s, oSDraw) = gMaxDraw;
            changed = true;
        }
        if (oSDetail && at<float>(s, oSDetail) < gMaxDetail) {
            at<float>(s, oSDetail) = gMaxDetail;
            changed = true;
        }
        // impostors = cheap stand-in models swapped in at a distance (another kind of popping)
        if (oSPlayerImp && at<bool>(s, oSPlayerImp)) { at<bool>(s, oSPlayerImp) = false; changed = true; }
        if (oSGraphicImp && at<bool>(s, oSGraphicImp)) { at<bool>(s, oSGraphicImp) = false; changed = true; }
    }
    void *g = staticObj(fGInst);
    if (g) {
        if (oGMaxPCs && at<int32_t>(g, oGMaxPCs) != players) {
            if (logs < 6) LOGI("world: players drawn at once %d -> %d", at<int32_t>(g, oGMaxPCs), players);
            at<int32_t>(g, oGMaxPCs) = players;
            changed = true;
        }
        static void *appliedTo = nullptr;
        if ((changed || appliedTo != g) && s && mSetDrawDistance) {
            float before1 = oGMobDist ? at<float>(g, oGMobDist) : 0, before2 = oGPlayerDist ? at<float>(g, oGPlayerDist) : 0;
            float d = at<float>(s, oSDraw), dd = oSDetail ? at<float>(s, oSDetail) : d;
            void *args[2] = {&d, &dd};
            void *exc = nullptr;
            gA.runtime_invoke(mSetDrawDistance, g, args, &exc);
            if (!exc && mChangedMobs) gA.runtime_invoke(mChangedMobs, g, nullptr, &exc);
            appliedTo = g;
            if (logs < 6)
                LOGI("world: applied (%s) - creature view distance %.0f -> %.0f m, players %.0f -> %.0f m",
                     exc ? "the game threw an exception" : "ok", sqrtf(before1), oGMobDist ? sqrtf(at<float>(g, oGMobDist)) : 0,
                     sqrtf(before2), oGPlayerDist ? sqrtf(at<float>(g, oGPlayerDist)) : 0);
        }
    }
    if (g && config().worldEntityDistance.load() > 0) applyRanges(g, config().worldEntityDistance.load());
    // creature / player view distances: straight to the max wanted (the server still decides who exists)
    float want = config().worldEntityDistance.load();
    if (g && want > 0) {
        float w2 = want * want;
        if (oGMobDist && fabsf(at<float>(g, oGMobDist) - w2) > 1.0f) { at<float>(g, oGMobDist) = w2; changed = true; }
        if (oGPlayerDist && fabsf(at<float>(g, oGPlayerDist) - w2) > 1.0f) { at<float>(g, oGPlayerDist) = w2; changed = true; }
    }
    if (changed) logs++;
    applyTerrain();
    static double nextStatus = 0;
    double now = nowSec();
    if (config().debugFiles && now >= nextStatus) {
        nextStatus = now + 10;
        int32_t qm2 = 0;
        float qf2 = 0;
        gA.field_static_get_value(fQMob, &qm2);
        if (fQMult) gA.field_static_get_value(fQMult, &qf2);
        char buf[600];
        snprintf(buf, sizeof(buf),
                 "updated %.0f\ncreatures_drawn %d\ndistance_multiplier %.2f\nsetting_draw_distance %.2f\n"
                 "setting_detail_distance %.2f\ndrawdistance_max %.2f\nplayer_impostors %d\ngraphic_impostors %d\n"
                 "players_drawn %d\ncreature_view_m %.0f\nplayer_view_m %.0f\n",
                 now, qm2, qf2, s ? at<float>(s, oSDraw) : -1.f, (s && oSDetail) ? at<float>(s, oSDetail) : -1.f, gMaxDraw,
                 (s && oSPlayerImp) ? (int) at<bool>(s, oSPlayerImp) : -1, (s && oSGraphicImp) ? (int) at<bool>(s, oSGraphicImp) : -1,
                 (g && oGMaxPCs) ? at<int32_t>(g, oGMaxPCs) : -1, (g && oGMobDist) ? sqrtf(at<float>(g, oGMobDist)) : -1.f,
                 (g && oGPlayerDist) ? sqrtf(at<float>(g, oGPlayerDist)) : -1.f);
        std::string out = buf;
        void *atm = staticObj(fAtmoInst);
        void *cam = (atm && oAtmoCam) ? at<void *>(atm, oAtmoCam) : nullptr;
        char extra[160];
        snprintf(extra, sizeof(extra), "camera_far_m %.0f\nscenery_resets_per_10s %d\n", cameraFar(cam), gSceneryResets.exchange(0));
        out += extra;
        out += entityStatus(g);
        out += atmosphereStatus();
        writeFile(path("world_status.txt"), out);
    }
}

std::atomic<bool> gReadyForTicks{false};

void (*orig_CtrlUpdate)(void *, const void *) = nullptr;
void my_CtrlUpdate(void *self, const void *method) {
    orig_CtrlUpdate(self, method);
    worldTick();
}

void *worldThread(void *) {
    void *h = nullptr;
    for (int i = 0; i < 240 && !h; i++) {
        h = xdl_open("libil2cpp.so", XDL_DEFAULT);
        if (!h) usleep(250 * 1000);
    }
    if (!h || !loadApi(h)) {
        LOGW("world: il2cpp API not available");
        return nullptr;
    }
    load(h, "il2cpp_field_static_set_value", field_static_set_value);
    // The library loads long before the il2cpp runtime is initialised; asking it for the domain
    // too early crashes inside il2cpp (seen on a fast phone). Wait until the game's scripts run.
    for (int i = 0; i < 600 && !unityScriptsRunning(); i++) usleep(250 * 1000);
    if (!unityScriptsRunning()) {
        LOGW("world: game scripts never started - draw limits not applied");
        return nullptr;
    }
    sleep(2);
    void *domain = nullptr;
    for (int i = 0; i < 600 && !gGame; i++) {
        usleep(500 * 1000);
        domain = gA.domain_get();
        if (!domain) continue;
        gA.thread_attach(domain);
        size_t count = 0;
        const void **as = gA.domain_get_assemblies(domain, &count);
        for (size_t a = 0; a < count && !gGame; a++) {
            const void *img = gA.assembly_get_image(as[a]);
            const char *nm = gA.image_get_name(img);
            if (nm && strcmp(nm, "Assembly-CSharp.dll") == 0) gGame = img;
        }
    }
    if (!gGame) {
        LOGW("world: game assembly not found");
        return nullptr;
    }
    writeDump();
    if (!config().worldTweaks) {
        LOGI("world: world_tweaks=0, draw limits left alone");
        return nullptr;
    }
    gReadyForTicks = true;
    void *ctrl = findClass("CController");
    const void *upd = ctrl ? findMethod(ctrl, "Update", 0) : nullptr;
    void *code = upd ? *reinterpret_cast<void *const *>(upd) : nullptr;
    if (!code || !hookFunction(code, (void *) my_CtrlUpdate, (void **) &orig_CtrlUpdate, "CController.Update")) {
        LOGW("world: could not hook CController.Update - draw limits not applied");
        return nullptr;
    }
    LOGI("world: draw limits active (creatures %d, players %d, distance x%.2f, max distance %d)",
         config().worldMobDraw.load(), config().worldPlayerDraw.load(), config().worldDrawMult.load(),
         (int) config().worldMaxDistance.load());
    return nullptr;
}

}  // namespace

void worldTick() {
    if (!gReadyForTicks.load()) return;
    static int frame = 0;
    if (++frame % 120 == 0) applyOnMainThread();  // about every 2 s
    holdScenery();                               // every frame: the game recomputes it
}

void startWorldTweaks() {
    pthread_t t;
    if (pthread_create(&t, nullptr, worldThread, nullptr) == 0) pthread_detach(t);
}

}  // namespace fx
