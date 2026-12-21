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
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "xdl.h"
#include <zlib.h>
#undef far  // zlib defines it; used as a variable name below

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
    const void *(*class_get_type)(void *) = nullptr;
    void *(*type_get_object)(const void *) = nullptr;
    void *(*object_get_class)(void *) = nullptr;
    void *(*object_new)(void *) = nullptr;
    void *(*gchandle_new)(void *, bool) = nullptr;
    int64_t (*gc_get_used_size)() = nullptr;
    int32_t (*class_value_size)(void *, uint32_t *) = nullptr;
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
    load(h, "il2cpp_class_get_type", gA.class_get_type);
    load(h, "il2cpp_type_get_object", gA.type_get_object);
    load(h, "il2cpp_object_get_class", gA.object_get_class);
    load(h, "il2cpp_object_new", gA.object_new);
    load(h, "il2cpp_gchandle_new", gA.gchandle_new);
    load(h, "il2cpp_gc_get_used_size", gA.gc_get_used_size);
    load(h, "il2cpp_class_value_size", gA.class_value_size);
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

// Diagnostic, on request: Download/ShaderFx/world_dump_query.txt holds keywords (one per line); every
// game class whose name, or one of whose field / method names, contains a keyword is described in
// world_query_dump.txt. Read only. Used to map the game's classes for new features.
void writeQueryDump() {
    std::string q;
    if (!readFile(path("world_dump_query.txt"), q)) return;
    std::vector<std::string> keys;
    size_t pos = 0;
    while (pos < q.size()) {
        size_t e = q.find('\n', pos);
        std::string k = q.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        while (!k.empty() && (k.back() == '\r' || k.back() == ' ')) k.pop_back();
        for (char &ch : k) ch = (char) tolower((unsigned char) ch);
        if (!k.empty()) keys.push_back(k);
        if (e == std::string::npos) break;
        pos = e + 1;
    }
    auto hit = [&](const std::string &s) {
        std::string l = s;
        for (char &ch : l) ch = (char) tolower((unsigned char) ch);
        for (const std::string &k : keys)
            if (l.find(k) != std::string::npos) return true;
        return false;
    };
    std::string out = "# ShaderFx class query\n\n";
    size_t n = gA.image_get_class_count(gGame);
    for (size_t i = 0; i < n; i++) {
        void *k = gA.image_get_class(gGame, i);
        if (!k) continue;
        bool want = hit(gA.class_get_name(k));
        void *it = nullptr;
        while (!want && (it || true)) {
            void *f = gA.class_get_fields(k, &it);
            if (!f) break;
            want = hit(gA.field_get_name(f));
        }
        it = nullptr;
        while (!want) {
            const void *m = gA.class_get_methods(k, &it);
            if (!m) break;
            want = hit(gA.method_get_name(m));
        }
        if (want) describe(k, out);
    }
    writeFile(path("world_query_dump.txt"), out);
    LOGI("world: class query written to Download/ShaderFx/world_query_dump.txt (%zu bytes)", out.size());
}

// Diagnostic map of the classes involved + every static field anywhere that holds one of them.
void writeDump() {
    writeQueryDump();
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
    // Safety net only: the range is raised at its source (my_RegionSetup), so the game applies it itself.
    if (!cam || farBefore < 0 || farBefore >= want * 0.95f) return;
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
    if (logs++ < 40)
        LOGI("world: scenery distance %.0f -> %.0f m (camera far plane %.0f -> %.0f m)", cur, at<float>(a, oAtmoDraw),
             farBefore, cameraFar(cam));
}

// The scenery range is recomputed by the game; keep it at world_terrain_distance every frame and
// count how often that was needed (world_status.txt: scenery_resets_per_10s).
std::atomic<int> gSceneryResets{0};
// Camera zoom-out: CGame.m_currentZoom is capped at the compiled-in CGame.DEFAULT_MAX_ZOOM. When you are
// zoomed all the way out (at the cap), push it to cap x world_zoom_out; zooming in works as normal.
void holdZoom() {
    static size_t zoomOff = (size_t) -1;
    static float maxZoom = 0;
    if (zoomOff == (size_t) -1) {
        zoomOff = instOff(gKG, "m_currentZoom");
        if (void *f = gKG ? findField(gKG, "DEFAULT_MAX_ZOOM") : nullptr) gA.field_static_get_value(f, &maxZoom);
        LOGI("world: camera zoom field %zx, game max %.2f", zoomOff, maxZoom);
    }
    float mult = config().worldZoomOut.load();
    void *g = staticObj(fGInst);
    if (!g || !zoomOff || !(maxZoom > 0) || mult <= 1.001f) return;
    float &cur = at<float>(g, zoomOff), want = maxZoom * mult;
    static float prev = 0;
    static int logs = 0;
    // only when you arrive at the game's limit zooming OUT (coming from below it). Zooming in from our
    // farther zoom lands on the limit from above: leave it there, so the next step goes in as normal.
    if (cur >= maxZoom - 0.01f && cur < want - 0.01f && prev < maxZoom - 0.01f) {
        if (logs++ < 4) LOGI("world: camera zoom %.2f at the game's max -> %.2f", cur, want);
        cur = want;
    }
    prev = cur;
}

void holdScenery() {
    if (!gAtmoLooked || !oAtmoDraw || !config().worldTweaks) return;
    float want = config().worldTerrainDistance.load();
    void *a = staticObj(fAtmoInst);
    if (!a || want <= 0) return;
    if (at<float>(a, oAtmoDraw) < want) { at<float>(a, oAtmoDraw) = want; gSceneryResets++; }
    if (oAtmoBuild && at<float>(a, oAtmoBuild) < want) at<float>(a, oAtmoBuild) = want;
    if (oAtmoDetail && at<float>(a, oAtmoDetail) < want) at<float>(a, oAtmoDetail) = want;
}

// ---- the scenery range at its source ----------------------------------------------------------
// Every zone area has an AtmosphericRegion asset with its own drawDistance (z2_snow: 150 m).
// SetupValuesForScene turns it into m_farClipDistance when the zone loads, and ApplyBlend copies that
// to the camera whenever the area blend changes. Raise it here and the game itself keeps our range.
void (*orig_RegionSetup)(void *, float, const void *) = nullptr;
void (*orig_AtmoUpdate)(void *, const void *) = nullptr;
size_t oRegionFar = 0;

void my_RegionSetup(void *region, float setting, const void *method) {
    orig_RegionSetup(region, setting, method);
    const float want = config().worldTerrainDistance.load();
    if (!region || !oRegionFar || !config().worldTweaks || want <= 0) return;
    float &farClip = at<float>(region, oRegionFar);
    if (!(farClip < want)) return;
    static int logs = 0;
    if (logs++ < 20) LOGI("world: area range %.0f -> %.0f m at its source", farClip, want);
    farClip = want;
}

// ApplyBlend also caps m_drawDistance at 230 m (compiled in). Put it back in the same call, so nothing
// reads the capped value in between.
void my_AtmoUpdate(void *self, const void *method) {
    orig_AtmoUpdate(self, method);
    holdScenery();
}

void hookSceneryRange() {
    void *region = findClass("AtmosphericRegion"), *atmo = findClass("AtmosphericManager");
    oRegionFar = instOff(region, "m_farClipDistance");
    auto codeOf = [](void *k, const char *name, int params) {
        const void *m = k ? findMethod(k, name, params) : nullptr;
        return m ? *reinterpret_cast<void *const *>(m) : nullptr;
    };
    void *setup = codeOf(region, "SetupValuesForScene", 1), *update = codeOf(atmo, "Update", 0);
    bool a = setup && oRegionFar && hookFunction(setup, (void *) my_RegionSetup, (void **) &orig_RegionSetup,
                                                 "AtmosphericRegion.SetupValuesForScene");
    bool b = update && hookFunction(update, (void *) my_AtmoUpdate, (void **) &orig_AtmoUpdate, "AtmosphericManager.Update");
    LOGI("world: scenery range at its source %s (field %zx), range cap %s", a ? "ok" : "FAILED", oRegionFar, b ? "ok" : "FAILED");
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


// ==== Addons: nameplates + damage meter (drawn by ShaderFxAddons.java) =========================
//
// Read only, from the game's own lists, on its main thread (CController.Update):
//   CGame.m_basicMobs  (CBasicNPC: m_position, m_currentHealth / m_hitpoints, m_level, m_opinion, ...)
//   CGame.m_basicPCs   (CBasicPC: m_position, m_currentPercentHealth; name / level in CSocialPlayerCharacter)
//   CGame.m_gameCamera (its view + projection matrices place each plate on the screen)
// Damage: every CDamageReport the client applies goes through CCharacter.TakeDamage (and the
// CPlayableCharacter override); a hook copies caster / target / amount and calls the original.
// The Java overlay polls addonsSnapshot() each frame.

struct AddonApi {
    bool looked = false, ok = false;
    size_t gMobs = 0, gPcs = 0, gPlayer = 0, gCamera = 0, gMobTpl = 0, gTarget = 0, gParty = 0, gLastPos = 0;
    size_t nPos = 0, nMaxHp = 0, nCurHp = 0, nLevel = 0, nOpinion = 0, nTpl = 0, nId = 0, nCombat = 0, nScale = 0;
    size_t pPos = 0, pPct = 0, pName = 0, pLevel = 0, pId = 0, pCombat = 0, pScale = 0, pFull = 0;
    size_t sId = 0;                    // CSocialPlayerCharacter.m_serverID (party members)
    size_t pClass = 0, dClass = 0;     // class: CSocialPlayerCharacter.m_classType / CCharacterData.m_classType
    size_t cCombat = 0;                // CCharacter.m_inCombat (you, for dimming the plates you're not on)
    // party frames: CSocialPlayerCharacter (party member) -> m_basicPCLink (CBasicPC in the world);
    // your own health / energy: CCharacterData.m_characterDetails -> CCharacterDetails
    size_t sLink = 0, sName = 0, sLevel = 0, pEffects = 0, dDetails = 0, dServerId = 0;
    size_t hHealth = 0, hMaxHealth = 0, hEnergy = 0, hMaxEnergy = 0;
    // selecting a party member from its frame: the game's own party widget does the selecting
    size_t sZone = 0, dZone = 0, pmServerId = 0;
    int selectDist = 0;                      // CommonValues.HW_PLAYER_MAX_SELECT_DISTANCE
    void *pmType = nullptr;                  // typeof(Assets.Main.HUD.CUI_PartyMember)
    const void *pmSelected = nullptr, *findAll = nullptr;  // CUI_PartyMember.PlayerSelected, Object.FindObjectsOfType
    size_t cData = 0, dName = 0;       // CCharacter.m_characterData -> CCharacterData.m_characterName
    size_t cTarget = 0, dHeight = 0;   // CCharacter.m_characterTarget, CCharacterData.m_baseHeight
    // the game's own name label: CCharacter.m_modelBase (CMD5_Model) -> m_floatyLabelTransform
    size_t cModel = 0, mLabelTr = 0, mLabelOn = 0;
    const void *trPos = nullptr;       // UnityEngine.Transform.get_position
    const void *labelActive = nullptr; // CMD5_Model.set_FloatyLabelActive(bool): the game's own show / hide
    size_t npcBasic = 0;               // CNonPlayerCharacter.m_basicNPC
    size_t rTarget = 0, rTargetMob = 0, rDamage = 0, rCaster = 0, rCasterMob = 0, rDamageId = 0, rCrit = 0;
    const void *mobName = nullptr, *charForId = nullptr, *viewM = nullptr, *projM = nullptr, *uiOpen = nullptr, *getPos = nullptr;
    size_t nConv = 0, nAggro = 0, nIcons = 0, nMobData = 0, nLocked = 0;
    // status effects: CBasicNPC.m_statusEffects / CCharacter.m_currentStatusEffects (List<CCharacterStatusEffect>)
    size_t nEffects = 0, cEffects = 0, seLevel = 0, seExpiry = 0, seTpl = 0;
    size_t tplName = 0, tplIcon = 0, tplType = 0, tplId = 0, lvlAmount = 0, lvlDuration = 0;
    const void *serverTime = nullptr;  // CCharacter.get_ServerTime() (reads 0 - not usable)
    // the game's network clock, which effect expiry stamps use:
    // your character -> CCharacter.m_Controller -> CController.m_networkManager -> getServerTime()
    size_t cController = 0, ctrlNet = 0;
    const void *netTime = nullptr;
    // ...but the stamps turn out to be seconds since the game started: Unity's own clocks
    const void *unityRealtime = nullptr, *unityTime = nullptr;  // Time.realtimeSinceStartup / Time.time
    void *guiInst = nullptr;
} gAd;

bool alive(void *o) { return o && at<void *>(o, 0x10) != nullptr; }  // UnityEngine.Object.m_CachedPtr

std::map<int, std::string> gEffectTypes;  // Balance.Model.Templates.Status.EffectType value -> name
std::map<uint64_t, std::pair<double, double>> gEffectSeen;  // effect key -> (first seen, last seen) wall time
// Candidate clocks for effect expiry stamps, as read with the effects being worked on: Unity's realtimeSinceStartup,
// Unity's Time.time, the network clock. The one that gives believable answers wins (gClockPick).
double gClocks[3] = {-1, -1, -1};
int gClockPick = -1;

// Seconds left on an effect: its expiry stamp against the game's network clock (right for effects
// that were already running when we first saw them, e.g. another player's elixir). If that doesn't
// give a believable answer, count down from its duration since we first saw it.
double effectLeft(uint64_t key, double expiry, double duration) {
    double wall = nowSec();
    auto seen = gEffectSeen.find(key);
    if (seen == gEffectSeen.end()) seen = gEffectSeen.emplace(key, std::make_pair(wall, wall)).first;
    seen->second.second = wall;
    static int logs = 0;
    if (logs < 12 && seen->second.first == wall) {
        logs++;
        LOGI("addons: effect expiry %.2f duration %.1f | realtime %.2f time %.2f network %.2f | using %d", expiry,
             duration, gClocks[0], gClocks[1], gClocks[2], gClockPick);
    }
    if (expiry > 0) {
        auto believable = [&](int c) {
            double left = expiry - gClocks[c];
            return gClocks[c] > 0 && left >= -1.0 && left <= duration + 5.0;
        };
        if (gClockPick < 0 || !believable(gClockPick)) {  // (re)pick the clock that fits
            for (int c = 0; c < 3; c++) if (believable(c)) { gClockPick = c; break; }
        }
        if (gClockPick >= 0 && believable(gClockPick)) return expiry - gClocks[gClockPick];
    }
    return duration - (wall - seen->second.first);
}
std::string gEffectDebug;                                  // debug_files: raw effect timing (addons_status.txt)

// Balance.Model.ClassType value -> its name ("Warrior", "Mage", ...), read from the enum itself.
std::map<int, std::string> gClassNames;
void loadClassNames() {
    size_t n = gA.image_get_class_count(gGame);
    for (size_t i = 0; i < n; i++) {
        void *k = gA.image_get_class(gGame, i);
        if (!k || strcmp(gA.class_get_name(k), "ClassType") != 0 || strcmp(gA.class_get_namespace(k), "Balance.Model") != 0)
            continue;
        void *it = nullptr;
        while (void *f = gA.class_get_fields(k, &it)) {
            if (!(gA.field_get_flags(f) & kFieldLiteral)) continue;
            int32_t v = -1;
            gA.field_static_get_value(f, &v);
            gClassNames[v] = gA.field_get_name(f);
        }
        break;
    }
    std::string all;
    for (auto &kv : gClassNames) all += std::to_string(kv.first) + "=" + kv.second + " ";
    LOGI("addons: classes %s", all.c_str());
}
std::string classTypeName(int cls) {
    auto it = gClassNames.find(cls);
    return it == gClassNames.end() ? std::string() : it->second;
}

std::string utf8(const uint16_t *c, int len) {  // '|' and newlines removed
    std::string out;
    for (int i = 0; i < len; i++) {
        uint32_t u = c[i];
        if (u == '|' || u == '\n' || u == '\r') u = ' ';
        if (u >= 0xD800 && u <= 0xDFFF) continue;  // no surrogate pairs (JNI modified UTF-8)
        if (u < 0x80) out += (char) u;
        else if (u < 0x800) { out += (char) (0xC0 | (u >> 6)); out += (char) (0x80 | (u & 0x3F)); }
        else { out += (char) (0xE0 | (u >> 12)); out += (char) (0x80 | ((u >> 6) & 0x3F)); out += (char) (0x80 | (u & 0x3F)); }
    }
    return out;
}

std::string monoString(void *s) {  // System.String -> UTF-8
    int32_t len = s ? at<int32_t>(s, 0x10) : 0;
    return len > 0 && len <= 200 ? utf8(&at<uint16_t>(s, 0x14), len) : std::string();
}

void lookAddons() {
    if (gAd.looked) return;
    gAd.looked = true;
    void *kNpc = findClass("CBasicNPC"), *kPc = findClass("CBasicPC"), *kSoc = findClass("CSocialPlayerCharacter");
    void *kChar = findClass("CCharacter"), *kData = findClass("CCharacterData"), *kRep = findClass("CDamageReport");
    void *kNon = findClass("CNonPlayerCharacter"), *kTpl = findClass("CMobTemplateManager"), *kGui = findClass("GUIManager");
    gAd.gMobs = instOff(gKG, "m_basicMobs");
    gAd.gPcs = instOff(gKG, "m_basicPCs");
    gAd.gPlayer = instOff(gKG, "m_thePlayer");
    gAd.gCamera = instOff(gKG, "m_gameCamera");
    gAd.gMobTpl = instOff(gKG, "m_mobTemplateManager");
    gAd.gTarget = instOff(gKG, "_currentTarget");
    gAd.gParty = instOff(gKG, "m_partyMembers");
    gAd.gLastPos = instOff(gKG, "m_lastPlayerPos");
    gAd.nPos = instOff(kNpc, "m_position");
    gAd.nMaxHp = instOff(kNpc, "m_hitpoints");
    gAd.nCurHp = instOff(kNpc, "m_currentHealth");
    gAd.nLevel = instOff(kNpc, "m_level");
    gAd.nOpinion = instOff(kNpc, "m_opinion");
    gAd.nTpl = instOff(kNpc, "m_templateNumber");
    gAd.nId = instOff(kNpc, "m_serverID");
    gAd.nCombat = instOff(kNpc, "m_inCombat");
    gAd.nScale = instOff(kNpc, "m_scale");
    gAd.pPos = instOff(kPc, "m_position");
    gAd.pPct = instOff(kPc, "m_currentPercentHealth");
    gAd.pName = instOff(kPc, "m_name");
    gAd.pLevel = instOff(kPc, "m_level");
    gAd.pId = instOff(kPc, "m_serverID");
    gAd.pCombat = instOff(kPc, "m_inCombat");
    gAd.pScale = instOff(kPc, "m_scale");
    gAd.pFull = instOff(kPc, "m_FullCharacter");
    gAd.sId = instOff(kSoc, "m_serverID");
    gAd.pClass = instOff(kSoc, "m_classType");
    gAd.dClass = instOff(kData, "m_classType");
    gAd.cCombat = instOff(kChar, "m_inCombat");
    gAd.sLink = instOff(kSoc, "m_basicPCLink");
    gAd.sName = instOff(kSoc, "m_name");
    gAd.sLevel = instOff(kSoc, "m_level");
    gAd.pEffects = instOff(kPc, "m_statusEffects");
    gAd.dDetails = instOff(kData, "m_characterDetails");
    gAd.dServerId = instOff(kData, "m_ServerCharacter_id");
    if (void *kDet = findClass("CCharacterDetails")) {
        gAd.hHealth = instOff(kDet, "m_health");
        gAd.hMaxHealth = instOff(kDet, "m_maxHealth");
        gAd.hEnergy = instOff(kDet, "m_energy");
        gAd.hMaxEnergy = instOff(kDet, "m_maxEnergy");
    }
    gAd.sZone = instOff(kSoc, "m_zoneID");
    gAd.dZone = instOff(kData, "m_zone_id");
    if (void *kCv = findClass("CommonValues")) {
        if (void *f = findField(kCv, "HW_PLAYER_MAX_SELECT_DISTANCE")) {
            int32_t v = 0;
            gA.field_static_get_value(f, &v);
            gAd.selectDist = v;
        }
    }
    if (void *kPm = findClass("CUI_PartyMember")) {
        gAd.pmServerId = instOff(kPm, "m_serverID");
        gAd.pmSelected = findMethod(kPm, "PlayerSelected", 0);
        if (gA.class_get_type && gA.type_get_object) gAd.pmType = gA.type_get_object(gA.class_get_type(kPm));
    }
    if (void *kObj = findClassIn("UnityEngine.CoreModule.dll", "UnityEngine", "Object")) {
        void *it = nullptr;  // FindObjectsOfType(System.Type) - the one-argument overload taking a Type
        while (const void *m = gA.class_get_methods(kObj, &it)) {
            if (strcmp(gA.method_get_name(m), "FindObjectsOfType") == 0 && gA.method_get_param_count(m) == 1 &&
                typeName(gA.method_get_param(m, 0)) == "System.Type") { gAd.findAll = m; break; }
        }
    }
    LOGI("addons: party select distance %d zone %zx/%zx widget %d selected %d find %d", gAd.selectDist, gAd.sZone,
         gAd.dZone, !!gAd.pmType, !!gAd.pmSelected, !!gAd.findAll);
    LOGI("addons: party link %zx name %zx pc effects %zx details %zx health %zx/%zx energy %zx/%zx", gAd.sLink,
         gAd.sName, gAd.pEffects, gAd.dDetails, gAd.hHealth, gAd.hMaxHealth, gAd.hEnergy, gAd.hMaxEnergy);
    gAd.cData = instOff(kChar, "m_characterData");
    gAd.dName = instOff(kData, "m_characterName");
    gAd.cTarget = instOff(kChar, "m_characterTarget");
    gAd.cModel = instOff(kChar, "m_modelBase");
    if (void *kModel = findClass("CMD5_Model")) {
        gAd.mLabelTr = instOff(kModel, "m_floatyLabelTransform");
        gAd.mLabelOn = instOff(kModel, "m_floatyLabelActive");
        gAd.labelActive = findMethod(kModel, "set_FloatyLabelActive", 1);
    }
    if (void *kTr = findClassIn("UnityEngine.CoreModule.dll", "UnityEngine", "Transform"))
        gAd.trPos = findMethod(kTr, "get_position", 0);
    LOGI("addons: name label model %zx label %zx/%zx transform position %d", gAd.cModel, gAd.mLabelTr, gAd.mLabelOn,
         !!gAd.trPos);
    gAd.dHeight = instOff(kData, "m_baseHeight");
    gAd.npcBasic = instOff(kNon, "m_basicNPC");
    gAd.getPos = kChar ? findMethod(kChar, "GetPos", 0) : nullptr;
    gAd.nConv = instOff(kNpc, "m_conversation_id");
    gAd.nAggro = instOff(kNpc, "m_aggroRange");
    gAd.nIcons = instOff(kNpc, "spawnIconsInfo");
    gAd.nMobData = instOff(kNpc, "m_mobData");
    gAd.nLocked = instOff(kNpc, "m_lockedStatus");
    gAd.nEffects = instOff(kNpc, "m_statusEffects");
    gAd.cEffects = instOff(kChar, "m_currentStatusEffects");
    gAd.serverTime = kChar ? findMethod(kChar, "get_ServerTime", 0) : nullptr;
    gAd.cController = instOff(kChar, "m_Controller");
    gAd.ctrlNet = instOff(findClass("CController"), "m_networkManager");
    if (void *kNet = findClass("NetworkManager")) gAd.netTime = findMethod(kNet, "getServerTime", 0);
    if (void *kTime = findClassIn("UnityEngine.CoreModule.dll", "UnityEngine", "Time")) {
        gAd.unityRealtime = findMethod(kTime, "get_realtimeSinceStartup", 0);
        gAd.unityTime = findMethod(kTime, "get_time", 0);
    }
    LOGI("addons: network clock controller %zx network %zx getServerTime %d", gAd.cController, gAd.ctrlNet, !!gAd.netTime);
    if (void *kSe = findClass("CCharacterStatusEffect")) {
        gAd.seLevel = instOff(kSe, "m_effectLevel");
        gAd.seExpiry = instOff(kSe, "m_expiryTime");
        gAd.seTpl = instOff(kSe, "m_statusEffectTemplate");
    }
    gAd.tplName = gAd.tplIcon = gAd.tplType = gAd.tplId = gAd.lvlAmount = gAd.lvlDuration = 0;
    {
        size_t n = gA.image_get_class_count(gGame);
        for (size_t i = 0; i < n; i++) {
            void *k = gA.image_get_class(gGame, i);
            if (!k) continue;
            const char *nm = gA.class_get_name(k), *ns = gA.class_get_namespace(k);
            if (strcmp(nm, "StatusEffectTemplate") == 0 && strcmp(ns, "Balance.Model.Templates.Status.Client") == 0) {
                gAd.tplName = instOff(k, "Name");
                gAd.tplIcon = instOff(k, "IconId");
                gAd.tplType = instOff(k, "EffectType");
                gAd.tplId = instOff(k, "Id");
            } else if (strcmp(nm, "StatusEffectLevel") == 0 && strcmp(ns, "Balance.Model.Templates.Status") == 0) {
                gAd.lvlAmount = instOff(k, "Amount");
                gAd.lvlDuration = instOff(k, "Duration");
            } else if (strcmp(nm, "EffectType") == 0 && strcmp(ns, "Balance.Model.Templates.Status") == 0) {
                void *it = nullptr;  // effect type value -> name ("Dot", "Stun", ...)
                while (void *f = gA.class_get_fields(k, &it)) {
                    if (!(gA.field_get_flags(f) & kFieldLiteral)) continue;
                    int32_t v = -1;
                    gA.field_static_get_value(f, &v);
                    gEffectTypes[v] = gA.field_get_name(f);
                }
            }
        }
    }
    LOGI("addons: status effects npc %zx char %zx effect %zx/%zx/%zx template name %zx icon %zx type %zx level %zx/%zx "
         "server time %d, %zu effect types", gAd.nEffects, gAd.cEffects, gAd.seLevel, gAd.seExpiry, gAd.seTpl, gAd.tplName,
         gAd.tplIcon, gAd.tplType, gAd.lvlAmount, gAd.lvlDuration, !!gAd.serverTime, gEffectTypes.size());
    gAd.rTarget = instOff(kRep, "m_targetID");
    gAd.rTargetMob = instOff(kRep, "m_targetIsMob");
    gAd.rDamage = instOff(kRep, "m_damage");
    gAd.rCaster = instOff(kRep, "m_casterID");
    gAd.rCasterMob = instOff(kRep, "m_casterIsMob");
    gAd.rDamageId = instOff(kRep, "m_damageID");
    gAd.rCrit = instOff(kRep, "m_critical");
    gAd.mobName = kTpl ? findMethod(kTpl, "GetMobName", 1) : nullptr;
    gAd.charForId = gKG ? findMethod(gKG, "GetCharacterForID", 2) : nullptr;
    gAd.uiOpen = kGui ? findMethod(kGui, "uiScreenOpen", 0) : nullptr;
    gAd.guiInst = staticField(kGui, "instance");
    if (void *kCam = findClassIn("UnityEngine.CoreModule.dll", "UnityEngine", "Camera")) {
        gAd.viewM = findMethod(kCam, "get_worldToCameraMatrix", 0);
        gAd.projM = findMethod(kCam, "get_projectionMatrix", 0);
    }
    loadClassNames();
    gAd.ok = gKG && gAd.gMobs && gAd.gPcs && gAd.gCamera && gAd.nPos && gAd.pPos && gAd.viewM && gAd.projM;
    LOGI("addons: setup %s (mobs %zx pcs %zx camera %zx npc pos %zx hp %zx/%zx pc pos %zx pct %zx name %zx | "
         "damage report %zx/%zx/%zx | mob names %d char-for-id %d ui-open %d)", gAd.ok ? "ok" : "INCOMPLETE",
         gAd.gMobs, gAd.gPcs, gAd.gCamera, gAd.nPos, gAd.nCurHp, gAd.nMaxHp, gAd.pPos, gAd.pPct, gAd.pName,
         gAd.rCaster, gAd.rTarget, gAd.rDamage, !!gAd.mobName, !!gAd.charForId, !!gAd.uiOpen);
}

void *invoke(const void *m, void *obj, void **args = nullptr) {
    if (!m) return nullptr;
    void *exc = nullptr;
    void *r = gA.runtime_invoke(m, obj, args, &exc);
    return exc ? nullptr : r;
}

std::map<int, std::string> gMobNames;  // template -> name (main thread only)
const std::string &mobNameFor(void *game, int tpl) {  // the returned name stays put: entries are never changed
    auto it = gMobNames.find(tpl);
    if (it != gMobNames.end()) return it->second;
    std::string n;
    void *mgr = gAd.gMobTpl ? at<void *>(game, gAd.gMobTpl) : nullptr;
    if (mgr && gAd.mobName) {
        int32_t t = tpl;
        void *args[1] = {&t};
        n = monoString(invoke(gAd.mobName, mgr, args));
    }
    return gMobNames[tpl] = n;
}

// ---- damage meter -----------------------------------------------------------------------------
struct Hit { double t; int caster; int target; int damage; bool casterMob, targetMob, crit; };
struct Who { std::string name; bool me = false; int tries = 0; int cls = -1; };
std::mutex gMeterLock;
std::vector<Hit> gNewHits;              // from the damage hook, not yet taken by the meter (gMeterLock)
bool gHitsReset = false;                // the meter was reset (gMeterLock)
std::vector<Hit> gHits;                 // since the last reset (capped); only buildMeter touches it
std::map<int, Who> gWho;                // player server id -> name
uint64_t gRecent[64] = {0};
int gRecentPos = 0;

void (*orig_TakeDamage)(void *, void *, bool, const void *) = nullptr;

void recordDamage(void *rep) {
    if (!rep || !config().addonMeter || !gAd.rDamage) return;
    Hit h;
    h.t = nowSec();
    h.caster = at<int32_t>(rep, gAd.rCaster);
    h.target = at<int32_t>(rep, gAd.rTarget);
    h.damage = at<int32_t>(rep, gAd.rDamage);
    h.casterMob = at<bool>(rep, gAd.rCasterMob);
    h.targetMob = at<bool>(rep, gAd.rTargetMob);
    h.crit = gAd.rCrit ? at<bool>(rep, gAd.rCrit) : false;
    if (h.damage == 0 || h.casterMob) return;  // the meter counts what players do (heals come in negative)
    // the override may hand the same report to the base method: count each report once
    uint64_t key = ((uint64_t) (uint32_t) (gAd.rDamageId ? at<int32_t>(rep, gAd.rDamageId) : 0) << 32) ^
                   ((uint64_t) (uint32_t) h.target << 16) ^ (uint32_t) h.damage ^ ((uint64_t) (uintptr_t) rep << 1);
    for (uint64_t k : gRecent) if (k == key) return;
    gRecent[gRecentPos++ % 64] = key;
    // only copy here: no calls back into the game from inside its damage handling.
    // Names are looked up afterwards, from the normal frame tick (resolveNames).
    std::lock_guard<std::mutex> l(gMeterLock);
    if (gNewHits.size() < 200000) gNewHits.push_back(h);
    gWho[h.caster];  // known caster; name filled in later
}

// Names (and "is it me") for casters seen by the damage hook: main thread, outside the hook.
void resolveNames(void *g) {
    PerfScope perf(kPerfMeter);
    if (!g || !gAd.charForId) return;
    std::vector<int> todo;
    {
        std::lock_guard<std::mutex> l(gMeterLock);
        for (auto &kv : gWho)
            if (kv.second.name.empty() && kv.second.tries < 3) todo.push_back(kv.first);
    }
    for (size_t i = 0; i < todo.size() && i < 4; i++) {  // a few per frame
        int32_t id = todo[i];
        bool mob = false;
        void *args[2] = {&id, &mob};
        void *ch = invoke(gAd.charForId, g, args);
        std::string name;
        bool me = false;
        int cls = -1;
        if (ch) {
            me = gAd.gPlayer && ch == at<void *>(g, gAd.gPlayer);
            void *data = gAd.cData ? at<void *>(ch, gAd.cData) : nullptr;
            if (data && gAd.dName) name = monoString(at<void *>(data, gAd.dName));
            if (data && gAd.dClass) cls = at<int32_t>(data, gAd.dClass);
        }
        std::lock_guard<std::mutex> l(gMeterLock);
        Who &w = gWho[id];
        w.tries++;
        if (!name.empty()) w.name = name;
        if (me) w.me = true;
        if (cls >= 0) w.cls = cls;
    }
}

void aggroDamage(void *rep);

void my_TakeDamage(void *self, void *rep, bool b, const void *m) {
    {
        PerfScope perf(kPerfMeter);
        recordDamage(rep);
    }
    {
        PerfScope perf(kPerfAggro);
        aggroDamage(rep);
    }
    orig_TakeDamage(self, rep, b, m);
}

void hookDamage() {
    lookAddons();
    // Only the base method: the CPlayableCharacter override is tiny (it hands on to the base) and an
    // inline hook on a function that short can overwrite the next one. Damage to mobs goes through
    // the base method anyway.
    struct { const char *cls; void *fn; void **orig; } hooks[] = {
        {"CCharacter", (void *) my_TakeDamage, (void **) &orig_TakeDamage},
    };
    void *done = nullptr;
    for (auto &h : hooks) {
        void *k = findClass(h.cls);
        const void *mt = nullptr;
        void *it = nullptr;  // this class's own TakeDamage, not an inherited one
        while (k && (mt = gA.class_get_methods(k, &it)))
            if (strcmp(gA.method_get_name(mt), "TakeDamage") == 0 && gA.method_get_param_count(mt) == 2) break;
        void *code = mt ? *reinterpret_cast<void *const *>(mt) : nullptr;
        if (!code || code == done) continue;
        bool ok = hookFunction(code, h.fn, h.orig, h.cls);
        LOGI("addons: damage hook %s.TakeDamage %s", h.cls, ok ? "ok" : "FAILED");
        if (ok) done = code;
    }
}

// ---- aggro (threat on the party / raid frames) --------------------------------------------------
// Who each monster is attacking comes from the server's own AttackState messages (opcode 16004:
// start/stop, attacker mob?, attacker id, defender mob?, defender id), read as they arrive through
// NetworkManager.HandleMessage. Those are sent for every fight in the zone, so this is exact.
// How close others are to taking it is an estimate: each player's damage on each monster x the level
// factor, corrected every time the server announces a switch (the new target must have passed
// 1.1 x the old one).
// Name-only threat lists cannot identify individual spawns. Use ID-based attack states only.
// The game still gets every message untouched: this only reads.
size_t gNbData = 0x10, gNbBitLen = 0x18, gNbReadPos = 0x1c;  // Lidgren NetBuffer, looked up by name

void resolveNetBuffer(void *buffer) {
    static bool done = false;
    if (done || !buffer) return;
    done = true;
    for (void *k = gA.object_get_class(buffer); k; k = gA.class_get_parent(k)) {
        void *it = nullptr;
        while (void *f = gA.class_get_fields(k, &it)) {
            if (gA.field_get_flags(f) & kFieldStatic) continue;
            std::string n = gA.field_get_name(f);
            if (n == "m_data") gNbData = gA.field_get_offset(f);
            else if (n == "m_bitLength") gNbBitLen = gA.field_get_offset(f);
            else if (n == "m_readPosition") gNbReadPos = gA.field_get_offset(f);
        }
    }
}

// a read-only cursor over the unread part of a message
struct MsgReader {
    const uint8_t *b = nullptr;
    size_t p = 0, end = 0;
    bool ok = false;
    explicit MsgReader(void *buffer) {
        if (!buffer) return;
        resolveNetBuffer(buffer);
        void *data = at<void *>(buffer, gNbData);
        int bitLen = at<int32_t>(buffer, gNbBitLen), pos = at<int32_t>(buffer, gNbReadPos);
        if (!data || bitLen <= 0 || pos < 0 || pos > bitLen || pos % 8 || bitLen > (1 << 24)) return;
        uint64_t arrLen = at<uint64_t>(data, 0x18);
        b = reinterpret_cast<const uint8_t *>(data) + 0x20;
        p = (size_t) pos / 8;
        end = std::min((size_t) (bitLen + 7) / 8, (size_t) arrLen);
        ok = p < end;
    }
    int byte() {
        if (p >= end) { ok = false; return 0; }
        return b[p++];
    }
    uint32_t varu() {
        uint32_t v = 0;
        for (int shift = 0; shift < 35; shift += 7) {
            int x = byte();
            if (!ok) return 0;
            v |= (uint32_t) (x & 0x7f) << shift;
            if (!(x & 0x80)) return v;
        }
        ok = false;
        return 0;
    }
    int32_t vari() { uint32_t v = varu(); return (int32_t) ((v >> 1) ^ (uint32_t) -(int32_t) (v & 1)); }
};

struct MobAggro {
    int target = -1;                 // player id it's attacking (server-announced), -1 none
    std::map<int, double> threat;    // player id -> estimated threat
    double touched = 0;              // last hit / announcement involving it
    int lostFrom = -1;               // who it just stopped attacking (a switch if a start follows soon)
    double lostAt = 0, inactiveSince = 0;
};
std::mutex gAggroLock;
std::map<int, MobAggro> gAggro;          // monster server id -> state
std::map<int, int> gMobLevels, gPlayerLevels;
int gSwitches = 0, gSwitchPredicted = 0, gSwitchWarned = 0;
double gAccuracyWritten = 0;
int gAccuracyLast = -1;

double aggroFactor(int playerLvl, int mobLvl) {
    if (playerLvl <= 0 || mobLvl <= 0) return 1.0;
    if (playerLvl - mobLvl > 50) return 0.1;
    if (mobLvl - playerLvl > 10) return 1.0 + (mobLvl - playerLvl - 10) * 0.2;
    return 1.0;
}

// a monster's target switched from -> to: was it foreseen? then make the estimate agree with it
void aggroSwitch(MobAggro &m, int from, int to) {
    double a = m.threat[from], b = m.threat[to];
    gSwitches++;
    if (b > 1.1 * a) gSwitchPredicted++;
    if (b >= 0.9 * 1.1 * a) gSwitchWarned++;
    if (b <= 1.1 * a) m.threat[to] = 1.1 * a + 1;
}

void aggroAttackState(MsgReader &r) {
    bool start = r.byte() != 0, attackerMob = r.byte() != 0;
    int attacker = r.vari();
    bool defenderMob = r.byte() != 0;
    int defender = r.vari();
    if (!r.ok || !attackerMob || defenderMob) return;  // only monsters attacking players
    double now = nowSec();
    std::lock_guard<std::mutex> l(gAggroLock);
    MobAggro &m = gAggro[attacker];
    if (m.lostFrom >= 0 && now - m.lostAt >= 2.0) m = MobAggro{};
    m.touched = now;
    if (start) {
        if (defender < 0) return;
        if (m.lostFrom >= 0 && m.lostFrom != defender && now - m.lostAt < 2.0) aggroSwitch(m, m.lostFrom, defender);
        m.lostFrom = -1;
        m.target = defender;
        if (m.threat[defender] < 1) m.threat[defender] = 1;  // noticed: on its list
    } else if (m.target == defender || defender < 0) {
        if (m.target >= 0) { m.lostFrom = m.target; m.lostAt = now; }
        m.target = -1;
    }
}

void (*orig_HandleMessage)(void *, void *, const void *) = nullptr;
void my_HandleMessage(void *self, void *msg, const void *m) {
    if (config().addonAggro) {
        PerfScope perf(kPerfAggro);
        MsgReader r(msg);
        if (r.ok) {
            int env = r.byte();
            if (env == 1) for (int i = 0; i < 4; i++) r.byte();  // session id
            uint32_t op = (env == 0 || env == 1) ? r.varu() : 0;
            if (r.ok && op == 16004) aggroAttackState(r);
        }
    }
    orig_HandleMessage(self, msg, m);
}

// a player's damage on a monster (from the hooked CCharacter.TakeDamage report)
void aggroDamage(void *rep) {
    if (!rep || !config().addonAggro || !gAd.rDamage) return;
    if (at<bool>(rep, gAd.rCasterMob) || !at<bool>(rep, gAd.rTargetMob)) return;
    int dmg = at<int32_t>(rep, gAd.rDamage);
    if (dmg <= 0) return;
    int player = at<int32_t>(rep, gAd.rCaster), mob = at<int32_t>(rep, gAd.rTarget);
    std::lock_guard<std::mutex> l(gAggroLock);
    auto pl = gPlayerLevels.find(player);
    auto ml = gMobLevels.find(mob);
    MobAggro &m = gAggro[mob];
    if (m.lostFrom >= 0 && nowSec() - m.lostAt >= 2.0) m = MobAggro{};
    m.threat[player] += dmg * aggroFactor(pl == gPlayerLevels.end() ? 0 : pl->second, ml == gMobLevels.end() ? 0 : ml->second);
    m.touched = nowSec();
}

void hookAggro() {
    void *k = findClass("NetworkManager");
    const void *mt = k ? findMethod(k, "HandleMessage", 1) : nullptr;
    void *code = mt ? *reinterpret_cast<void *const *>(mt) : nullptr;
    bool ok = code && hookFunction(code, (void *) my_HandleMessage, (void **) &orig_HandleMessage, "HandleMessage");
    LOGI("addons: aggro hook NetworkManager.HandleMessage %s", ok ? "ok" : "FAILED");
}

// ---- chat: rolls by flagged players (Community page) ---------------------------------------------
// The server sends a roll as one line, "<name> rolled 92 out of 100", with no sender in front.
// CChatTextWrapper.CalcProcessedText builds the line the chat window shows; after it, a roll whose
// name is flagged (Java sends the list: ban list now, No Roll later) gets "[BANNED] " in front and a
// colour none of your own chat channels use, through the game's own SetProcessedText.
// Player chat can't fake it: there the sender's name is in front, and it has to be the rolled name.
std::mutex gChatLock;
std::unordered_map<std::string, std::string> gChatFlags;  // name key (no caps / spaces) -> label
const void *mSetProcessed = nullptr;
size_t oChatText = 0, oChatName = 0, oChatProcessed = 0, oChatChannel = 0;
void *(*orig_CalcProcessed)(void *, void *, void *, void *, void *, void *, void *, void *) = nullptr;
int gChatLogged = 0;

std::string nameKey(const std::string &n) {
    std::string k;
    for (unsigned char c : n) if (!isspace(c)) k += (char) tolower(c);
    return k;
}

bool allDigits(const std::string &t) {
    if (t.empty()) return false;
    for (unsigned char c : t) if (!isdigit(c)) return false;
    return true;
}

// "<name> rolled <n> out of <m>" -> name, else ""
std::string rollName(const std::string &t) {
    size_t r = t.find(" rolled ");
    if (r == std::string::npos || r == 0) return "";
    size_t o = t.find(" out of ", r + 8);
    if (o == std::string::npos) return "";
    std::string a = t.substr(r + 8, o - r - 8), b = t.substr(o + 8);
    while (!b.empty() && (b.back() == '.' || b.back() == ' ')) b.pop_back();
    return allDigits(a) && allDigits(b) ? t.substr(0, r) : "";
}

// the text without the chat's colour codes: NGUI [rrggbb] [-] and rich text <color=...> </color>
std::string plainText(const std::string &s) {
    std::string o;
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '[' && i + 7 < s.size() && s[i + 7] == ']') {
            bool hex = true;
            for (size_t k = 1; k <= 6; k++) hex &= isxdigit((unsigned char) s[i + k]) != 0;
            if (hex) { i += 8; continue; }
        }
        if (s.compare(i, 3, "[-]") == 0) { i += 3; continue; }
        if (s.compare(i, 7, "<color=") == 0 || s.compare(i, 8, "</color>") == 0) {
            size_t e = s.find('>', i);
            if (e != std::string::npos) { i = e + 1; continue; }
        }
        o += s[i++];
    }
    return o;
}

void *newString(const char *utf) {
    static void *(*stringNew)(const char *) = nullptr;
    static bool looked = false;
    if (!looked) {
        looked = true;
        void *h = xdl_open("libil2cpp.so", XDL_DEFAULT);
        if (h) load(h, "il2cpp_string_new", stringNew);
    }
    return stringNew ? stringNew(utf) : nullptr;
}

// The 8 chat colours in the game's options (GameSettings), as 0xRRGGBB; empty if they can't be read.
std::vector<uint32_t> chatColours() {
    std::vector<uint32_t> out;
    void *gs = staticObj(fSInst);
    if (!gs || !gKS) return out;
    static const char *kNames[] = {"m_generalChatColor", "m_clanChatColor", "m_groupChatColor", "m_shoutChatColor",
                                   "m_whisperOutgoingChatColor", "m_whisperIncomingChatColor", "m_abiltiesChatColor",
                                   "m_systemChatColor"};
    for (const char *n : kNames) {
        void *f = findField(gKS, n);
        if (!f || (gA.field_get_flags(f) & kFieldStatic)) continue;
        std::string t = typeName(gA.field_get_type(f));
        size_t off = gA.field_get_offset(f);
        int r, g, b;
        if (t.find("Color32") != std::string::npos) {
            r = at<uint8_t>(gs, off); g = at<uint8_t>(gs, off + 1); b = at<uint8_t>(gs, off + 2);
        } else if (t.find("Color") != std::string::npos) {
            r = (int) lroundf(std::min(1.f, std::max(0.f, at<float>(gs, off))) * 255);
            g = (int) lroundf(std::min(1.f, std::max(0.f, at<float>(gs, off + 4))) * 255);
            b = (int) lroundf(std::min(1.f, std::max(0.f, at<float>(gs, off + 8))) * 255);
        } else {
            continue;
        }
        out.push_back((uint32_t) (r << 16 | g << 8 | b));
    }
    return out;
}

// red if none of your channels is near red, else the first of these none of them is near
uint32_t flagColour() {
    static const uint32_t kChoices[] = {0xFF3B3B, 0xFF3BFF, 0xFF8C00, 0x00E5FF};
    std::vector<uint32_t> own = chatColours();
    for (uint32_t c : kChoices) {
        bool clash = false;
        for (uint32_t o : own) {
            int dr = (int) (c >> 16 & 255) - (int) (o >> 16 & 255), dg = (int) (c >> 8 & 255) - (int) (o >> 8 & 255),
                db = (int) (c & 255) - (int) (o & 255);
            if (dr * dr + dg * dg + db * db < 110 * 110) clash = true;
        }
        if (!clash) return c;
    }
    return kChoices[0];
}

// The marked line for a roll by a flagged player, or "" if this line isn't one. `line` is the text
// to mark (the finished line or the raw text). Channel 4 is the server's own: there the name field
// holds a number, not a player. Anywhere else the sender must be the player who rolled.
std::string markedRoll(void *self, const std::string &line) {
    std::string text = monoString(at<void *>(self, oChatText));
    std::string who = rollName(plainText(text));
    if (who.empty()) return "";
    int channel = oChatChannel ? at<int32_t>(self, oChatChannel) : -1;
    std::string sender = oChatName ? monoString(at<void *>(self, oChatName)) : "";
    if (channel != 4 && nameKey(sender) != nameKey(who)) return "";  // someone typed it in chat
    std::string label;
    {
        std::lock_guard<std::mutex> l(gChatLock);
        auto f = gChatFlags.find(nameKey(who));
        if (f == gChatFlags.end()) return "";
        label = f->second;
    }
    std::string shown = plainText(line.empty() ? text : line);
    if (shown.find("[" + label + "]") != std::string::npos) return "";  // done already
    char col[8];
    snprintf(col, sizeof(col), "%06X", flagColour() & 0xFFFFFF);
    bool rich = line.find("<color") != std::string::npos;
    LOGI("chat: flagged roll by %s (%s), colour %s", who.c_str(), label.c_str(), col);
    return rich ? std::string("<color=#") + col + ">[" + label + "] " + shown + "</color>"
                : std::string("[") + col + "][" + label + "] " + shown + "[-]";
}

bool gCalcReturnsString = false;
const void *mSetText = nullptr;

void logChatLine(void *self, void *ret) {
    if (!config().debugFiles || gChatLogged >= 40) return;
    gChatLogged++;
    LOGI("chat: ch=%d name=[%s] text=[%s] shown=[%s] returned=[%s]", oChatChannel ? at<int32_t>(self, oChatChannel) : -1,
         oChatName ? monoString(at<void *>(self, oChatName)).c_str() : "",
         monoString(at<void *>(self, oChatText)).c_str(), monoString(at<void *>(self, oChatProcessed)).c_str(),
         gCalcReturnsString && ret ? monoString(ret).c_str() : "-");
}

void *my_CalcProcessed(void *a, void *b, void *c, void *d, void *e, void *f, void *g, void *h) {
    if (!a || !oChatText) return orig_CalcProcessed(a, b, c, d, e, f, g, h);
    if (gCalcReturnsString) {  // the finished line comes back: hand back the marked one instead
        void *r = orig_CalcProcessed(a, b, c, d, e, f, g, h);
        logChatLine(a, r);
        std::string m = r ? markedRoll(a, monoString(r)) : "";
        if (!m.empty()) {
            if (void *str = newString(m.c_str())) return str;
        }
        return r;
    }
    // otherwise mark the raw text first, so the line is built from it
    if (mSetText) {
        std::string m = markedRoll(a, "");
        if (!m.empty()) {
            if (void *str = newString(m.c_str())) {
                void *args[1] = {str};
                invoke(mSetText, a, args);
            }
        }
    }
    void *r = orig_CalcProcessed(a, b, c, d, e, f, g, h);
    logChatLine(a, r);
    return r;
}

void hookChat() {
    void *k = findClass("CChatTextWrapper");
    if (!k) {
        LOGW("addons: chat hook: CChatTextWrapper not found");
        return;
    }
    oChatText = instOff(k, "m_theText");
    oChatName = instOff(k, "m_theName");
    oChatProcessed = instOff(k, "m_processedText");
    oChatChannel = instOff(k, "m_textChannel");
    mSetProcessed = findMethod(k, "SetProcessedText", 1);
    mSetText = findMethod(k, "SetText", 1);
    const void *calc = findMethod(k, "CalcProcessedText", -1);
    std::string ret = calc ? typeName(gA.method_get_return_type(calc)) : "";
    gCalcReturnsString = ret == "System.String";
    std::string sig;
    for (uint32_t i = 0; calc && i < gA.method_get_param_count(calc); i++)
        sig += (i ? ", " : "") + typeName(gA.method_get_param(calc, i));
    void *code = calc ? *reinterpret_cast<void *const *>(calc) : nullptr;
    bool ok = code && oChatText && gA.method_get_param_count(calc) <= 6 &&
              hookFunction(code, (void *) my_CalcProcessed, (void **) &orig_CalcProcessed, "CalcProcessedText");
    LOGI("addons: chat hook %s CChatTextWrapper.CalcProcessedText(%s) %s (text 0x%zx name 0x%zx shown 0x%zx set-text %d)",
         ret.c_str(), sig.c_str(), ok ? "ok" : "FAILED", oChatText, oChatName, oChatProcessed, mSetText ? 1 : 0);
}

// Per player: 3 = a monster is on them, 2 = on them but someone is within 10% of taking it,
// 1 = not on them but within 10% of pulling it, 0 = nothing; plus how many monsters are on them.
struct AggroState { int state = 0, count = 0; };

// Game thread only. Keep lifecycle maintenance independent of which panels are visible.
void maintainAggro(void *g, void *pl) {
    static void *previous = nullptr;
    static int lastZone = 0, lastId = 0;
    static double next = 0;
    void *data = pl && gAd.cData ? at<void *>(pl, gAd.cData) : nullptr;
    int zone = data && gAd.dZone ? at<int32_t>(data, gAd.dZone) : 0;
    int id = data && gAd.dServerId ? at<int32_t>(data, gAd.dServerId) : 0;
    double now = nowSec();
    if ((!pl && !config().addonAggro) || (previous && (previous != pl || zone != lastZone || id != lastId))) {
        std::lock_guard<std::mutex> l(gAggroLock);
        gAggro.clear();
        gPlayerLevels.clear();
        gMobLevels.clear();
        next = 0;
    }
    previous = pl;
    lastZone = zone;
    lastId = id;
    if (now < next) return;
    next = now + 0.25;
    std::map<int, int> mobs, players;
    std::set<int> idle;
    void *list = pl && gAd.gMobs && gAd.nId ? at<void *>(g, gAd.gMobs) : nullptr;
    if (list) {
        for (int i = 0, n = listCount(list); i < n && i < 1500; ++i) {
            void *e = listItem(list, i);
            if (!e) continue;
            int key = at<int32_t>(e, gAd.nId);
            mobs[key] = gAd.nLevel ? at<int32_t>(e, gAd.nLevel) : 0;
            if ((gAd.nCombat && !at<bool>(e, gAd.nCombat)) ||
                (gAd.nCurHp && gAd.nMaxHp && at<int32_t>(e, gAd.nMaxHp) > 0 && at<int32_t>(e, gAd.nCurHp) <= 0))
                idle.insert(key);
        }
    }
    if (void *pcs = pl && gAd.gPcs && gAd.pId && gAd.pLevel ? at<void *>(g, gAd.gPcs) : nullptr)
        for (int i = 0, n = listCount(pcs); i < n && i < 1000; ++i)
            if (void *pc = listItem(pcs, i)) players[at<int32_t>(pc, gAd.pId)] = at<int32_t>(pc, gAd.pLevel);
    std::lock_guard<std::mutex> l(gAggroLock);
    gMobLevels.swap(mobs);
    gPlayerLevels.swap(players);
    for (auto it = gAggro.begin(); it != gAggro.end();) {
        auto &m = it->second;
        bool inactive = !pl || (list && ((listCount(list) <= 1500 && !gMobLevels.count(it->first)) || idle.count(it->first)));
        if (!inactive) m.inactiveSince = 0;
        else if (!m.inactiveSince) m.inactiveSince = now;
        if ((inactive && now - m.inactiveSince >= 2.0 && now - m.touched >= 2.0) ||
            (m.lostFrom >= 0 && now - m.lostAt >= 2.0) ||
            ((!list || m.target < 0) && now - m.touched > 90))
            it = gAggro.erase(it);
        else ++it;
    }
}

std::map<int, AggroState> aggroStates() {
    double now = nowSec();
    std::map<int, AggroState> out;
    std::unique_lock<std::mutex> l(gAggroLock);
    for (auto &entry : gAggro) {
        auto &m = entry.second;
        if (m.target >= 0) {
            double h = std::max(1.0, m.threat[m.target]), top = 0;
            for (auto &t : m.threat) {
                if (t.first == m.target) continue;
                top = std::max(top, t.second);
                if (t.second >= 0.9 * 1.1 * h) out[t.first].state = std::max(out[t.first].state, 1);
            }
            AggroState &s = out[m.target];
            s.state = std::max(s.state, top >= 0.9 * 1.1 * h ? 2 : 3);
            s.count++;
        }
    }
    // accuracy log: how many announced switches the estimate saw coming
    if (config().debugFiles && gSwitches != gAccuracyLast && now - gAccuracyWritten > 30) {
        gAccuracyWritten = now;
        gAccuracyLast = gSwitches;
        char b[256];
        snprintf(b, sizeof(b), "target switches seen %d\npredicted (new target past 1.1x) %d (%.0f%%)\n"
                               "warned (yellow or better first) %d (%.0f%%)\n", gSwitches, gSwitchPredicted,
                 gSwitches ? 100.0 * gSwitchPredicted / gSwitches : 0.0, gSwitchWarned,
                 gSwitches ? 100.0 * gSwitchWarned / gSwitches : 0.0);
        l.unlock();
        writeFile(path("aggro_accuracy.txt"), b);
    }
    return out;
}

// One monster, seen from you (for its nameplate): 3 it's on you, 2 on you but someone is close to
// taking it, 1 on someone else but you're close to pulling it, 4 on someone else, 0 not fighting.
int aggroForMe(int mobId, int myId) {
    std::lock_guard<std::mutex> l(gAggroLock);
    auto it = gAggro.find(mobId);
    if (it == gAggro.end() || it->second.target < 0) return 0;
    MobAggro &m = it->second;
    double h = std::max(1.0, m.threat[m.target]);
    if (m.target == myId) {
        double top = 0;
        for (auto &t : m.threat) if (t.first != myId) top = std::max(top, t.second);
        return top >= 0.9 * 1.1 * h ? 2 : 3;
    }
    auto mine = m.threat.find(myId);
    return (mine != m.threat.end() && mine->second >= 0.9 * 1.1 * h) ? 1 : 4;
}

// "T|state|count" after a party / raid frame's "R" line
void appendAggro(std::string &out, const std::map<int, AggroState> &st, int id) {
    auto it = st.find(id);
    if (it == st.end()) return;
    const auto &s = it->second;
    if (!s.state && !s.count) return;
    char b[32];
    snprintf(b, sizeof(b), "T|%d|%d\n", s.state, s.count);
    out += b;
}

// ---- snapshot ---------------------------------------------------------------------------------
std::mutex gSnapLock;
std::string gPlates, gMeter;
double gPlatesAt = 0;

struct Mat { float m[16]; };  // Unity Matrix4x4: column-major (m00 m10 m20 m30 m01 ...)
bool matrixOf(const void *getter, void *cam, Mat &out) {
    void *boxed = invoke(getter, cam);
    if (!boxed) return false;
    memcpy(out.m, gA.object_unbox(boxed), sizeof(out.m));
    return true;
}
void mul(const Mat &a, const float v[4], float o[4]) {
    for (int r = 0; r < 4; r++) o[r] = a.m[r] * v[0] + a.m[4 + r] * v[1] + a.m[8 + r] * v[2] + a.m[12 + r] * v[3];
}

// Time, not frames: at 180 fps "every 60 frames" would be three times a second.
bool due(double &next, double every) {
    double now = nowSec();
    if (now < next) return false;
    next = now + every;
    return true;
}

// ---- our own thread ----------------------------------------------------------------------------
// The game's main thread is what limits the frame rate, so only what has to happen there does: calling
// the game, and copying raw values out of it. Everything after that (screen positions, effect filters and
// timers, aggro, the meter, the text for the overlay, files) runs on this thread.
// Rule: nothing handed over may point at the game's objects; they can be gone a moment later.
struct Text { uint32_t at = 0, len = 0; };  // characters in the Input's `text`
struct EffectIn {
    uint64_t key = 0;  // this owner, this effect, this expiry stamp
    double expiry = 0, duration = 0, amount = 0;
    int type = -1, icon = -1;
    Text name;
};
struct Entity {  // a nameplate, or a party / raid frame
    char kind = 0;                     // plates: 'E' enemy, 'N' NPC, 'F' player; frames: 'M' you, 'P' member, 'R' raid
    float pos[3] = {0, 0, 0};          // plates: where the game puts the name
    float hp = -1, energy = -1, d2 = 0;  // d2: raid, distance from you squared
    int level = 0, cls = -1, id = -1;
    bool combat = false, target = false, inRange = false;
    const std::string *mobName = nullptr;  // gMobNames entry
    Text name;
    uint32_t effects = 0, effectCount = 0;  // in the Input's `effects`
};
struct Input {
    bool known = false, uiOpen = false, haveMe = false, raid = false;
    Mat V, P;
    float me[3] = {0, 0, 0}, maxD = 0, raidRange = 0;
    int myId = -1;
    double clocks[3] = {-1, -1, -1}, serverNow = -1;
    std::vector<int> party;
    std::vector<Entity> entities;
    std::vector<EffectIn> effects;
    std::vector<uint16_t> text;

    void clear() {  // keeps the memory: these are reused every frame
        known = uiOpen = haveMe = raid = false;
        myId = -1;
        clocks[0] = clocks[1] = clocks[2] = serverNow = -1;
        party.clear();
        entities.clear();
        effects.clear();
        text.clear();
    }
};

std::mutex gJobLock;                    // held only to hand something over
std::condition_variable gJobReady;
Input gPlatesNext, gPartyNext;          // the newest input waiting; an older one not yet started is replaced
bool gPlatesWaiting = false, gPartyWaiting = false, gMeterWaiting = false, gWorkerIdle = false;
std::vector<std::function<void()>> gTasks;  // one-off work, in order
std::atomic<int> gVersion{0};           // goes up when the plates, frames or meter are worked out again
std::atomic<int64_t> gWorkNs{0};        // time spent in runJobs since the last report

void postTask(std::function<void()> f) {
    std::lock_guard<std::mutex> l(gJobLock);
    gTasks.push_back(std::move(f));
}

void handOver(Input &in, Input &next, bool &waiting) {
    std::lock_guard<std::mutex> l(gJobLock);
    std::swap(in, next);
    waiting = true;
}

Text copyText(Input &in, void *s) {  // System.String, same limits as monoString
    Text t;
    int32_t len = s ? at<int32_t>(s, 0x10) : 0;
    if (len <= 0 || len > 200) return t;
    const uint16_t *c = &at<uint16_t>(s, 0x14);
    t.at = (uint32_t) in.text.size();
    t.len = (uint32_t) len;
    in.text.insert(in.text.end(), c, c + len);
    return t;
}
std::string textOf(const Input &in, Text t) { return t.len ? utf8(&in.text[t.at], (int) t.len) : std::string(); }

// Game thread: the clocks effect expiry stamps are measured with.
void readClocks(void *pl, double out[3]) {
    if (void *b = gAd.unityRealtime ? invoke(gAd.unityRealtime, nullptr) : nullptr)
        out[0] = *reinterpret_cast<float *>(gA.object_unbox(b));
    if (void *b = gAd.unityTime ? invoke(gAd.unityTime, nullptr) : nullptr)
        out[1] = *reinterpret_cast<float *>(gA.object_unbox(b));
    if (pl && gAd.cController && gAd.ctrlNet && gAd.netTime) {
        void *ctrl = at<void *>(pl, gAd.cController);
        void *net = ctrl ? at<void *>(ctrl, gAd.ctrlNet) : nullptr;
        if (void *b = net ? invoke(gAd.netTime, net) : nullptr) out[2] = *reinterpret_cast<double *>(gA.object_unbox(b));
    }
}

// Game thread: copy a List<CCharacterStatusEffect>.
void copyEffects(Input &in, Entity &to, void *list, void *owner, int most) {
    to.effects = (uint32_t) in.effects.size();
    if (!gAd.seTpl) return;
    for (int i = 0, n = listCount(list); i < n && i < most; i++) {
        void *se = listItem(list, i);
        void *tpl = se ? at<void *>(se, gAd.seTpl) : nullptr;
        if (!tpl) continue;
        void *lvl = gAd.seLevel ? at<void *>(se, gAd.seLevel) : nullptr;
        EffectIn e;
        e.expiry = gAd.seExpiry ? at<double>(se, gAd.seExpiry) : 0;
        e.duration = (lvl && gAd.lvlDuration) ? at<double>(lvl, gAd.lvlDuration) : 0;
        e.amount = (lvl && gAd.lvlAmount) ? at<double>(lvl, gAd.lvlAmount) : 0;
        e.key = (uint64_t) (uintptr_t) owner * 1000003u ^ (uint64_t) (uintptr_t) tpl * 31u ^
                (uint64_t) (int64_t) (e.expiry * 10);
        e.type = gAd.tplType ? at<int32_t>(tpl, gAd.tplType) : -1;
        e.icon = gAd.tplIcon ? at<int32_t>(tpl, gAd.tplIcon) : -1;
        e.name = copyText(in, gAd.tplName ? at<void *>(tpl, gAd.tplName) : nullptr);
        in.effects.push_back(e);
    }
    to.effectCount = (uint32_t) in.effects.size() - to.effects;
}

// ---- the game's own name labels ---------------------------------------------------------------
// Where a plate replaces a name, the game's label is hidden with its own setter
// (CMD5_Model.set_FloatyLabelActive). Models are only ever touched while they're in the game's
// current lists, so a model the game has thrown away is never called.
std::set<void *> gHiddenLabels;
void wantIcon(int id);

// ---- effect filters (Addons settings: which effects show) ---------------------------------------
// Download/ShaderFx/addon_effects_plates.txt / addon_effects_party.txt: "effect name <tab> 1|0", the
// player's own choices from the effect list. Anything not listed: shown unless it's permanent
// (duration <= 0: armour sets, mounts, pets, passive auras) or lasts more than 30 minutes.
struct EffectFilter {
    const char *file;
    long mtime = -2;
    std::map<std::string, bool> choice;
};
EffectFilter gFilterPlates{"addon_effects_plates.txt"}, gFilterParty{"addon_effects_party.txt"};

void refreshFilter(EffectFilter &f) {
    long m = mtimeOf(path(f.file));
    if (m == f.mtime) return;
    f.mtime = m;
    f.choice.clear();
    std::string s;
    if (!readFile(path(f.file), s)) return;
    size_t pos = 0;
    while (pos < s.size()) {
        size_t e = s.find('\n', pos);
        std::string line = s.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        pos = e == std::string::npos ? s.size() : e + 1;
        size_t tab = line.rfind('\t');
        if (tab == std::string::npos || tab + 1 >= line.size()) continue;
        f.choice[line.substr(0, tab)] = line[tab + 1] == '1';
    }
}

// "Only my spells": the effects your own skills apply. icons/status/skills.txt (skill id <tab>
// effect name, from the game's skill list) + your character's skills (CCharacter.m_Skills).
std::set<std::string> gMyEffects;
bool gMyEffectsKnown = false;

// on: 0 an enemy nameplate, 1 a player nameplate, 2 a party / raid frame
bool effectShown(const EffectFilter &f, const std::string &name, double duration, int on) {
    bool mineOnly = on == 2 ? config().addonPartyMine.load()
                  : on == 1 ? config().addonPlatesMine.load() : config().addonPlatesMineEnemies.load();
    if (mineOnly && gMyEffectsKnown && !gMyEffects.count(name)) return false;
    auto it = f.choice.find(name);
    if (it != f.choice.end()) return it->second;
    return duration > 0 && duration <= 1800;
}

void setGameLabel(void *model, bool on) {
    if (!model || !gAd.labelActive) return;
    void *args[1] = {&on};
    invoke(gAd.labelActive, model, args);
}

// Show again every hidden label not in `keep` (sorted), if its model is still in the game's lists.
void restoreGameLabels(void *g, const std::vector<void *> &keep) {
    auto kept = [&](void *model) { return std::binary_search(keep.begin(), keep.end(), model); };
    if (std::all_of(gHiddenLabels.begin(), gHiddenLabels.end(), kept)) return;  // nearly every frame
    std::set<void *> current;  // models the game currently has
    auto collect = [&](size_t listOff, size_t charOff) {
        void *list = (g && listOff) ? at<void *>(g, listOff) : nullptr;
        for (int i = 0, n = listCount(list); i < n && i < 2000; i++) {
            void *e = listItem(list, i);
            void *ch = (e && charOff) ? at<void *>(e, charOff) : nullptr;
            void *model = (ch && gAd.cModel) ? at<void *>(ch, gAd.cModel) : nullptr;
            if (model) current.insert(model);
        }
    };
    collect(gAd.gMobs, gAd.nMobData);
    collect(gAd.gPcs, gAd.pFull);
    for (auto it = gHiddenLabels.begin(); it != gHiddenLabels.end();) {
        if (kept(*it)) { ++it; continue; }
        if (current.count(*it) && alive(at<void *>(*it, gAd.mLabelTr))) setGameLabel(*it, true);
        it = gHiddenLabels.erase(it);
    }
}

// Reuse the projection already read for labels, even when the fog effect
// runs on a different thread. No managed pointers leave the Unity thread.
static bool projectionRead=false;
static void publishCamera(const Mat &p) {
    auto clip=perspectiveClip(p.m);
    if (!clip.nearZ) return;
    std::lock_guard<std::mutex> guard(cameraLock);
    sceneCamera={clip,nowSec()};
    projectionRead=true;
}
static void readCameraWithoutLabels() {
    static size_t off=instOff(gKG,"m_gameCamera");
    static const void *getter=findMethod(findClassIn("UnityEngine.CoreModule.dll","UnityEngine","Camera"),
                                         "get_projectionMatrix",0);
    void *g=staticObj(fGInst);
    void *cam=g && off ? at<void *>(g,off) : nullptr;
    Mat p;
    if (getter && cam && matrixOf(getter,cam,p)) publishCamera(p);
}
bool projectPoint(const Input &in, const float *pos, float up, float maxD, float &sx, float &sy, float &dist) {
    float dx = in.haveMe ? pos[0] - in.me[0] : 0, dz = in.haveMe ? pos[2] - in.me[2] : 0;
    dist = sqrtf(dx * dx + dz * dz);
    if (dist > maxD) return false;
    float w[4] = {pos[0], pos[1] + up, pos[2], 1}, c[4], clip[4];
    mul(in.V, w, c);
    mul(in.P, c, clip);
    if (clip[3] <= 0.1f) return false;  // behind the camera
    float nx = clip[0] / clip[3], ny = clip[1] / clip[3];
    if (nx < -1.1f || nx > 1.1f || ny < -1.1f || ny > 1.1f) return false;
    sx = (nx + 1) * 0.5f;
    sy = 1 - (ny + 1) * 0.5f;
    return true;
}

// Game thread: copy what the nameplates need, and hide the names they replace.
void readPlates(void *g) {
    PerfScope perf(kPerfPlates);
    static Input in;
    in.clear();
    auto finish = [&]() { handOver(in, gPlatesNext, gPlatesWaiting); };
    if (!gAd.ok || !g) return finish();
    void *gui = staticObj(gAd.guiInst);
    void *open = (gui && gAd.uiOpen) ? invoke(gAd.uiOpen, gui) : nullptr;
    in.uiOpen = open && *reinterpret_cast<bool *>(gA.object_unbox(open));
    void *cam = at<void *>(g, gAd.gCamera);
    if (in.uiOpen || !cam || !matrixOf(gAd.viewM, cam, in.V) || !matrixOf(gAd.projM, cam, in.P)) return finish();
    in.known = true;
    if (zoneFogActive) publishCamera(in.P);
    void *player = gAd.gPlayer ? at<void *>(g, gAd.gPlayer) : nullptr;
    if (void *boxed = player ? invoke(gAd.getPos, player) : nullptr) {
        memcpy(in.me, gA.object_unbox(boxed), sizeof(in.me));
        in.haveMe = true;
    }
    const float maxD = in.maxD = config().addonPlateDistance.load();
    if (config().aggroPlates && player) {  // for the aggro colours: your character's server id
        void *myData = gAd.cData ? at<void *>(player, gAd.cData) : nullptr;
        if (myData && gAd.dServerId) in.myId = (int) at<uint32_t>(myData, gAd.dServerId);
    }
    readClocks(player, in.clocks);
    // your target: your character's own m_characterTarget (CGame._currentTarget as a fallback)
    void *target = (player && gAd.cTarget) ? at<void *>(player, gAd.cTarget) : nullptr;
    if (!target && gAd.gTarget) target = at<void *>(g, gAd.gTarget);
    void *targetBasic = (target && gAd.npcBasic) ? at<void *>(target, gAd.npcBasic) : nullptr;
    // where the game draws this character's own name: its floaty label's world position.
    // Only characters the game has built (and is drawing) have one.
    bool hide = config().addonHideGameNames.load();
    static std::vector<void *> plated;
    plated.clear();
    auto labelPos = [&](void *ch, float out[3]) {
        if (!ch || !gAd.cModel || !gAd.mLabelTr || !gAd.trPos) return false;
        void *model = at<void *>(ch, gAd.cModel);
        if (!model) return false;
        void *tr = at<void *>(model, gAd.mLabelTr);
        if (!alive(tr)) return false;
        void *boxed = invoke(gAd.trPos, tr);
        if (!boxed) return false;
        memcpy(out, gA.object_unbox(boxed), sizeof(float) * 3);
        if (hide) {  // our plate replaces the game's name: hide its label (it comes back when we stop)
            plated.push_back(model);
            if (gAd.mLabelOn && at<bool>(model, gAd.mLabelOn)) setGameLabel(model, false);
            gHiddenLabels.insert(model);
        }
        return true;
    };
    auto tooFar = [&](const float *p) {  // cheap distance check before asking the game for anything
        float dx = p[0] - in.me[0], dz = p[2] - in.me[2];
        return in.haveMe && dx * dx + dz * dz > maxD * maxD;
    };
    if (void *pl = gAd.gParty ? at<void *>(g, gAd.gParty) : nullptr)
        for (int i = 0, n = listCount(pl); i < n && i < 20; i++)
            if (void *m = listItem(pl, i)) in.party.push_back(gAd.sId ? at<int32_t>(m, gAd.sId) : -1);
    // debug_files=1: every known mob with its raw values, every 5 s (addons_status.txt)
    static double nextDebug = 0;
    if (config().debugFiles) {
        if (void *boxed = player && gAd.serverTime ? invoke(gAd.serverTime, player) : nullptr)
            in.serverNow = *reinterpret_cast<double *>(gA.object_unbox(boxed));
    }
    if (config().debugFiles && nowSec() >= nextDebug) {
        nextDebug = nowSec() + 5;
        char buf[320];
        std::string dbg = "# name | opinion | hp cur/max | level | combat | dist m | screen x,y | conv | aggro | icons | built | locked\n";
        if (void *list = at<void *>(g, gAd.gMobs)) {
            for (int i = 0, n = listCount(list); i < n && i < 400; i++) {
                void *e = listItem(list, i);
                if (!e) continue;
                float sx = -1, sy = -1, d = -1;
                if (!projectPoint(in, &at<float>(e, gAd.nPos), 2.3f, 1e9f, sx, sy, d)) { sx = sy = -1; }
                void *icons = gAd.nIcons ? at<void *>(e, gAd.nIcons) : nullptr;
                snprintf(buf, sizeof(buf), "%s | %d | %d/%d | %d | %d | %.0f | %.2f,%.2f | %d | %.1f | %d | %d | %d\n",
                         mobNameFor(g, gAd.nTpl ? at<int32_t>(e, gAd.nTpl) : 0).c_str(), at<int32_t>(e, gAd.nOpinion),
                         at<int32_t>(e, gAd.nCurHp), at<int32_t>(e, gAd.nMaxHp), at<int32_t>(e, gAd.nLevel),
                         (int) at<bool>(e, gAd.nCombat), d, sx, sy, gAd.nConv ? at<int32_t>(e, gAd.nConv) : -9,
                         gAd.nAggro ? at<float>(e, gAd.nAggro) : -9.f, icons ? listCount(icons) : -1,
                         (int) (gAd.nMobData && at<void *>(e, gAd.nMobData) != nullptr),
                         gAd.nLocked ? at<int32_t>(e, gAd.nLocked) : -9);
                dbg += buf;
            }
        }
        postTask([dbg] {
            if (gEffectDebug.size() > 6000) gEffectDebug.erase(0, gEffectDebug.size() - 6000);
            writeFile(path("addons_status.txt"), dbg + "\n# effects (wall time, expiry stamp, server clock, duration, left)\n" +
                                                 gEffectDebug);
            gEffectDebug.clear();
        });
    }
    // mobs and NPCs
    if (void *list = at<void *>(g, gAd.gMobs)) {
        const bool npcs = config().addonPlatesNpcs;
        for (int i = 0, n = listCount(list); i < n && i < 1500; i++) {
            void *e = listItem(list, i);
            if (!e) continue;
            int cur = gAd.nCurHp ? at<int32_t>(e, gAd.nCurHp) : 0, mx = gAd.nMaxHp ? at<int32_t>(e, gAd.nMaxHp) : 0;
            // m_opinion is 0 for everything; NPCs you can talk to have a conversation id, mobs have -1
            int level = gAd.nLevel ? at<int32_t>(e, gAd.nLevel) : 0;
            // level 0 = pets, chests and other non-combat things: never an enemy bar
            bool enemy = (gAd.nConv ? at<int32_t>(e, gAd.nConv) < 0 : true) && level > 0;
            if (!enemy && !npcs) continue;
            if (mx > 0 && cur <= 0) continue;  // dead
            if (tooFar(&at<float>(e, gAd.nPos))) continue;
            Entity p;
            void *built = gAd.nMobData ? at<void *>(e, gAd.nMobData) : nullptr;
            if (!labelPos(built, p.pos)) continue;  // not drawn by the game right now
            p.kind = enemy ? 'E' : 'N';
            p.hp = mx > 0 ? std::min(1.0f, std::max(0.0f, (float) cur / mx)) : -1.0f;
            p.mobName = &mobNameFor(g, gAd.nTpl ? at<int32_t>(e, gAd.nTpl) : 0);
            p.level = level;
            p.id = gAd.nId ? at<int32_t>(e, gAd.nId) : -1;
            p.combat = gAd.nCombat && at<bool>(e, gAd.nCombat);
            p.target = e == targetBasic || built == target;
            if (enemy) {
                void *fx = gAd.nEffects ? at<void *>(e, gAd.nEffects) : nullptr;
                if (listCount(fx) == 0 && gAd.cEffects) fx = at<void *>(built, gAd.cEffects);
                copyEffects(in, p, fx, e, 40);
            }
            in.entities.push_back(p);
        }
    }
    // other players
    void *pcs = config().addonPlatesPlayers ? at<void *>(g, gAd.gPcs) : nullptr;
    for (int i = 0, n = listCount(pcs); i < n && i < 500; i++) {
        void *e = listItem(pcs, i);
        if (!e || tooFar(&at<float>(e, gAd.pPos))) continue;
        Entity p;
        void *full = gAd.pFull ? at<void *>(e, gAd.pFull) : nullptr;
        if (!labelPos(full, p.pos)) continue;
        p.kind = 'F';
        p.id = gAd.pId ? at<int32_t>(e, gAd.pId) : -1;
        p.hp = gAd.pPct ? std::min(100, std::max(0, at<int32_t>(e, gAd.pPct))) / 100.0f : -1.0f;
        p.name = copyText(in, gAd.pName ? at<void *>(e, gAd.pName) : nullptr);
        p.level = gAd.pLevel ? at<int32_t>(e, gAd.pLevel) : 0;
        p.combat = gAd.pCombat && at<bool>(e, gAd.pCombat);
        p.target = full == target;
        p.cls = gAd.pClass ? at<int32_t>(e, gAd.pClass) : -1;
        if (gAd.pEffects) copyEffects(in, p, at<void *>(e, gAd.pEffects), e, 60);
        in.entities.push_back(p);
    }
    std::sort(plated.begin(), plated.end());
    restoreGameLabels(g, plated);  // names we hid but no longer cover (out of range, dead, ...) come back
    finish();
}

// Our thread: an entity's effects as overlay lines "tag|type|seconds left|duration|amount|icon id|name"
// (tag 'A' = on a nameplate, 'B' = on a party / raid frame), through that addon's effect filter.
void writeEffects(const Input &in, const Entity &of, std::string &out, char tag) {
    const bool enemy = of.kind == 'E';
    const EffectFilter &filter = tag == 'B' ? gFilterParty : gFilterPlates;
    for (int c = 0; c < 3; c++) gClocks[c] = in.clocks[c];
    for (uint32_t i = 0, shown = 0; i < of.effectCount && (!enemy || shown < 8); i++) {
        const EffectIn &e = in.effects[of.effects + i];
        std::string name = textOf(in, e.name);
        if (!effectShown(filter, name, e.duration, tag == 'B' ? 2 : enemy ? 0 : 1)) continue;
        // Permanent ones (if switched on) have no countdown. A refresh changes the expiry stamp and restarts it.
        double left = 0;
        if (e.duration > 0) {
            left = effectLeft(e.key, e.expiry, e.duration);
            if (left < -0.5) continue;  // already over
        }
        char b[260];
        if (enemy && config().debugFiles) {
            snprintf(b, sizeof(b), "%.1f expiry %.2f server %.2f dur %.1f left %.1f\n", nowSec(), e.expiry, in.serverNow,
                     e.duration, left);
            gEffectDebug += b;
        }
        auto tn = gEffectTypes.find(e.type);
        snprintf(b, sizeof(b), "%c|%s|%.1f|%.1f|%.2f|%d|%s\n", tag, tn == gEffectTypes.end() ? "" : tn->second.c_str(),
                 std::max(0.0, left), e.duration, e.amount, e.icon, name.c_str());
        out += b;
        wantIcon(e.icon);
        shown++;
    }
}

// Our thread: the nameplate lines for the overlay.
void writePlates(const Input &in) {
    PerfScope perf(kPerfPlates);
    std::string out = in.uiOpen ? "U|1\n" : "";
    char buf[320];
    if (in.known) for (const Entity &p : in.entities) {
        float sx, sy, d;
        if (!projectPoint(in, p.pos, 0, in.maxD, sx, sy, d)) continue;
        char kind = p.kind;
        if (kind == 'F' && std::find(in.party.begin(), in.party.end(), p.id) != in.party.end()) kind = 'G';
        snprintf(buf, sizeof(buf), "P|%c|%.4f|%.4f|%.1f|%.3f|%d|%d|%d|%s|%s\n", kind, sx, sy, d, p.hp, p.level,
                 (int) p.combat, (int) p.target, p.mobName ? "" : classTypeName(p.cls).c_str(),  // mobs: no class
                 p.mobName ? p.mobName->c_str() : textOf(in, p.name).c_str());
        out += buf;
        if (p.kind == 'E' && config().aggroPlates && in.myId >= 0 && gAd.nId) {  // "Q|state": is this monster on you?
            if (int st = aggroForMe(p.id, in.myId)) {
                snprintf(buf, sizeof(buf), "Q|%d\n", st);
                out += buf;
            }
        }
        writeEffects(in, p, out, 'A');
    }
    std::lock_guard<std::mutex> l(gSnapLock);
    gPlates.swap(out);
    gPlatesAt = nowSec();
}

// ---- party frames (healing) -------------------------------------------------------------------
// "R|me|class|level|health 0..1|energy 0..1 (-1 unknown)|in range|in combat|name" for you and each
// party member, each followed by its timed effects "B|type|left|duration|amount|icon id|name".
// Permanent effects (duration <= 0: armour sets, mounts, pets, passive auras) are left out.
std::string gParty;

// Game thread: copy what the party / raid frames need.
void readParty(void *g) {
    PerfScope perf(kPerfParty);
    static Input in;
    in.clear();
    void *pl = (g && gAd.gPlayer) ? at<void *>(g, gAd.gPlayer) : nullptr;
    void *myData = (pl && gAd.cData) ? at<void *>(pl, gAd.cData) : nullptr;
    uint32_t myId = (myData && gAd.dServerId) ? at<uint32_t>(myData, gAd.dServerId) : 0;
    Text myName = copyText(in, (myData && gAd.dName) ? at<void *>(myData, gAd.dName) : nullptr);
    void *party = gAd.gParty ? at<void *>(g, gAd.gParty) : nullptr;
    int members = listCount(party);
    readClocks(pl, in.clocks);
    if (pl && (members > 0 || config().addonPartySolo || config().addonRaid)) {  // you first
        void *det = (myData && gAd.dDetails) ? at<void *>(myData, gAd.dDetails) : nullptr;
        int hp = det && gAd.hHealth ? at<int32_t>(det, gAd.hHealth) : 0, mhp = det && gAd.hMaxHealth ? at<int32_t>(det, gAd.hMaxHealth) : 0;
        int en = det && gAd.hEnergy ? at<int32_t>(det, gAd.hEnergy) : 0, men = det && gAd.hMaxEnergy ? at<int32_t>(det, gAd.hMaxEnergy) : 0;
        Entity m;
        m.kind = 'M';
        m.id = (int) myId;
        m.cls = myData && gAd.dClass ? at<int32_t>(myData, gAd.dClass) : -1;
        m.hp = mhp > 0 ? std::min(1.0f, (float) hp / mhp) : -1.0f;
        m.energy = men > 0 ? std::min(1.0f, (float) en / men) : -1.0f;
        m.combat = gAd.cCombat && at<bool>(pl, gAd.cCombat);
        m.name = myName;
        if (gAd.cEffects) copyEffects(in, m, at<void *>(pl, gAd.cEffects), pl, 60);
        in.entities.push_back(m);
    }
    if (void *boxed = pl && gAd.getPos ? invoke(gAd.getPos, pl) : nullptr) {
        memcpy(in.me, gA.object_unbox(boxed), sizeof(in.me));
        in.haveMe = true;
    }
    auto distance2 = [&](void *pc) {
        const float *p = &at<float>(pc, gAd.pPos);
        float dx = p[0] - in.me[0], dz = p[2] - in.me[2];
        return dx * dx + dz * dz;
    };
    auto percent = [&](void *pc) {
        return gAd.pPct ? std::min(100, std::max(0, at<int32_t>(pc, gAd.pPct))) / 100.0f : -1.0f;
    };
    if (config().addonRaid && in.haveMe) {  // raid mode: every player around you (writeRaid picks who gets a frame)
        in.raid = true;
        in.raidRange = config().addonRaidRange.load();
        const float keep = in.raidRange + 5.0f, range = gAd.selectDist > 0 ? (float) gAd.selectDist : 20.0f;
        void *pcs = gAd.gPcs && gAd.pPos && gAd.pId ? at<void *>(g, gAd.gPcs) : nullptr;
        for (int i = 0, n = listCount(pcs); i < n && i < 1000; i++) {
            void *pc = listItem(pcs, i);
            if (!pc) continue;
            Entity m;
            m.d2 = distance2(pc);
            if (!(m.d2 <= keep * keep)) continue;
            m.kind = 'R';
            m.id = at<int32_t>(pc, gAd.pId);
            if (myId && (uint32_t) m.id == myId) continue;
            m.cls = gAd.pClass ? at<int32_t>(pc, gAd.pClass) : -1;
            m.level = gAd.pLevel ? at<int32_t>(pc, gAd.pLevel) : 0;
            m.hp = percent(pc);
            m.inRange = m.d2 <= range * range;
            m.combat = gAd.pCombat && at<bool>(pc, gAd.pCombat);
            m.name = copyText(in, gAd.pName ? at<void *>(pc, gAd.pName) : nullptr);
            if (gAd.pEffects) copyEffects(in, m, at<void *>(pc, gAd.pEffects), pc, 60);
            in.entities.push_back(m);
        }
        return handOver(in, gPartyNext, gPartyWaiting);
    }
    auto isMyName = [&](Text t) {
        return t.len && t.len == myName.len && std::equal(&in.text[t.at], &in.text[t.at] + t.len, &in.text[myName.at]);
    };
    for (int i = 0; i < members && i < 12; i++) {
        void *e = listItem(party, i);
        if (!e) continue;
        Entity m;
        m.kind = 'P';
        m.id = gAd.sId ? at<int32_t>(e, gAd.sId) : -1;
        m.name = copyText(in, gAd.sName ? at<void *>(e, gAd.sName) : nullptr);
        if ((myId && (uint32_t) m.id == myId) || isMyName(m.name)) continue;  // that's you
        void *pc = gAd.sLink ? at<void *>(e, gAd.sLink) : nullptr;  // in the world near you, or null
        if (pc) m.hp = percent(pc);
        float range = gAd.selectDist > 0 ? (float) gAd.selectDist : 40.0f;  // the game's selection range
        m.inRange = pc && in.haveMe && gAd.pPos && distance2(pc) < range * range;
        m.cls = gAd.pClass ? at<int32_t>(e, gAd.pClass) : -1;
        m.level = gAd.sLevel ? at<int32_t>(e, gAd.sLevel) : 0;
        m.combat = pc && gAd.pCombat && at<bool>(pc, gAd.pCombat);
        if (pc && gAd.pEffects) copyEffects(in, m, at<void *>(pc, gAd.pEffects), pc, 60);
        in.entities.push_back(m);
    }
    handOver(in, gPartyNext, gPartyWaiting);
}

// Our thread: the party / raid frame lines for the overlay.
void writeParty(const Input &in) {
    PerfScope perf(kPerfParty);
    std::string out = in.raid ? "G|1\n" : "";
    std::map<int, AggroState> aggro;
    if (config().aggroParty) aggro = aggroStates();
    auto write = [&](const Entity &m) {
        char buf[320];
        if (m.kind == 'M')
            snprintf(buf, sizeof(buf), "R|1|%s|%d|%.3f|%.3f|1|%d|-1|%s\n", classTypeName(m.cls).c_str(), 0, m.hp, m.energy,
                     (int) m.combat, textOf(in, m.name).c_str());
        else
            snprintf(buf, sizeof(buf), "R|0|%s|%d|%.3f|-1|%d|%d|%d|%s\n", classTypeName(m.cls).c_str(), m.level, m.hp,
                     (int) m.inRange, (int) m.combat, m.id, textOf(in, m.name).c_str());
        out += buf;
        appendAggro(out, aggro, m.id);
        writeEffects(in, m, out, 'B');
    };
    std::vector<const Entity *> near;     // raid: closest first
    std::map<int, const Entity *> keep;   // raid: id -> player, within range + 5 m
    for (const Entity &m : in.entities) {
        if (m.kind != 'R') { write(m); continue; }
        keep[m.id] = &m;
        if (m.d2 <= in.raidRange * in.raidRange) near.push_back(&m);
    }
    if (in.raid) {  // up to 40 with you
        std::sort(near.begin(), near.end(), [](const Entity *a, const Entity *b) { return a->d2 < b->d2; });
        // Fixed slots, so frames don't jump around: a player keeps their slot while within range + 5 m;
        // a freed slot stays empty until the next newcomer (closest first) takes it.
        static std::vector<int> slots(39, -1);
        std::set<int> placed;
        for (int &s : slots) {
            if (s >= 0 && !keep.count(s)) s = -1;  // left
            if (s >= 0) placed.insert(s);
        }
        for (const Entity *m : near) {  // newcomers, closest first, into the first free slots
            if (m->id < 0 || placed.count(m->id)) continue;
            auto freeSlot = std::find(slots.begin(), slots.end(), -1);
            if (freeSlot == slots.end()) break;
            *freeSlot = m->id;
            placed.insert(m->id);
        }
        int last = -1;
        for (int i = 0; i < (int) slots.size(); i++) if (slots[i] >= 0) last = i;
        for (int i = 0; i <= last; i++) {
            if (slots[i] < 0) out += "E\n";  // an empty slot keeps its place
            else write(*keep[slots[i]]);
        }
    }
    std::lock_guard<std::mutex> l(gSnapLock);
    gParty.swap(out);
}

// Tap on a party frame -> select that member, the way the game's own party list does
// (CUI_PartyMember.PlayerSelected on the game's widget for them). Only in your zone and within the
// game's normal selection range (CommonValues.HW_PLAYER_MAX_SELECT_DISTANCE).
std::atomic<int> gSelectRequest{-1};
std::string gSelectNote;  // "id|message" for the overlay, briefly
double gSelectNoteAt = 0;

void handleSelectRequest(void *g) {
    int id = gSelectRequest.exchange(-1);
    if (id < 0 || !g) return;
    auto note = [&](const char *msg) {
        std::lock_guard<std::mutex> l(gSnapLock);
        gSelectNote = std::to_string(id) + "|" + msg;
        gSelectNoteAt = nowSec();
    };
    void *pl = gAd.gPlayer ? at<void *>(g, gAd.gPlayer) : nullptr;
    void *myData = (pl && gAd.cData) ? at<void *>(pl, gAd.cData) : nullptr;
    void *party = gAd.gParty ? at<void *>(g, gAd.gParty) : nullptr;
    void *member = nullptr;
    for (int i = 0, n = listCount(party); i < n && i < 12; i++) {
        void *m = listItem(party, i);
        if (m && gAd.sId && at<int32_t>(m, gAd.sId) == id) member = m;
    }
    // Anyone near you, party member or not: the game's own selection of that player's model
    // (CGame.SelectEntityWithIndex). Party members fall back to the game's party list below, which
    // only works while that list is showing.
    if (pl) {
        static const void *selectEntity = nullptr;
        static size_t modelCtrl = 0;
        static bool looked = false;
        if (!looked) {
            looked = true;
            selectEntity = gKG ? findMethod(gKG, "SelectEntityWithIndex", 3) : nullptr;
            modelCtrl = instOff(findClass("CCharacter"), "m_modelController");
            LOGI("addons: raid select %d model %zx", !!selectEntity, modelCtrl);
        }
        void *pcs = gAd.gPcs ? at<void *>(g, gAd.gPcs) : nullptr;
        void *pc = nullptr;
        for (int i = 0, n = listCount(pcs); i < n && i < 1000 && !pc; i++) {
            void *e = listItem(pcs, i);
            if (e && gAd.pId && at<int32_t>(e, gAd.pId) == id) pc = e;
        }
        if (!pc && !member) return note("Out of range");
        if (member && gAd.sZone && gAd.dZone && myData &&
            at<int32_t>(member, gAd.sZone) != (int32_t) at<uint32_t>(myData, gAd.dZone))
            return note("Other zone");
        if (pc) {
            void *boxedMe = gAd.getPos ? invoke(gAd.getPos, pl) : nullptr;
            if (!boxedMe) return;
            float mp[3];
            memcpy(mp, gA.object_unbox(boxedMe), sizeof(mp));
            const float *p = &at<float>(pc, gAd.pPos);
            float dx = p[0] - mp[0], dz = p[2] - mp[2], range = gAd.selectDist > 0 ? (float) gAd.selectDist : 20.0f;
            if (dx * dx + dz * dz > range * range) return note("Out of range");
            void *full = gAd.pFull ? at<void *>(pc, gAd.pFull) : nullptr;
            void *entity = (full && modelCtrl) ? at<void *>(full, modelCtrl) : nullptr;
            if (entity && selectEntity) {
                bool a = false, b = false;  // the game's own selection of that player's model
                void *args[3] = {entity, &a, &b};
                invoke(selectEntity, g, args);
                return;
            }
            if (!member) return note("Can't select");
        }
    }
    if (!pl || !member) return note("Not in your party");
    if (gAd.sZone && gAd.dZone && myData && at<int32_t>(member, gAd.sZone) != (int32_t) at<uint32_t>(myData, gAd.dZone))
        return note("Other zone");
    void *pc = gAd.sLink ? at<void *>(member, gAd.sLink) : nullptr;
    if (!pc) return note("Out of range");
    float me[3];
    void *boxed = gAd.getPos ? invoke(gAd.getPos, pl) : nullptr;
    if (!boxed) return;
    memcpy(me, gA.object_unbox(boxed), sizeof(me));
    const float *p = &at<float>(pc, gAd.pPos);
    float dx = p[0] - me[0], dz = p[2] - me[2];
    float range = gAd.selectDist > 0 ? (float) gAd.selectDist : 30.0f;
    if (dx * dx + dz * dz > range * range) return note("Out of range");
    // the game's party widget for this member
    if (!gAd.findAll || !gAd.pmType || !gAd.pmSelected) return note("Can't select");
    void *args[1] = {gAd.pmType};
    void *arr = invoke(gAd.findAll, nullptr, args);
    int n = arr ? (int) at<uintptr_t>(arr, 0x18) : 0;
    for (int i = 0; i < n && i < 32; i++) {
        void *w = at<void *>(arr, 0x20 + (size_t) i * 8);
        if (w && alive(w) && gAd.pmServerId && at<int32_t>(w, gAd.pmServerId) == id) {
            invoke(gAd.pmSelected, w);
            return;
        }
    }
    note("Can't select");
}

// ---- the player's own game data (nothing shipped) ---------------------------------------------
// Every effect in the game: CGame.m_statusManager (CStatusEffectManager) -> effectTemplates, a
// Dictionary<int, StatusEffectTemplate>. Your skills: CCharacter.m_Skills -> CSkill.m_skillTemplate ->
// SkillTemplate.StatusEffectId (the effect that skill applies).

// Calls fn(key, value) for each entry of a Dictionary<int, reference type>, read from its own fields.
template<typename F>
void dictEach(void *dict, F fn) {
    if (!dict || !gA.object_get_class) return;
    void *k = gA.object_get_class(dict);
    size_t entriesOff = instOff(k, "_entries"), countOff = instOff(k, "_count");
    if (!entriesOff) entriesOff = instOff(k, "entries");
    if (!countOff) countOff = instOff(k, "count");
    void *entries = entriesOff ? at<void *>(dict, entriesOff) : nullptr;
    int count = countOff ? at<int32_t>(dict, countOff) : 0;
    if (!entries || count <= 0) return;
    int len = (int) at<uintptr_t>(entries, 0x18);
    // Entry<int, T>: int hashCode, int next, int key, (pad), T value -> 24 bytes, value at +16
    for (int i = 0; i < count && i < len && i < 20000; i++) {
        uint8_t *e = reinterpret_cast<uint8_t *>(entries) + 0x20 + (size_t) i * 24;
        if (*reinterpret_cast<int32_t *>(e) < 0) continue;  // a free slot
        fn(*reinterpret_cast<int32_t *>(e + 8), *reinterpret_cast<void **>(e + 16));
    }
}

struct GameEffect { std::string name, type, desc; int icon = -1; double duration = 0; };
std::map<int, GameEffect> gEffectById;

// Reads all effects once from the game (when in the world) and writes icons/status/catalog.txt for the
// menu's effect lists: name <tab> icon id <tab> longest duration s (-1 permanent) <tab> type <tab> description
void loadGameEffects(void *g) {
    static bool done = false;
    if (done || !g) return;
    size_t mgrOff = instOff(gKG, "m_statusManager");
    void *mgr = mgrOff ? at<void *>(g, mgrOff) : nullptr;
    if (!mgr) return;
    void *kMgr = gA.object_get_class ? gA.object_get_class(mgr) : nullptr;
    size_t dictOff = kMgr ? instOff(kMgr, "effectTemplates") : 0;
    void *dict = dictOff ? at<void *>(mgr, dictOff) : nullptr;
    if (!dict) return;
    size_t idOff = 0, descOff = 0, levelsOff = 0;
    bool looked = false;
    dictEach(dict, [&](int key, void *tpl) {
        if (!tpl) return;
        if (!looked) {
            looked = true;
            void *k = gA.object_get_class(tpl);
            idOff = instOff(k, "Id");
            descOff = instOff(k, "Description");
            levelsOff = instOff(k, "Levels");
        }
        GameEffect e;
        e.name = gAd.tplName ? monoString(at<void *>(tpl, gAd.tplName)) : "";
        e.desc = descOff ? monoString(at<void *>(tpl, descOff)) : "";
        e.icon = gAd.tplIcon ? at<int32_t>(tpl, gAd.tplIcon) : -1;
        auto tn = gEffectTypes.find(gAd.tplType ? at<int32_t>(tpl, gAd.tplType) : -1);
        e.type = tn == gEffectTypes.end() ? "" : tn->second;
        void *levels = levelsOff ? at<void *>(tpl, levelsOff) : nullptr;
        double dmax = 0;
        bool permanent = listCount(levels) == 0;
        for (int i = 0, n = listCount(levels); i < n && i < 100; i++) {
            void *lvl = listItem(levels, i);
            double d = (lvl && gAd.lvlDuration) ? at<double>(lvl, gAd.lvlDuration) : 0;
            if (d <= 0) permanent = true;
            dmax = std::max(dmax, d);
        }
        e.duration = permanent ? -1 : dmax;
        gEffectById[idOff ? at<int32_t>(tpl, idOff) : key] = e;
    });
    if (gEffectById.empty()) return;
    done = true;
    // one row per name (several ids share a name, e.g. armour set tiers)
    std::map<std::string, GameEffect> byName;
    for (auto &kv : gEffectById) {
        const GameEffect &e = kv.second;
        if (e.name.empty()) continue;
        auto it = byName.find(e.name);
        if (it == byName.end()) { byName[e.name] = e; continue; }
        if (e.duration < 0 || it->second.duration < 0) it->second.duration = -1;
        else it->second.duration = std::max(it->second.duration, e.duration);
    }
    std::string out;
    for (auto &kv : byName) {
        const GameEffect &e = kv.second;
        std::string desc = e.desc.substr(0, 160);
        for (char &ch : desc) if (ch == '\t') ch = ' ';
        out += e.name + "\t" + std::to_string(e.icon) + "\t" +
               std::to_string(e.duration < 0 ? -1 : (int) std::lround(e.duration)) + "\t" + e.type + "\t" + desc + "\n";
    }
    LOGI("addons: %zu effects read from the game (%zu by name)", gEffectById.size(), byName.size());
    postTask([out] {
        std::string old;
        readFile(path("icons/status/catalog.txt"), old);
        if (old == out) return;
        mkdir(path("icons").c_str(), 0777);
        mkdir(path("icons/status").c_str(), 0777);
        writeFile(path("icons/status/catalog.txt"), out);
        LOGI("addons: effect list written");
    });
}

// Your skills -> the effects they apply (for "only my spells"), straight from the game.
void refreshMyEffects(void *pl) {
    static size_t skillsOff = 0, tplOff = 0, effOff = 0;
    static bool looked = false;
    if (!looked) {
        looked = true;
        skillsOff = instOff(findClass("CCharacter"), "m_Skills");
        tplOff = instOff(findClass("CSkill"), "m_skillTemplate");
        size_t n = gA.image_get_class_count(gGame);
        for (size_t i = 0; i < n && !effOff; i++) {
            void *k = gA.image_get_class(gGame, i);
            if (k && strcmp(gA.class_get_name(k), "SkillTemplate") == 0 &&
                strcmp(gA.class_get_namespace(k), "Balance.Model.Templates.Skills.Client") == 0)
                effOff = instOff(k, "StatusEffectId");
        }
        LOGI("addons: my spells: skills %zx template %zx effect id %zx", skillsOff, tplOff, effOff);
    }
    if (!pl || !skillsOff || !tplOff || !effOff || gEffectById.empty()) return;
    void *list = at<void *>(pl, skillsOff);
    std::set<std::string> mine;
    for (int i = 0, n = listCount(list); i < n && i < 300; i++) {
        void *sk = listItem(list, i);
        void *tpl = sk ? at<void *>(sk, tplOff) : nullptr;
        if (!tpl) continue;
        auto it = gEffectById.find(at<int32_t>(tpl, effOff));
        if (it != gEffectById.end() && !it->second.name.empty()) mine.insert(it->second.name);
    }
    static int logs = 0;
    if (logs++ < 2) {
        std::string s;
        for (const auto &m : mine) s += m + ", ";
        LOGI("addons: my spells: %zu effects: %s", mine.size(), s.substr(0, 300).c_str());
    }
    postTask([mine] {
        gMyEffects = mine;
        gMyEffectsKnown = !gMyEffects.empty();
    });
}

// ---- effect icons from the player's own game ----------------------------------------------------
// The game loads an icon with ResourceLocator.LoadIcon(name) -> Sprite; the name for an effect's IconId
// is in CSkillTemplateManager.m_skillIconNames (CGame.m_skillTemplateManager). The sprite's texture is
// copied into a temporary RenderTexture (game textures can't be read directly), the icon's rectangle read
// back into a new Texture2D, encoded with ImageConversion.EncodeToPNG and saved as
// icons/status/<IconId>.png. Main thread only. Icons for effects on screen first, the rest slowly.

struct IconApi {
    bool looked = false, ok = false;
    const void *loadIcon = nullptr, *unload = nullptr;
    const void *spriteTex = nullptr, *spriteRect = nullptr, *texW = nullptr, *texH = nullptr;
    const void *rtGet = nullptr, *rtRelease = nullptr, *rtActive = nullptr, *rtSetActive = nullptr;
    const void *blit = nullptr, *t2dCtor = nullptr, *readPixels = nullptr, *getPixels = nullptr, *destroy = nullptr;
    int rtParams = 0;  // the GetTemporary(width, height, int...) overload found; the extra ints are passed as 0
    const void *descCtor = nullptr;  // else GetTemporary(RenderTextureDescriptor), made with its (width, height) ctor
    int descSize = 0, descCtorParams = 0;
    void *kTex2D = nullptr;
} gIc;
std::map<int, std::string> gIconNames;     // IconId -> the game's icon name
std::set<int> gIconTried;                  // captured / failed / already on disk: never again
std::mutex gIconLock;
std::vector<int> gIconWanted;              // on screen now, not on disk yet (gIconLock)

const void *methodWith(void *k, const char *name, int params, const char *p0 = nullptr, const char *p1 = nullptr) {
    for (void *c = k; c; c = gA.class_get_parent(c)) {
        void *it = nullptr;
        while (const void *m = gA.class_get_methods(c, &it)) {
            if (strcmp(gA.method_get_name(m), name) != 0 || (int) gA.method_get_param_count(m) != params) continue;
            if (p0 && typeName(gA.method_get_param(m, 0)) != p0) continue;
            if (p1 && typeName(gA.method_get_param(m, 1)) != p1) continue;
            return m;
        }
    }
    return nullptr;
}

void lookIcons(void *g) {
    if (gIc.looked) return;
    gIc.looked = true;
    void *kRl = findClass("ResourceLocator");
    gIc.loadIcon = kRl ? findMethod(kRl, "LoadIcon", 1) : nullptr;
    if (void *kAm = findClass("AddressablesManager")) gIc.unload = methodWith(kAm, "UnloadAsset", 1);
    const char *core = "UnityEngine.CoreModule.dll";
    if (void *k = findClassIn(core, "UnityEngine", "Sprite")) {
        gIc.spriteTex = findMethod(k, "get_texture", 0);
        gIc.spriteRect = findMethod(k, "get_textureRect", 0);
    }
    if (void *k = findClassIn(core, "UnityEngine", "Texture")) {
        gIc.texW = findMethod(k, "get_width", 0);
        gIc.texH = findMethod(k, "get_height", 0);
    }
    if (void *k = findClassIn(core, "UnityEngine", "RenderTexture")) {
        for (int n = 2; n <= 4 && !gIc.rtGet; n++) {  // (w, h), (w, h, depth), (w, h, depth, format)
            void *it = nullptr;
            while (const void *m = gA.class_get_methods(k, &it)) {
                if (strcmp(gA.method_get_name(m), "GetTemporary") != 0 || (int) gA.method_get_param_count(m) != n) continue;
                bool ints = true;
                for (int i = 0; i < n; i++) {
                    std::string t = typeName(gA.method_get_param(m, i));
                    if (i < 2 ? t != "System.Int32" : (t != "System.Int32" && t.find("RenderTextureFormat") == std::string::npos))
                        ints = false;
                }
                if (ints) { gIc.rtGet = m; gIc.rtParams = n; break; }
            }
        }
        if (!gIc.rtGet) {
            void *it = nullptr;
            std::string seen;
            while (const void *m = gA.class_get_methods(k, &it))
                if (strcmp(gA.method_get_name(m), "GetTemporary") == 0) {
                    seen += "(";
                    for (int i = 0; i < (int) gA.method_get_param_count(m); i++) seen += typeName(gA.method_get_param(m, i)) + ",";
                    seen += ") ";
                }
            LOGI("addons: icon capture: GetTemporary overloads: %s", seen.substr(0, 400).c_str());
            void *kd = findClassIn(core, "UnityEngine", "RenderTextureDescriptor");
            const void *getD = methodWith(k, "GetTemporary", 1, "UnityEngine.RenderTextureDescriptor");
            if (kd && getD && gA.class_value_size) {
                uint32_t align = 0;
                gIc.descSize = gA.class_value_size(kd, &align);
                std::string ctors;
                for (int n = 2; n <= 4 && !gIc.descCtor; n++) {
                    void *it2 = nullptr;
                    while (const void *m = gA.class_get_methods(kd, &it2)) {
                        if (strcmp(gA.method_get_name(m), ".ctor") != 0 || (int) gA.method_get_param_count(m) != n) continue;
                        bool ints = true;
                        for (int i = 0; i < n; i++) {
                            std::string t = typeName(gA.method_get_param(m, i));
                            if (i < 2 ? t != "System.Int32" : (t != "System.Int32" && t.find("RenderTextureFormat") == std::string::npos))
                                ints = false;
                        }
                        if (ints) { gIc.descCtor = m; gIc.descCtorParams = n; break; }
                    }
                }
                if (gIc.descCtor) { gIc.rtGet = getD; gIc.rtParams = -1; }
                LOGI("addons: icon capture: descriptor size %d ctor %d params", gIc.descSize, gIc.descCtorParams);
            }
        }
        gIc.rtRelease = methodWith(k, "ReleaseTemporary", 1);
        gIc.rtActive = findMethod(k, "get_active", 0);
        gIc.rtSetActive = findMethod(k, "set_active", 1);
    }
    if (void *k = findClassIn(core, "UnityEngine", "Graphics"))
        gIc.blit = methodWith(k, "Blit", 2, "UnityEngine.Texture", "UnityEngine.RenderTexture");
    if ((gIc.kTex2D = findClassIn(core, "UnityEngine", "Texture2D"))) {
        gIc.t2dCtor = methodWith(gIc.kTex2D, ".ctor", 2, "System.Int32", "System.Int32");
        gIc.readPixels = methodWith(gIc.kTex2D, "ReadPixels", 3, "UnityEngine.Rect");
        gIc.getPixels = methodWith(gIc.kTex2D, "GetPixels32", 0);
    }
    if (void *k = findClassIn(core, "UnityEngine", "Object")) gIc.destroy = methodWith(k, "Destroy", 1);
    // IconId -> name, from the game's skill template manager
    size_t mgrOff = instOff(gKG, "m_skillTemplateManager");
    void *mgr = (g && mgrOff) ? at<void *>(g, mgrOff) : nullptr;
    void *kMgr = (mgr && gA.object_get_class) ? gA.object_get_class(mgr) : nullptr;
    size_t namesOff = kMgr ? instOff(kMgr, "m_skillIconNames") : 0;
    if (namesOff) dictEach(at<void *>(mgr, namesOff), [](int id, void *s) { gIconNames[id] = monoString(s); });
    gIc.ok = gIc.loadIcon && gIc.spriteTex && gIc.spriteRect && gIc.texW && gIc.texH && gIc.rtGet && gIc.rtRelease &&
             gIc.rtActive && gIc.rtSetActive && gIc.blit && gIc.t2dCtor && gIc.readPixels && gIc.getPixels &&
             gA.object_new && !gIconNames.empty();
    LOGI("addons: icon capture %s (%zu icon names; load %d sprite %d/%d rt %d(%d)/%d blit %d tex2d %d/%d pixels %d)",
         gIc.ok ? "ready" : "NOT available", gIconNames.size(), !!gIc.loadIcon, !!gIc.spriteTex, !!gIc.spriteRect,
         !!gIc.rtGet, gIc.rtParams, !!gIc.rtSetActive, !!gIc.blit, !!gIc.t2dCtor, !!gIc.readPixels, !!gIc.getPixels);
}

// RGBA pixels (rows top to bottom) -> a PNG file's bytes.
std::string encodePng(const uint8_t *rgba, int w, int h) {
    std::string raw;
    raw.reserve((size_t) (w * 4 + 1) * h);
    for (int y = 0; y < h; y++) {
        raw += '\0';  // filter: none
        raw.append(reinterpret_cast<const char *>(rgba) + (size_t) y * w * 4, (size_t) w * 4);
    }
    uLongf zlen = compressBound((uLong) raw.size());
    std::string z(zlen, '\0');
    if (compress2(reinterpret_cast<Bytef *>(&z[0]), &zlen, reinterpret_cast<const Bytef *>(raw.data()), (uLong) raw.size(), 9) != Z_OK)
        return "";
    z.resize(zlen);
    auto be32 = [](std::string &o, uint32_t v) {
        o += (char) (v >> 24); o += (char) (v >> 16); o += (char) (v >> 8); o += (char) v;
    };
    std::string png("\x89PNG\r\n\x1a\n", 8);
    auto chunk = [&](const char *type, const std::string &data) {
        be32(png, (uint32_t) data.size());
        std::string td = std::string(type, 4) + data;
        png += td;
        be32(png, (uint32_t) crc32(0, reinterpret_cast<const Bytef *>(td.data()), (uInt) td.size()));
    };
    std::string ihdr;
    be32(ihdr, (uint32_t) w);
    be32(ihdr, (uint32_t) h);
    ihdr += std::string("\x08\x06\x00\x00\x00", 5);  // 8 bit, RGBA
    chunk("IHDR", ihdr);
    chunk("IDAT", z);
    chunk("IEND", "");
    return png;
}

int boxedInt(void *b) { return b ? *reinterpret_cast<int32_t *>(gA.object_unbox(b)) : 0; }

// One icon -> icons/status/<id>.png (packed and written on our thread). Returns true when it was read.
bool captureIcon(int id) {
    auto nm = gIconNames.find(id);
    if (nm == gIconNames.end() || nm->second.empty()) return false;
    void *nameStr = nullptr;
    {   // a managed string for the icon name: reuse il2cpp_string_new via the runtime
        static void *(*stringNew)(const char *) = nullptr;
        static bool looked = false;
        if (!looked) {
            looked = true;
            void *h = xdl_open("libil2cpp.so", XDL_DEFAULT);
            if (h) load(h, "il2cpp_string_new", stringNew);
        }
        if (!stringNew) return false;
        nameStr = stringNew(nm->second.c_str());
    }
    void *a1[1] = {nameStr};
    void *sprite = invoke(gIc.loadIcon, nullptr, a1);
    if (!sprite || !alive(sprite)) return false;
    void *tex = invoke(gIc.spriteTex, sprite);
    void *rectBox = invoke(gIc.spriteRect, sprite);
    if (!tex || !rectBox) return false;
    float rect[4];
    memcpy(rect, gA.object_unbox(rectBox), sizeof(rect));  // x, y, width, height (pixels)
    int tw = boxedInt(invoke(gIc.texW, tex)), th = boxedInt(invoke(gIc.texH, tex));
    int w = (int) std::lround(rect[2]), h = (int) std::lround(rect[3]);
    if (tw <= 0 || th <= 0 || w <= 0 || h <= 0 || w > 1024 || h > 1024) return false;
    int32_t aw = tw, ah = th, zero1 = 0, zero2 = 0;
    void *a2[4] = {&aw, &ah, &zero1, &zero2};
    void *rt = nullptr;
    if (gIc.rtParams > 0) rt = invoke(gIc.rtGet, nullptr, a2);
    else if (gIc.descCtor && gIc.descSize >= 8 && gIc.descSize <= 512) {
        // the struct is built in a plain buffer with 16 spare bytes in front: depending on the runtime, the
        // ctor writes at the buffer or 16 bytes in (past an object header). Find where width/height landed.
        alignas(16) uint8_t buf[16 + 512 + 16] = {};
        void *exc = nullptr;
        gA.runtime_invoke(gIc.descCtor, buf + 16, a2, &exc);
        uint8_t *data = nullptr;
        for (int off : {16, 0, 32}) {
            if (exc) break;
            if (memcmp(buf + off, &aw, 4) == 0 && memcmp(buf + off + 4, &ah, 4) == 0) { data = buf + off; break; }
        }
        static int logs = 0;
        if (logs++ < 1) LOGI("addons: icon capture: descriptor %s (exception %d)", data ? (data == buf + 16 ? "ok" : "shifted") : "not set", !!exc);
        if (data) {
            void *ag[1] = {data};
            rt = invoke(gIc.rtGet, nullptr, ag);
        }
    }
    if (!rt) return false;
    void *prev = invoke(gIc.rtActive, nullptr);
    void *ab[2] = {tex, rt};
    invoke(gIc.blit, nullptr, ab);
    void *as[1] = {rt};
    invoke(gIc.rtSetActive, nullptr, as);
    void *t2d = gA.object_new(gIc.kTex2D);
    bool ok = false;
    if (t2d) {
        int32_t cw = w, ch = h;
        void *ac[2] = {&cw, &ch};
        void *exc = nullptr;
        gA.runtime_invoke(gIc.t2dCtor, t2d, ac, &exc);
        if (!exc) {
            int32_t dx = 0, dy = 0;
            void *ar[3] = {rect, &dx, &dy};
            invoke(gIc.readPixels, t2d, ar);
            void *px = invoke(gIc.getPixels, t2d);  // Color32[]: RGBA bytes, rows bottom to top
            int len = px ? (int) at<uintptr_t>(px, 0x18) : 0;
            if (len == w * h) {
                const uint8_t *src = reinterpret_cast<const uint8_t *>(px) + 0x20;
                std::vector<uint8_t> rgba((size_t) w * h * 4);
                for (int y = 0; y < h; y++)
                    memcpy(&rgba[(size_t) y * w * 4], src + (size_t) (h - 1 - y) * w * 4, (size_t) w * 4);
                postTask([rgba, w, h, id] {
                    std::string png = encodePng(rgba.data(), w, h);
                    if (!png.empty()) writeFile(path("icons/status/" + std::to_string(id) + ".png"), png);
                });
                ok = true;
            }
        }
        if (gIc.destroy) { void *ad[1] = {t2d}; invoke(gIc.destroy, nullptr, ad); }
    }
    void *ap[1] = {prev};
    invoke(gIc.rtSetActive, nullptr, ap);
    invoke(gIc.rtRelease, nullptr, as);
    if (gIc.unload) { void *au[1] = {sprite}; invoke(gIc.unload, nullptr, au); }
    return ok;
}

bool iconOnDisk(int id) { return mtimeOf(path("icons/status/" + std::to_string(id) + ".png")) >= 0; }

// Our thread: an effect with this icon is on screen. Captured soon if it isn't on disk yet.
void wantIcon(int id) {
    static std::set<int> asked;
    if (id < 0 || !asked.insert(id).second || iconOnDisk(id)) return;
    std::lock_guard<std::mutex> l(gIconLock);
    gIconWanted.push_back(id);
}

// Per frame: one wanted icon; otherwise, a few times a second, the next one of all the game's effects.
void iconTick(void *g) {
    if (!g || gEffectById.empty()) return;
    lookIcons(g);
    if (!gIc.ok) return;
    int id = -1;
    {
        std::lock_guard<std::mutex> l(gIconLock);
        if (!gIconWanted.empty()) {
            id = gIconWanted.front();
            gIconWanted.erase(gIconWanted.begin());
        }
    }
    static double nextSlow = 0;
    if (id < 0 && due(nextSlow, 0.33)) {
        static auto next = gEffectById.begin();
        while (next != gEffectById.end() && (next->second.icon < 0 || gIconTried.count(next->second.icon))) ++next;
        if (next == gEffectById.end()) return;
        id = next->second.icon;
    }
    if (id < 0 || gIconTried.count(id)) return;
    gIconTried.insert(id);
    if (iconOnDisk(id)) return;
    static int made = 0;
    if (captureIcon(id) && made++ < 5) LOGI("addons: icon %d (%s) saved from the game", id, gIconNames[id].c_str());
}

// The game's own party list (CUI_PartyMember entries): hidden / shown again. Hidden ones can't be
// found again by type, so the ones we hid are remembered.
std::set<void *> gHiddenParty;
void applyGameParty() {
    static const void *getGo = nullptr, *setActive = nullptr;
    static bool looked = false;
    if (!looked) {
        looked = true;
        if (void *k = findClassIn("UnityEngine.CoreModule.dll", "UnityEngine", "Component")) getGo = findMethod(k, "get_gameObject", 0);
        if (void *k = findClassIn("UnityEngine.CoreModule.dll", "UnityEngine", "GameObject")) setActive = findMethod(k, "SetActive", 1);
    }
    if (!getGo || !setActive) return;
    bool hide = config().addonHideGameParty.load();
    if (hide && gAd.findAll && gAd.pmType) {
        void *args[1] = {gAd.pmType};
        void *arr = invoke(gAd.findAll, nullptr, args);
        int n = arr ? (int) at<uintptr_t>(arr, 0x18) : 0;
        for (int i = 0; i < n && i < 32; i++) {
            void *w = at<void *>(arr, 0x20 + (size_t) i * 8);
            void *go = (w && alive(w)) ? invoke(getGo, w) : nullptr;
            if (!go) continue;
            bool off = false;
            void *a[1] = {&off};
            invoke(setActive, go, a);
            gHiddenParty.insert(go);
        }
    } else if (!hide && !gHiddenParty.empty()) {
        for (void *go : gHiddenParty) {
            if (!alive(go)) continue;
            bool on = true;
            void *a[1] = {&on};
            invoke(setActive, go, a);
        }
        gHiddenParty.clear();
    }
}

void buildMeter() {
    PerfScope perf(kPerfMeter);
    std::string out;
    std::map<int, Who> who;
    {   // the game's damage handling waits on this lock: only take what's new
        std::lock_guard<std::mutex> l(gMeterLock);
        if (gHitsReset) gHits.clear();
        gHitsReset = false;
        gHits.insert(gHits.end(), gNewHits.begin(), gNewHits.end());
        gNewHits.clear();
        who = gWho;
    }
    if (gHits.size() >= 200000) gHits.erase(gHits.begin(), gHits.begin() + 50000);
    double now = nowSec();
    // current (or last) fight: the hits since the last quiet spell of 10 s or more
    size_t start = gHits.empty() ? 0 : gHits.size() - 1;
    while (start > 0 && gHits[start].t - gHits[start - 1].t < 10.0) start--;
    struct Sum { long long total = 0; int hits = 0, crits = 0; };
    for (int seg = 0; seg < 2; seg++) {
        size_t from = seg == 0 ? start : 0;
        std::map<int, Sum> sums;
        long long total = 0;
        for (size_t i = from; i < gHits.size(); i++) {
            const Hit &h = gHits[i];
            if (config().addonMeterHeal) {  // healing done: negative amounts, on anyone
                if (h.damage >= 0) continue;
            } else if (!h.targetMob || h.damage <= 0) continue;  // damage to mobs only (not duels)
            Sum &s = sums[h.caster];
            int amount = h.damage < 0 ? -h.damage : h.damage;
            s.total += amount;
            s.hits++;
            if (h.crit) s.crits++;
            total += amount;
        }
        double t0 = from < gHits.size() ? gHits[from].t : now, t1 = gHits.empty() ? now : gHits.back().t;
        if (seg == 0 && !gHits.empty() && now - gHits.back().t < 10.0) t1 = now;  // fight still going
        double dur = std::max(1.0, t1 - t0);
        char buf[200];
        snprintf(buf, sizeof(buf), "M|%d|%.1f|%lld|%d\n", seg, dur, total, (int) (seg == 0 && !gHits.empty() && now - gHits.back().t < 10.0));
        out += buf;
        std::vector<std::pair<int, Sum>> rows(sums.begin(), sums.end());
        std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.second.total > b.second.total; });
        for (size_t r = 0; r < rows.size() && r < 25; r++) {
            const Who &w = who[rows[r].first];
            std::string name = w.name.empty() ? "Player " + std::to_string(rows[r].first) : w.name;
            snprintf(buf, sizeof(buf), "C|%d|%d|%lld|%d|%d|%s|%s\n", seg, (int) w.me, rows[r].second.total,
                     rows[r].second.hits, rows[r].second.crits, classTypeName(w.cls).c_str(), name.c_str());
            out += buf;
        }
    }
    std::lock_guard<std::mutex> s(gSnapLock);
    gMeter.swap(out);
}

// Does everything that's waiting. On our thread (or, with addon_thread=0, on the game's).
void runJobs() {
    static std::mutex one;  // only one thread at a time, also while the setting changes
    static Input plates, party;
    std::lock_guard<std::mutex> running(one);
    PerfScope perf(kPerfShared);
    double start = nowSec();
    bool doPlates, doParty, doMeter;
    std::vector<std::function<void()>> tasks;
    {
        std::lock_guard<std::mutex> l(gJobLock);
        doPlates = gPlatesWaiting;
        doParty = gPartyWaiting;
        doMeter = gMeterWaiting;
        gPlatesWaiting = gPartyWaiting = gMeterWaiting = false;
        if (doPlates) std::swap(plates, gPlatesNext);
        if (doParty) std::swap(party, gPartyNext);
        tasks.swap(gTasks);
    }
    static double next = 0;
    if (due(next, 1.0)) {
        refreshFilter(gFilterPlates);  // the effect lists' choices
        refreshFilter(gFilterParty);
        for (auto it = gEffectSeen.begin(); it != gEffectSeen.end();)  // effect timers not seen for a while
            it = (start - it->second.second > 10.0) ? gEffectSeen.erase(it) : std::next(it);
    }
    if (doPlates) writePlates(plates);  // first: these follow the camera
    if (doParty) writeParty(party);
    if (doMeter) buildMeter();
    if (doPlates || doParty || doMeter) ++gVersion;
    for (auto &t : tasks) t();
    gWorkNs += (int64_t) ((nowSec() - start) * 1e9);
}

void *addonThread(void *) {
    pthread_setname_np(pthread_self(), "BlackBoxAddons");
    for (;;) {
        {
            std::unique_lock<std::mutex> l(gJobLock);
            gWorkerIdle = true;
            gJobReady.wait(l, [] { return gPlatesWaiting || gPartyWaiting || gMeterWaiting || !gTasks.empty(); });
            gWorkerIdle = false;
        }
        runJobs();
    }
    return nullptr;
}

// Game thread, at the end of its addon work: one wake-up for everything handed over.
void startJobs() {
    static bool started = false, running = false;
    if (!started) {
        started = true;
        pthread_t t;
        running = pthread_create(&t, nullptr, addonThread, nullptr) == 0;
        if (running) pthread_detach(t);
        LOGI("addons: own thread %s", running ? "started" : "NOT available, using the game's");
    }
    if (!running || !config().addonThread) return runJobs();
    bool wake;
    {
        std::lock_guard<std::mutex> l(gJobLock);
        wake = gWorkerIdle && (gPlatesWaiting || gPartyWaiting || gMeterWaiting || !gTasks.empty());
    }
    if (wake) gJobReady.notify_one();
}

std::atomic<bool> gAddonInWorld{false}, gAddonInCombat{false};

// ---- boss timers ------------------------------------------------------------------------------
// Every enemy near you, by server id: was it alive when we last looked? One that goes from alive to
// 0 hp died in front of you (you killed it or watched it die): "K|template" for the timers panel,
// which knows which templates are bosses (ShaderFxBosses.java). A corpse you walk up to was never
// seen alive, so it starts nothing. Only mobs within your render distance (world_entity_distance)
// count: the server tells the client about most of the zone, and a kill you couldn't see must not
// start a timer. g = nullptr forgets everything.
// How far you can see characters: the game draws them out to 45 m; world tweaks raise that to
// world_entity_distance. Boss timers and the roll check only use what's within this.
float renderRange() {
    return config().worldTweaks ? std::max(45.0f, config().worldEntityDistance.load()) : 45.0f;
}

std::mutex gKillLock;
std::string gKills;  // "K|..." lines not yet taken by addonsSnapshot (gKillLock)
void watchBossDeaths(void *g) {
    static std::unordered_map<int32_t, bool> alive;  // server id -> alive last time
    static std::unordered_map<int32_t, bool> next;
    next.clear();
    void *list = (g && gAd.gMobs) ? at<void *>(g, gAd.gMobs) : nullptr;
    if (!list || !gAd.nId || !gAd.nTpl || !gAd.nCurHp || !gAd.nMaxHp) {
        alive.clear();
        return;
    }
    void *player = gAd.gPlayer ? at<void *>(g, gAd.gPlayer) : nullptr;
    void *boxed = (player && gAd.getPos) ? invoke(gAd.getPos, player) : nullptr;
    if (!boxed || !gAd.nPos) {  // can't tell what's near you: count nothing
        alive.clear();
        return;
    }
    float me[3];
    memcpy(me, gA.object_unbox(boxed), sizeof(me));
    const float range = renderRange();
    std::string died;
    for (int i = 0, n = listCount(list); i < n && i < 1500; i++) {
        void *e = listItem(list, i);
        if (!e) continue;
        if (gAd.nConv && at<int32_t>(e, gAd.nConv) >= 0) continue;  // NPCs you talk to
        const float *p = &at<float>(e, gAd.nPos);
        float dx = p[0] - me[0], dz = p[2] - me[2];
        if (dx * dx + dz * dz > range * range) continue;  // out of sight: forgotten, so its death counts for nothing
        int cur = at<int32_t>(e, gAd.nCurHp), mx = at<int32_t>(e, gAd.nMaxHp);
        if (mx <= 0) continue;
        int32_t id = at<int32_t>(e, gAd.nId);
        bool now = cur > 0;
        auto it = alive.find(id);
        if (!now && it != alive.end() && it->second)
            died += "K|" + std::to_string(at<int32_t>(e, gAd.nTpl)) + "\n";
        next[id] = now;
    }
    alive.swap(next);
    if (died.empty()) return;
    std::lock_guard<std::mutex> l(gKillLock);
    if (gKills.size() < 4000) gKills += died;  // nobody reading (panel closed): don't grow for ever
}

// ---- No Roll check (Community tab: ShaderFxRoll.java) ----------------------------------------
// Java names the bosses with roll rules and the haste elixir effects (addonsRollWatch). Once a
// second: every one of those bosses within your render distance, and while one is there, every
// player within it with class, haste (one of those effects on them) and the item in each gear slot
// (CBasicPC.m_equipment: 0 main hand .. 14 necklace; the real item templates). An item not sent yet
// goes first, with its name and level requirement (CItemManager). Read only.
// Spawn areas (Java's "A <#> <zone> <x> <y> <z> <radius> <raid>" lines, sets and raids): while you stand
// in one, the players in it are sent too, boss up or not.
//   XT  /  XA|area #  /  XB|template|hp|max hp|in combat|zone|x|y|z  /  XI|item|level|name
//   XG|class|haste|ids|in your area 0/1|name  /  XE
struct RollArea { int index, zone; float x, y, z, radius; int raid; };
std::mutex gRollLock;
std::unordered_set<int32_t> gRollBosses, gRollHaste, gRollRaids;  // gRollLock
std::vector<RollArea> gRollAreas;                     // gRollLock
std::string gRollOut;                                // gRollLock: lines not yet taken by addonsSnapshot
std::string cleanField(std::string t) {
    for (char &c : t)
        if (c == '|' || c == '\n' || c == '\r') c = ' ';
    return t;
}
void watchRolls(void *g) {
    std::unordered_set<int32_t> bosses, haste, raids;
    std::vector<RollArea> areas;
    {
        std::lock_guard<std::mutex> l(gRollLock);
        if (gRollBosses.empty()) return;
        bosses = gRollBosses;
        haste = gRollHaste;
        raids = gRollRaids;
        areas = gRollAreas;
    }
    static size_t oEquip = 0, oItems = 0, oInventory = 0, oWorn = 0;
    static void *fCtrl = nullptr;
    static const void *mName = nullptr, *mLevel = nullptr, *mTemplate = nullptr;
    static bool looked = false;
    static std::unordered_set<int32_t> sent;
    if (!looked) {
        looked = true;
        oInventory = instOff(findClass("CCharacterData"), "m_Inventory");
        if (void *k = findClass("CInventory")) {
            oWorn = instOff(k, "m_EquipedItems");
            mTemplate = findMethod(k, "GetEquipmentTemplateId", 1);
        }
        if (void *k = findClass("CBasicPC")) oEquip = instOff(k, "m_equipment");
        if (void *k = findClass("CItemManager")) {
            mName = findMethod(k, "GetItemName", 1);
            mLevel = findMethod(k, "GetMinLevel", 1);
        }
        if (void *k = findClass("CController")) {  // CController.instance.m_masterItemsManager
            fCtrl = staticField(k, "instance");
            oItems = instOff(k, "m_masterItemsManager");
        }
        LOGI("addons: roll check gear 0x%zx items %d/0x%zx name %d level %d effect id 0x%zx", oEquip, !!fCtrl, oItems, !!mName,
             !!mLevel, gAd.tplId);
    }
    void *player = gAd.gPlayer ? at<void *>(g, gAd.gPlayer) : nullptr;
    void *boxed = (player && gAd.getPos) ? invoke(gAd.getPos, player) : nullptr;
    void *mobs = gAd.gMobs ? at<void *>(g, gAd.gMobs) : nullptr;
    if (!boxed) return;
    if (!gAd.nPos || !gAd.nTpl) mobs = nullptr;  // camping also works with no mob list
    float me[3];
    memcpy(me, gA.object_unbox(boxed), sizeof(me));
    const float range = renderRange(), r2 = range * range;
    auto near = [&](const float *p, bool raid) {
        float dx = p[0] - me[0], dz = p[2] - me[2];
        return dx * dx + dz * dz <= (raid ? std::max(r2, 48.f * 48.f) : r2);
    };
    std::string out = "XT\n";
    char buf[160];
    bool any = false;
    // the spawn area you stand in (your zone, within its radius, about the same floor)
    void *myData = gAd.cData ? at<void *>(player, gAd.cData) : nullptr;
    int zone = myData && gAd.dZone ? at<int32_t>(myData, gAd.dZone) : 0;
    const RollArea *area = nullptr;
    auto inArea = [](const RollArea &a, const float *p) {
        float dx = p[0] - a.x, dz = p[2] - a.z;
        return dx * dx + dz * dz <= a.radius * a.radius && fabsf(p[1] - a.y) < 15;
    };
    float closest = 0;
    for (const RollArea &a : areas) {
        if (zone != a.zone || !inArea(a, me)) continue;
        float dx = me[0] - a.x, dz = me[2] - a.z;
        float distance2 = dx * dx + dz * dz;
        if (!area || distance2 < closest) {
            area = &a;
            closest = distance2;
        }
    }
    static int loggedZone = -1, loggedArea = -1;
    if (zone != loggedZone || loggedArea != (area ? area->index : -1)) {
        loggedArea = area ? area->index : -1;
        loggedZone = zone;
        LOGI("roll: zone %d at %.1f %.1f %.1f%s", zone, me[0], me[1], me[2], area ? " (in a spawn area)" : "");
    }
    if (area) {
        out += "XA|" + std::to_string(area->index) + "\n";
        any = true;
    }
    for (int i = 0, n = listCount(mobs); i < n && i < 1500; i++) {
        void *e = listItem(mobs, i);
        if (!e) continue;
        const int32_t id = at<int32_t>(e, gAd.nTpl);
        if (!bosses.count(id) || !near(&at<float>(e, gAd.nPos), raids.count(id) != 0)) continue;
        const float *pos = &at<float>(e, gAd.nPos);
        snprintf(buf, sizeof(buf), "XB|%d|%d|%d|%d|%d|%.9g|%.9g|%.9g\n",
                 at<int32_t>(e, gAd.nTpl), gAd.nCurHp ? at<int32_t>(e, gAd.nCurHp) : 0,
                 gAd.nMaxHp ? at<int32_t>(e, gAd.nMaxHp) : 0, gAd.nCombat ? (int) at<bool>(e, gAd.nCombat) : 0,
                 gAd.nCombat ? zone : 0, pos[0], pos[1], pos[2]);
        out += buf;
        any = true;
    }
    void *pcs = gAd.gPcs ? at<void *>(g, gAd.gPcs) : nullptr;
    void *ctrl = fCtrl ? staticObj(fCtrl) : nullptr;
    void *items = (ctrl && oItems) ? at<void *>(ctrl, oItems) : nullptr;
    auto emitGear = [&](const int32_t *gear, void *fx, int cls, const std::string &name, bool here) {
        std::string ids;
        for (int slot = 0; slot < 15; slot++) {
            int32_t id = gear[slot];
            if (slot) ids += ',';
            ids += std::to_string(id);
            if (id <= 0 || !items || !mName || sent.count(id)) continue;
            void *args[1] = {&id};
            void *nm = invoke(mName, items, args);
            void *lv = mLevel ? invoke(mLevel, items, args) : nullptr;
            int level = lv ? *reinterpret_cast<int32_t *>(gA.object_unbox(lv)) : -1;
            if (nm && lv) sent.insert(id);
            out += "XI|" + std::to_string(id) + "|" + std::to_string(level) + "|" + cleanField(nm ? monoString(nm) : "") + "\n";
        }
        bool hasted = false;
        for (int k = 0, m = listCount(fx); k < m && k < 80 && !hasted && gAd.seTpl && gAd.tplId; k++) {
            void *se = listItem(fx, k);
            void *tpl = se ? at<void *>(se, gAd.seTpl) : nullptr;
            hasted = tpl && haste.count(at<int32_t>(tpl, gAd.tplId));
        }
        out += "XG|" + classTypeName(cls) + "|" + (hasted ? "1" : "0") + "|" +
               ids + "|" + (here ? "1" : "0") + "|" + cleanField(name) + "\n";
    };
    // The local character owns a CInventory, not a CBasicPC array of template IDs.
    std::string selfName = any && myData && gAd.dName ? monoString(at<void *>(myData, gAd.dName)) : "";
    void *inventory = !selfName.empty() && oInventory ? at<void *>(myData, oInventory) : nullptr;
    void *worn = inventory && oWorn ? at<void *>(inventory, oWorn) : nullptr;
    if (worn && at<uintptr_t>(worn, 0x18) >= 15 && mTemplate && gAd.dClass && gAd.cEffects) {
        int32_t gear[15] = {};
        bool valid = true;
        for (int32_t slot = 0; slot < 15; ++slot) {
            if (!at<void *>(worn, 0x20 + slot * sizeof(void *))) continue;
            void *args[] = {&slot};
            gear[slot] = boxedInt(invoke(mTemplate, inventory, args));
            if (gear[slot] <= 0) { valid = false; break; }  // unreadable isn't empty
        }
        if (valid) emitGear(gear, at<void *>(player, gAd.cEffects), at<int32_t>(myData, gAd.dClass),
                            selfName, area != nullptr);
    }
    if (any && oEquip && gAd.pPos && gAd.pName && pcs) {
        for (int i = 0, n = listCount(pcs); i < n && i < 400; i++) {
            void *pc = listItem(pcs, i);
            if (!pc) continue;
            const float *pos = &at<float>(pc, gAd.pPos);
            bool inside = area && inArea(*area, pos);
            // Raid radius is measured from the boss spawn. Two campers can be 96 m apart.
            if (!near(pos, false) && !(inside && area->raid)) continue;
            std::string name = monoString(at<void *>(pc, gAd.pName));
            if (name.empty() || name == selfName) continue;
            void *arr = at<void *>(pc, oEquip);
            if (!arr || at<uintptr_t>(arr, 0x18) < 15) continue;  // unreadable gear is not 15 empty slots
            int32_t gear[15];
            for (int slot = 0; slot < 15; ++slot)
                gear[slot] = at<int32_t>(arr, 0x20 + (size_t) slot * 4);
            emitGear(gear, gAd.pEffects ? at<void *>(pc, gAd.pEffects) : nullptr,
                     gAd.pClass ? at<int32_t>(pc, gAd.pClass) : -1, name,
                     inside);
        }
    }
    out += "XE\n";
    std::lock_guard<std::mutex> l(gRollLock);
    if (gRollOut.size() < 100000) gRollOut += out;  // nobody reading: don't grow for ever
}

void addonsOnMainThread() {
    void *g = staticObj(fGInst);
    if ((!config().addonNameplates || !config().addonHideGameNames) && !gHiddenLabels.empty())
        restoreGameLabels(g, {});  // plates (or hiding) turned off: the game's names come back
    static bool tracking = false;
    if (tracking && !config().addonAggro) {
        maintainAggro(nullptr, nullptr);
        tracking = false;
    }
    if (!config().addonNameplates && !config().addonMeter && !config().addonParty && !config().addonTimer) {
        std::lock_guard<std::mutex> l(gRollLock);
        if (gRollBosses.empty()) return;
    }
    lookAddons();
    void *pl = (g && gAd.gPlayer) ? at<void *>(g, gAd.gPlayer) : nullptr;
    if (config().addonAggro) {
        PerfScope perf(kPerfAggro);
        maintainAggro(g, pl);
        tracking = true;
    }
    gAddonInWorld = pl != nullptr;
    gAddonInCombat = pl && gAd.cCombat && at<bool>(pl, gAd.cCombat);
    if (config().addonNameplates) readPlates(g);
    static double nextGameParty = 0, nextEffects = 0, nextMeter = 0, nextParty = 0;
    if (due(nextGameParty, 1.0)) applyGameParty();
    if (due(nextEffects, 5.0)) {
        loadGameEffects(g);  // once: every effect in the game -> the menu's effect lists
        if (config().addonPlatesMine || config().addonPlatesMineEnemies || config().addonPartyMine) refreshMyEffects(pl);
    }
    if (gAddonInWorld) iconTick(g);  // effect icons from the game, one at a time
    if (config().addonMeter && due(nextMeter, 0.2)) {  // a few times a second is plenty
        resolveNames(g);
        std::lock_guard<std::mutex> l(gJobLock);
        gMeterWaiting = true;
    }
    if (config().addonParty && pl && due(nextParty, 1.0 / 30)) readParty(g);
    static double nextBoss = 0;
    static bool watching = false;
    if (config().addonTimer && config().addonTimerBoss && pl) {
        if (due(nextBoss, 0.25)) {
            watchBossDeaths(g);
            watching = true;
        }
    } else if (watching) {  // switched off, or out of the world: forget who was alive
        watchBossDeaths(nullptr);
        watching = false;
    }
    static double nextRoll = 0;
    if (pl && due(nextRoll, 1.0)) watchRolls(g);
    if (config().addonParty) handleSelectRequest(g);
    startJobs();
}

std::atomic<bool> gReadyForTicks{false};

void (*orig_CtrlUpdate)(void *, const void *) = nullptr;
// Read only on the Unity thread. Never change RenderSettings or game materials.
template<class T> bool fogValue(const void *method, T &v) {
    void *obj = invoke(method, nullptr);
    if (!obj) return false;
    memcpy(&v, gA.object_unbox(obj), sizeof(T));
    return true;
}

ZoneFog readZoneFog() {
    ZoneFog f;
    static void *atmo = findClass("AtmosphericManager");
    static void *instance = staticField(atmo, "s_instance");
    static size_t depth = instOff(atmo, "useDepthFog"), color = instOff(atmo, "m_fogColor");
    static size_t distance = instOff(atmo, "m_drawDistance"), player = instOff(gKG, "m_thePlayer");
    void *a = staticObj(instance), *g = staticObj(fGInst);
    if (!a || !g || !player || !at<void *>(g,player)) return f;
    f.regionOwner=reinterpret_cast<uintptr_t>(a);
    static void *rs = findClassIn("UnityEngine.CoreModule.dll", "UnityEngine", "RenderSettings");
    static const void *enabled = findMethod(rs,"get_fog",0), *mode = findMethod(rs,"get_fogMode",0),
        *start = findMethod(rs,"get_fogStartDistance",0), *end = findMethod(rs,"get_fogEndDistance",0),
        *density = findMethod(rs,"get_fogDensity",0), *tint = findMethod(rs,"get_fogColor",0);
    bool on = false;
    bool known = fogValue(enabled,on);
    bool custom = depth && at<bool>(a,depth);
    if (known && !on && !custom) return f;
    int m = 0;
    if (on && fogValue(mode,m)) {
        if (m == 1 && fogValue(start,f.start) && fogValue(end,f.end) &&
            std::isfinite(f.start) && std::isfinite(f.end) && f.end > f.start+0.1f) f.mode=1;
        if ((m==2 || m==3) && fogValue(density,f.density) && f.density>0 && f.density<=1) f.mode=m;
    }
    if (!(on && fogValue(tint,f.rgb))) {
        if (!color) return {};
        memcpy(f.rgb, &at<float>(a,color), sizeof(f.rgb));
    }
    for (float v:f.rgb) if (!(v>=0 && v<=1)) return {};
    if (!f.mode && (custom || on) && distance) {
        // Height fog has no single distance curve. Use a conservative approximation.
        float d = at<float>(a,distance);
        if (d>12 && d<10000) {
            f.mode=4;
            f.start=std::min(24.f,d*.15f);
            f.end=std::min(180.f,d*.8f);
        }
    }
    // Stripped getters: require actual fog uniforms from a recent scene draw.
    if (!known && !f.mode) f.mode=5;
    return f;
}

void refreshZoneFog() {
    ZoneFog f;
    if (config().enabled && config().depthEffects && config().zoneFogFix && config().hudExclude)
        f=readZoneFog();
    f.expires=nowSec()+0.6;
    std::lock_guard<std::mutex> guard(zoneFogMutex);
    static double lastReport = 0;
    if (f.mode!=zoneFog.mode || (config().stats && f.mode && f.expires-lastReport>5.0)) {
        lastReport=f.expires;
        LOGI("zone fog source %.0f, range %.1f..%.1f density %.4f RGB %.2f %.2f %.2f",
             f.mode,f.start,f.end,f.density,f.rgb[0],f.rgb[1],f.rgb[2]);
    }
    zoneFog=f;
    zoneFogActive=f.mode!=0;
}

// ---- Unity tells us when the world is drawn -------------------------------------------------------
// Two command buffers on the game camera call onWorldCameraEvent on the render thread once per frame: before
// the see-through things (early haze) and after everything (the effects). The menus and the dress-up screen have other cameras and keep the old detection.
void attachRenderEvent() {
    static bool looked = false, broken = false;
    static const void *ctor = nullptr, *issue = nullptr, *add = nullptr, *count = nullptr;
    static void *kBuffer = nullptr, *buffers[2] = {nullptr, nullptr}, *attachedTo = nullptr;
    static size_t oCam = 0;
    if (broken || !config().renderEvent || !config().hookDraws) return;
    const char *core = "UnityEngine.CoreModule.dll";
    if (!looked) {
        looked = true;
        void *kCam = findClassIn(core, "UnityEngine", "Camera");
        kBuffer = findClassIn(core, "UnityEngine.Rendering", "CommandBuffer");
        oCam = instOff(gKG, "m_gameCamera");
        if (kBuffer) {
            ctor = findMethod(kBuffer, ".ctor", 0);
            issue = findMethod(kBuffer, "IssuePluginEvent", 2);
        }
        if (kCam) {
            add = findMethod(kCam, "AddCommandBuffer", 2);
            count = findMethod(kCam, "get_commandBufferCount", 0);
        }
        if (!ctor || !issue || !add || !count || !oCam || !gA.object_new || !gA.gchandle_new) {
            LOGW("render event: not available (%d %d %d %d %zx), using the old HUD detection", !!ctor, !!issue, !!add,
                 !!count, oCam);
            broken = true;
            return;
        }
    }
    void *g = staticObj(fGInst);
    void *cam = g ? at<void *>(g, oCam) : nullptr;
    if (!cam || !alive(cam)) { attachedTo = nullptr; return; }
    void *exc = nullptr;
    void *boxed = gA.runtime_invoke(count, cam, nullptr, &exc);
    if (exc || !boxed) return;
    // Also re-attach when a new camera was created at the old one's address.
    if (cam == attachedTo && *reinterpret_cast<int *>(gA.object_unbox(boxed)) > 0) return;
    // UnityEngine.Rendering.CameraEvent: AfterEverything, BeforeForwardAlpha
    static const int when[2] = {20, 16}, ids[2] = {kEventWorldDone, kEventOpaqueDone};
    for (int i = 0; i < 2; i++) {
        if (buffers[i]) continue;
        void *b = gA.object_new(kBuffer);
        if (b) gA.gchandle_new(b, false);  // keep it: nothing in the game refers to it
        if (b) gA.runtime_invoke(ctor, b, nullptr, &exc);
        void *callback = (void *) &onWorldCameraEvent;
        int id = ids[i];
        void *args[2] = {&callback, &id};
        if (b && !exc) gA.runtime_invoke(issue, b, args, &exc);
        if (!b || exc) {
            LOGW("render event: could not build the command buffer, using the old HUD detection");
            broken = true;
            return;
        }
        buffers[i] = b;
    }
    for (int i = 0; i < 2 && !exc; i++) {
        int event = when[i];
        void *args[2] = {&event, buffers[i]};
        gA.runtime_invoke(add, cam, args, &exc);
    }
    if (exc) {
        LOGW("render event: AddCommandBuffer threw an exception, using the old HUD detection");
        broken = true;
        return;
    }
    attachedTo = cam;
    static int logs = 0;
    if (logs++ < 20) LOGI("render event: attached to the game camera");
}

// ---- work the game does twice -------------------------------------------------------------------
// Only left out when the result is known to be the same. config skip_repeats=0 turns it off.
#if defined(__aarch64__)

// The message box in the middle of the screen sets its text again every frame, and TMP_Text.SetText lays the
// text out from scratch each time. The first repeats still go through, so that the box can settle around new text.
constexpr int kSettle = 3;
void (*orig_TextBoxUpdate)(void *, const void *) = nullptr;
void (*orig_SetText)(void *, void *, const void *) = nullptr;
size_t oTmpText = 0;
bool gInTextBox = false;
int gTextsSkipped = 0, gLabelsSkipped = 0, gLabelsDone = 0;

void my_TextBoxUpdate(void *self, const void *method) {
    gInTextBox = true;
    orig_TextBoxUpdate(self, method);
    gInTextBox = false;
}

bool sameString(void *a, void *b) {
    if (a == b) return true;
    if (!a || !b) return false;
    int n = at<int32_t>(a, 16);  // length, then UTF-16
    return n == at<int32_t>(b, 16) && memcmp(&at<char>(a, 20), &at<char>(b, 20), (size_t) n * 2) == 0;
}

void my_SetText(void *self, void *text, const void *method) {
    static void *last = nullptr;
    static int repeats = 0;
    if (gInTextBox && self && config().skipRepeats) {
        bool same = self == last && sameString(at<void *>(self, oTmpText), text);
        last = self;
        repeats = same ? repeats + 1 : 0;
        if (repeats > kSettle) {
            repeats = kSettle + 1;
            gTextsSkipped++;
            return;
        }
    }
    orig_SetText(self, text, method);
}

// Every creature's name label is turned to the camera twice a frame, after it turns and after it moves. The label
// hangs on the creature and follows it anyway: the second time only matters if the creature turned or the label
// was switched on or off or resized in between.
struct LabelDone { void *model; uint32_t frame; uint32_t angle, scale; uint8_t active; };
LabelDone gLabelDone[1024] = {};
uint32_t gGameFrame = 1;
constexpr size_t kLabelActive = 0x108, kLabelAngle = 0x114, kLabelScale = 0xf4;
void (*orig_LabelAngle)(void *, void *, const void *) = nullptr;

void my_LabelAngle(void *model, void *game, const void *method) {
    if (model && config().skipRepeats) {
        LabelDone now = {model, gGameFrame, at<uint32_t>(model, kLabelAngle), at<uint32_t>(model, kLabelScale),
                         at<uint8_t>(model, kLabelActive)};
        LabelDone &was = gLabelDone[((uintptr_t) model >> 4) * 2654435761u >> 22 & 1023];
        if (was.model == now.model && was.frame == now.frame && was.angle == now.angle && was.scale == now.scale &&
            was.active == now.active) {
            gLabelsSkipped++;
            return;
        }
        was = now;
    }
    gLabelsDone++;
    orig_LabelAngle(model, game, method);
}

void hookRepeats() {
    auto codeOf = [](void *k, const char *name, int params) {
        const void *m = k ? findMethod(k, name, params) : nullptr;
        return m ? *reinterpret_cast<void *const *>(m) : nullptr;
    };
    void *tmp = findClassIn("Unity.TextMeshPro.dll", "TMPro", "TMP_Text"), *setText = nullptr, *it = nullptr;
    while (const void *m = tmp ? gA.class_get_methods(tmp, &it) : nullptr) {
        if (strcmp(gA.method_get_name(m), "SetText") == 0 && gA.method_get_param_count(m) == 1 &&
            typeName(gA.method_get_param(m, 0)) == "System.String") setText = *reinterpret_cast<void *const *>(m);
    }
    oTmpText = instOff(tmp, "m_text");
    void *update = codeOf(findClass("CInGameTextBox"), "Update", 0);
    bool texts = oTmpText && setText && update &&
                 hookFunction(setText, (void *) my_SetText, (void **) &orig_SetText, "TMP_Text.SetText") &&
                 hookFunction(update, (void *) my_TextBoxUpdate, (void **) &orig_TextBoxUpdate, "CInGameTextBox.Update");
    // the label's fields have no readable names: make sure the code still reads them from the same places
    auto *label = static_cast<const uint32_t *>(codeOf(findClass("CMD5_Model"), "setFloatyLabelAngle", 1));
    bool known = label && label[0x210 / 4] == 0x39442268 && label[0x264 / 4] == 0xbd411660 && label[0x294 / 4] == 0xbd40f662;
    bool labels = known && hookFunction((void *) label, (void *) my_LabelAngle, (void **) &orig_LabelAngle,
                                        "CMD5_Model.setFloatyLabelAngle");
    LOGI("repeats: message box %s, name labels %s", texts ? "ok" : "left alone", labels ? "ok" : "left alone");
}

void reportRepeats(int frames) {
    LOGI("repeats: a frame, %.2f message texts left out, name labels %.1f turned and %.1f left out",
         (double) gTextsSkipped / frames, (double) gLabelsDone / frames, (double) gLabelsSkipped / frames);
    gTextsSkipped = gLabelsDone = gLabelsSkipped = 0;
}
#else
uint32_t gGameFrame = 1;
void hookRepeats() {}
void reportRepeats(int) {}
#endif

void my_CtrlUpdate(void *self, const void *method) {
    ++gGameFrame;
    orig_CtrlUpdate(self, method);
    worldTick();
}

// Freeze recorder: how often the script memory was cleaned up, and who asks for the asset cleanup.
int (*gCollectionCount)(int, const void *) = nullptr;
void *(*orig_UnloadUnused)(const void *) = nullptr;

void *my_UnloadUnused(const void *method) {
    freezeAssetCleanup((uintptr_t) __builtin_return_address(0));
    return orig_UnloadUnused(method);
}

void hookFreezeSources() {
    auto codeOf = [](void *k, const char *name, int params) {
        const void *m = k ? findMethod(k, name, params) : nullptr;
        return m ? *reinterpret_cast<void *const *>(m) : nullptr;
    };
    gCollectionCount = reinterpret_cast<int (*)(int, const void *)>(
            codeOf(findClassIn("mscorlib.dll", "System", "GC"), "CollectionCount", 1));
    void *unload = codeOf(findClassIn("UnityEngine.CoreModule.dll", "UnityEngine", "Resources"), "UnloadUnusedAssets", 0);
    bool ok = unload && hookFunction(unload, (void *) my_UnloadUnused, (void **) &orig_UnloadUnused, "Resources.UnloadUnusedAssets");
    LOGI("freeze recorder: script cleanup counter %s, asset cleanup %s", gCollectionCount ? "ok" : "missing", ok ? "ok" : "missing");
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
    if (!config().worldTweaks) LOGI("world: world_tweaks=0, draw limits left alone");
    resolve();
    hookDamage();
    hookAggro();
    hookChat();
    if (config().worldTweaks) hookSceneryRange();
    hookFreezeSources();
    hookRepeats();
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

// Java: the names to flag in chat rolls, one "name key\tLABEL" a line (replaces the list).
// "B <boss template ids>\nH <haste effect ids>\n" from ShaderFxRoll; "" stops the roll check.
void addonsRollWatch(const std::string &spec) {
    std::unordered_set<int32_t> bosses, haste, raids;
    std::vector<RollArea> areas;
    size_t pos = 0;
    while (pos < spec.size()) {
        size_t e = spec.find('\n', pos);
        std::string ln = spec.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        RollArea a{};
        if (ln.rfind("A ", 0) == 0 &&
            sscanf(ln.c_str() + 2, "%d %d %f %f %f %f %d", &a.index, &a.zone, &a.x, &a.y, &a.z, &a.radius, &a.raid) >= 6)
            areas.push_back(a);
        std::unordered_set<int32_t> *into = ln.rfind("B", 0) == 0 ? &bosses : ln.rfind("H", 0) == 0 ? &haste : ln.rfind("R", 0) == 0 ? &raids : nullptr;
        if (into) {
            const char *c = ln.c_str() + 1;
            char *end = nullptr;
            for (long v = strtol(c, &end, 10); end != c; c = end, v = strtol(c, &end, 10)) into->insert((int32_t) v);
        }
        if (e == std::string::npos) break;
        pos = e + 1;
    }
    std::lock_guard<std::mutex> l(gRollLock);
    gRollBosses.swap(bosses);
    gRollHaste.swap(haste);
    gRollRaids.swap(raids);
    gRollAreas.swap(areas);
    if (gRollBosses.empty()) gRollOut.clear();
}

void addonsChatFlags(const std::string &list) {
    std::unordered_map<std::string, std::string> m;
    size_t pos = 0;
    while (pos < list.size()) {
        size_t e = list.find('\n', pos);
        std::string ln = list.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        size_t t = ln.find('\t');
        if (t != std::string::npos && t > 0) m[nameKey(ln.substr(0, t))] = ln.substr(t + 1);
        if (e == std::string::npos) break;
        pos = e + 1;
    }
    std::lock_guard<std::mutex> l(gChatLock);
    gChatFlags.swap(m);
}

std::string gameMethodAt(uintptr_t address) {
    size_t count = 0;
    const void **as = gA.domain_get_assemblies(gA.domain_get(), &count);
    uintptr_t best = 0;
    std::string name = "unknown";
    for (size_t a = 0; a < count; a++) {
        const void *img = gA.assembly_get_image(as[a]);
        for (size_t i = 0, n = gA.image_get_class_count(img); i < n; i++) {
            void *k = gA.image_get_class(img, i), *it = nullptr;
            if (!k) continue;
            while (const void *m = gA.class_get_methods(k, &it)) {
                uintptr_t code = *reinterpret_cast<const uintptr_t *>(m);
                if (code <= address && code > best) {
                    best = code;
                    name = className(k) + "." + gA.method_get_name(m);
                }
            }
        }
    }
    char off[24];
    snprintf(off, sizeof(off), " +0x%zx", (size_t) (address - best));
    return name + off;
}

void worldTick() {
    if (!gReadyForTicks.load()) return;
    freezeGameTick(gA.gc_get_used_size ? gA.gc_get_used_size() : 0, gCollectionCount ? gCollectionCount(0, nullptr) : 0);
    static double nextLimits = nowSec() + 2, nextAttach = 0, nextReport = 0, spent = 0;
    static int frames = 0;
    // Sample independently of frame rate. A slow frame rate must not expire active fog.
    static double nextFog=0;
    double now=nowSec();
    perfGameTick();
    if (now>=nextFog) {
        PerfScope perf(kPerfFog);
        refreshZoneFog();
        nextFog=now+0.10;
    }
    {
        PerfScope perf(kPerfWorld);
        FreezeTimer timer(kFreezeLimits);
        if (due(nextLimits, 2.0)) applyOnMainThread();
        if (due(nextAttach, 0.5)) attachRenderEvent();
    }
    {
        PerfScope perf(kPerfWorld);
        holdScenery();                           // every frame: the game recomputes it
        if (config().worldTweaks) holdZoom();
    }
    projectionRead=false;
    {
        FreezeTimer timer(kFreezeAddons);
        {
            PerfScope perf(kPerfShared);
            addonsOnMainThread();
        }
        if (!projectionRead && zoneFogActive) {
            PerfScope perf(kPerfFog);
            readCameraWithoutLabels();
        }
    }
    spent += nowSec() - now;
    ++frames;
    if (due(nextReport, 5.0)) {
        double work = gWorkNs.exchange(0) / 1e6;
        if (config().stats)
            LOGI("game thread: BlackBox FX takes %.3f ms a frame; overlays %.3f ms a frame on %s (%d frames)",
                 spent * 1000 / frames, work / frames, config().addonThread ? "our own thread" : "the same thread (included)", frames);
        if (config().stats) reportRepeats(frames);
        spent = 0;
        frames = 0;
    }
}

int addonsVersion() { return gVersion; }

// Boss deaths seen since the last snapshot: each one is handed over once.
std::string takeKills() {
    std::lock_guard<std::mutex> l(gKillLock);
    std::string k;
    k.swap(gKills);
    return k;
}

std::string takeRolls() {
    std::lock_guard<std::mutex> l(gRollLock);
    std::string k;
    k.swap(gRollOut);
    return k;
}

std::string addonsSnapshot() {
    std::lock_guard<std::mutex> l(gSnapLock);
    if (!config().addonNameplates || nowSec() - gPlatesAt > 1.0) gPlates.clear();  // stale: the game isn't ticking
    // W = in the world (the overlay hides the meter on the title screen / character select)
    return std::string("V|1\n") + (gAddonInWorld ? (gAddonInCombat ? "W|1|1\n" : "W|1|0\n") : "") + gPlates +
           (config().addonMeter && gAddonInWorld ? gMeter : std::string()) +
           (config().addonParty && gAddonInWorld ? gParty : std::string()) +
           (!gSelectNote.empty() && nowSec() - gSelectNoteAt < 2.0 ? "N|" + gSelectNote + "\n" : std::string()) +
           takeKills() + takeRolls();
}

void addonsMeterReset() {
    std::lock_guard<std::mutex> l(gMeterLock);
    gNewHits.clear();
    gHitsReset = true;
}

void addonsSelectMember(int serverId) { gSelectRequest = serverId; }  // done on the game's thread

void startWorldTweaks() {
    pthread_t t;
    if (pthread_create(&t, nullptr, worldThread, nullptr) == 0) pthread_detach(t);
}

}  // namespace fx
