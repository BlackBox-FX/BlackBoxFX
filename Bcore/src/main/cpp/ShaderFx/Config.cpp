#include "Common.h"
#include "DefaultShaders.h"

#include <climits>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <cerrno>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

#include "Dobby/dobby.h"

namespace fx {

Config &config() {
    static Config instance;
    return instance;
}

std::string path(const std::string &name) {
    return std::string(kDir) + "/" + name;
}

std::string currentPreset() {
    std::lock_guard<std::mutex> g(config().lock);
    return config().preset;
}

void setPreset(const std::string &name) {
    {
        std::lock_guard<std::mutex> g(config().lock);
        config().preset = name;
    }
    config().generation++;
}

std::string currentLut() {
    std::lock_guard<std::mutex> g(config().lock);
    return config().lut;
}

double nowSec() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

bool threadNameIs(const char *name) {
    char current[17] = {0};
    prctl(PR_GET_NAME, current, 0, 0, 0);
    return strcmp(current, name) == 0;
}

// The game's GL work happens on Unity's threads (UnityGfxDeviceW / UnityMain). Android draws its
// own UI (the BlackBox menu, dialogs) with GL in the same process, on RenderThread / hwuiTask*, with
// its own texture/framebuffer numbers - every hook must leave those alone. Cached per thread
// (both answers; a thread named Unity* later is re-checked until it matches).
bool isUnityThread() {
    thread_local int state = 0;  // 0 unknown, 1 Unity, -1 other (re-checked every 256 calls)
    thread_local unsigned calls = 0;
    if (state == 1) return true;
    if (state == -1 && (++calls & 255) != 0) return false;
    char name[17] = {0};
    prctl(PR_GET_NAME, name, 0, 0, 0);
    state = strncmp(name, "Unity", 5) == 0 ? 1 : -1;
    return state == 1;
}

bool readFile(const std::string &file, std::string &out) {
    int fd = open(file.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    out.clear();
    char buf[8192];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) out.append(buf, n);
    close(fd);
    return true;
}

void writeFile(const std::string &file, const std::string &content) {
    int fd = open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return;
    write(fd, content.data(), content.size());
    close(fd);
}

long mtimeOf(const std::string &file) {
    struct stat st{};
    if (stat(file.c_str(), &st) != 0) return -1;
    // Milliseconds, never negative (that means "no such file"): where long has 32 bits only the lower part fits.
    return (long) (((int64_t) st.st_mtim.tv_sec * 1000 + st.st_mtim.tv_nsec / 1000000) & LONG_MAX);
}

void *findSymbol(const char *library, const char *name) {
    void *handle = dlopen(library, RTLD_NOW | RTLD_NOLOAD);
    if (handle == nullptr) handle = dlopen(library, RTLD_NOW);
    return handle ? dlsym(handle, name) : nullptr;
}

#if defined(__arm__)
// 32-bit: Dobby writes 8 bytes (10 at a Thumb address that isn't a multiple of 4). Unity has functions that are a
// single 4-byte jump (Application.set_targetFrameRate): hooking one destroys the start of the function after it, and
// the game crashes on start (seen on a Galaxy Tab A SM-T510). True: the function ends before the hook would.
static bool tooShortToHook(const void *address) {
    const uintptr_t at = (uintptr_t) address;
    if (!(at & 1)) {  // ARM: always jumping away in the first of the two instructions?
        const uint32_t insn = *(const uint32_t *) at;
        return (insn & 0xFF000000u) == 0xEA000000u ||   // b
               (insn & 0xFFFFFFF0u) == 0xE12FFF10u ||   // bx
               (insn & 0xFFFF8000u) == 0xE8BD8000u;     // pop {.., pc}
    }
    const uint16_t *code = (const uint16_t *) (at & ~(uintptr_t) 1);
    const int need = ((uintptr_t) code & 2) ? 5 : 4;  // halfwords
    for (int i = 0; i < need;) {
        const uint16_t a = code[i];
        const bool wide = (a & 0xF800) >= 0xE800;
        const uint16_t b = wide ? code[i + 1] : 0;
        const bool leaves = wide ? ((a & 0xF800) == 0xF000 && (b & 0xD000) == 0x9000) ||  // b.w
                                   (a == 0xE8BD && (b & 0x8000))                          // pop.w {.., pc}
                                 : (a & 0xF800) == 0xE000 ||                              // b
                                   (a & 0xFF87) == 0x4700 ||                              // bx
                                   (a & 0xFF00) == 0xBD00;                                // pop {.., pc}
        i += wide ? 2 : 1;
        if (leaves) return i < need;
    }
    return false;
}
#endif

bool hookFunction(void *address, void *replacement, void **orig, const char *what) {
    static std::mutex hookLock;
    static std::set<void *> hooked;
    if (address == nullptr) return false;
    std::lock_guard<std::mutex> g(hookLock);
    if (hooked.count(address)) return false;
#if defined(__arm__)
    if (tooShortToHook(address)) {
        return false;
    }
#endif
    // Dobby writes up to 16 bytes at the function but only makes the page it starts on writable.
    // A function within 16 bytes of a page end (seen on a Galaxy S21 FE, Android 14) then crashes
    // the game on start: make the next page writable too, and put it back after.
    const uintptr_t page = (uintptr_t) sysconf(_SC_PAGESIZE);
    const uintptr_t start = (uintptr_t) address & ~(page - 1), next = start + page;
    const bool spans = (uintptr_t) address + 16 > next;
    if (spans) mprotect((void *) next, page, PROT_READ | PROT_WRITE | PROT_EXEC);
    const int rc = DobbyHook(address, replacement, orig);
    if (spans) {
        mprotect((void *) next, page, PROT_READ | PROT_EXEC);
        __builtin___clear_cache((char *) next, (char *) next + 16);
    }
    if (rc != 0) {
        return false;
    }
    hooked.insert(address);
    return true;
}

namespace {

std::string trim(const std::string &s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

int rewriteBits(const std::string &v) {  // "models,effects", "all"; same order as the Rewrite list in GameRewriteFx.h
    static const char *names[] = {"models", "effects", "bones", "labels", "materials", "scenery", "cleanup", "touch", "entities",
                                  "skills", "compass", "water", "loading", "time", "mobs", "network", "events", "deaths",
                                  "icons", "countdown", "animation", "companions", "logs", "loadscreen", "rigid", "database", "background", "merge", "blending", "grabs", "poses", "joined"};
    if (v.find("all") != std::string::npos) return -1;
    int bits = 0;
    for (int i = 0; i < 32; i++) if (v.find(names[i]) != std::string::npos) bits |= (int) (1u << i);
    return bits;
}
bool parseBool(const std::string &v) {
    return v == "1" || v == "true" || v == "on" || v == "yes";
}

std::string makeCube(const char *title, int size, void (*grade)(float &, float &, float &)) {
    std::string out = std::string("TITLE \"") + title + "\"\nLUT_3D_SIZE " + std::to_string(size) + "\n";
    char line[64];
    for (int b = 0; b < size; b++) {
        for (int g = 0; g < size; g++) {
            for (int r = 0; r < size; r++) {
                float R = r / float(size - 1), G = g / float(size - 1), B = b / float(size - 1);
                grade(R, G, B);
                snprintf(line, sizeof(line), "%.5f %.5f %.5f\n",
                         fminf(fmaxf(R, 0.f), 1.f), fminf(fmaxf(G, 0.f), 1.f), fminf(fmaxf(B, 0.f), 1.f));
                out += line;
            }
        }
    }
    return out;
}

float filmCurve(float x) {
    float t = x * x * (3.0f - 2.0f * x);
    return x + (t - x) * 0.35f;
}

void gradeWarmFilm(float &r, float &g, float &b) {
    r = filmCurve(r) * 1.04f + 0.01f;
    g = filmCurve(g) * 1.00f + 0.005f;
    b = filmCurve(b) * 0.92f + 0.02f;
    float l = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    r = l + (r - l) * 1.08f;
    g = l + (g - l) * 1.08f;
    b = l + (b - l) * 1.08f;
}

void gradeTealOrange(float &r, float &g, float &b) {
    float l = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    float shadow = 1.0f - fminf(l * 1.6f, 1.0f);
    float highlight = fmaxf(l * 1.6f - 0.6f, 0.0f);
    r += -0.05f * shadow + 0.07f * highlight;
    g += 0.01f * shadow + 0.02f * highlight;
    b += 0.07f * shadow - 0.06f * highlight;
    r = filmCurve(r);
    g = filmCurve(g);
    b = filmCurve(b);
}

}

int effectiveFps() {
    int fps = config().targetFps.load();
    int level = config().thermalGuard ? config().thermalLevel.load() : 0;
    int cap = level >= 2 ? 30 : level == 1 ? 45 : 0;
    if (cap == 0) return fps;
    return fps <= 0 ? cap : std::min(fps, cap);
}

std::map<std::string, float> parseConstFloats(const std::string &source) {
    std::map<std::string, float> values;
    size_t pos = 0;
    while ((pos = source.find("const float", pos)) != std::string::npos) {
        size_t lineEnd = source.find('\n', pos);
        std::string line = source.substr(pos, lineEnd == std::string::npos ? std::string::npos : lineEnd - pos);
        pos += 11;
        char name[64];
        float value;
        if (sscanf(line.c_str(), "const float %63[A-Za-z0-9_] = %f", name, &value) == 2) values[name] = value;
    }
    return values;
}

std::string applyConstFloats(std::string source, const std::map<std::string, float> &values) {
    for (const auto &kv : values) {
        std::string decl = "const float " + kv.first;
        size_t pos = source.find(decl);
        while (pos != std::string::npos) {
            size_t after = pos + decl.size();
            if (after < source.size() && (isalnum((unsigned char) source[after]) || source[after] == '_')) {
                pos = source.find(decl, after);
                continue;
            }
            size_t eq = source.find('=', after);
            size_t semi = source.find(';', eq);
            if (eq == std::string::npos || semi == std::string::npos) break;
            char buf[32];
            snprintf(buf, sizeof(buf), " %g", kv.second);
            std::string num = buf;
            if (num.find('.') == std::string::npos && num.find('e') == std::string::npos) num += ".0";
            source.replace(eq + 1, semi - eq - 1, num);
            break;
        }
    }
    return source;
}

void loadConfig() {
    std::string text;
    if (!readFile(path("config.txt"), text)) return;
    Config &c = config();
    if (text.find("rewrites_off") == std::string::npos) { c.rewritesOff = 0; c.pagesOff = false; c.batchOff = false; c.directOff = false; c.jobsOff = false; c.particlesOff = false; c.parallelOff = false; }  // the line is gone: all parts on again
    bool master = true, plates = true, party = false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = trim(text.substr(pos, end - pos));
        pos = end + 1;
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(line.substr(0, eq));
        std::string v = trim(line.substr(eq + 1));
        float f = (float) atof(v.c_str());
        int i = atoi(v.c_str());
        if (key == "enabled") c.enabled = parseBool(v);
        else if (key == "mipmaps") c.mipmaps = parseBool(v);
        else if (key == "enhanced_smaa") c.enhancedSmaa = parseBool(v);
        else if (key == "fxaa") c.fxaa = parseBool(v);
        else if (key == "temporal_aa") c.temporalAa = std::max(0.0f, std::min(1.0f, f));
        else if (key == "texture_replace") c.textureReplace = parseBool(v);
        else if (key == "texture_dump") c.textureDump = parseBool(v);
        else if (key == "texture_budget_mb") c.textureBudgetMb = i;
        else if (key == "texture_rt_mips") c.textureRtMips = parseBool(v);
        else if (key == "texture_auto_mips") c.textureAutoMips = parseBool(v);
        else if (key == "texture_bc7") c.textureBc7 = parseBool(v);
        else if (key == "texture_bc7_levels") c.textureBc7Levels = i;
        else if (key == "texture_bc7_mutable") c.textureBc7Mutable = parseBool(v);
        else if (key == "hook_egl") c.hookEgl = parseBool(v);
        else if (key == "hook_textures") c.hookTextures = parseBool(v);
        else if (key == "hook_render_targets") c.hookRenderTargets = parseBool(v);
        else if (key == "spread_threads") c.spreadThreads = parseBool(v);
        else if (key == "gpu_skinning") c.gpuSkinning = parseBool(v);
        else if (key == "rewrites_off") { c.rewritesOff = rewriteBits(v); c.pagesOff = v.find("pages") != std::string::npos || v.find("all") != std::string::npos;
                                           c.directOff = v.find("direct") != std::string::npos || v.find("all") != std::string::npos;
                                           c.batchOff = v.find("batch") != std::string::npos || v.find("all") != std::string::npos;
                                           c.jobsOff = v.find("jobs") != std::string::npos || v.find("all") != std::string::npos;
                                           c.particlesOff = v.find("particles") != std::string::npos || v.find("all") != std::string::npos;
                                           c.parallelOff = v.find("parallel") != std::string::npos || v.find("all") != std::string::npos; }
        else if (key == "shader_text_limit") c.shaderTextLimit = parseBool(v);
        else if (key == "hook_draws") c.hookDraws = parseBool(v);
        else if (key == "render_event") c.renderEvent = parseBool(v);
        else if (key == "bloom") c.bloom = parseBool(v);
        else if (key == "bloom_threshold") c.bloomThreshold = f;
        else if (key == "bloom_radius") c.bloomRadius = f;
        else if (key == "lut_strength") c.lutStrength = f;
        else if (key == "hud_exclude") c.hudExclude = parseBool(v);
        else if (key == "particle_fx") c.particles = parseBool(v);
        else if (key == "show_particles_you") c.showParticles[kParticlesYou] = parseBool(v);
        else if (key == "show_particles_others") c.showParticles[kParticlesOthers] = parseBool(v);
        else if (key == "show_particles_spells") c.showParticles[kParticlesSpells] = parseBool(v);
        else if (key == "show_particles_other_spells") c.showParticles[kParticlesOtherSpells] = parseBool(v);
        else if (key == "show_particles_mob_spells") c.showParticles[kParticlesMobSpells] = parseBool(v);
        else if (key == "show_particles_mounts") c.showParticles[kParticlesMounts] = parseBool(v);
        else if (key == "show_particles_scenery") c.showParticles[kParticlesScenery] = parseBool(v);
        else if (key == "particle_flow") c.particleFlow = parseBool(v);
        else if (key == "particle_strength") c.particleStrength = std::isfinite(f) ? fminf(100.f,fmaxf(0.f,f))*0.01f : 0.8f;
        else if (key == "zone_fog_fix") c.zoneFogFix = parseBool(v);
        else if (key == "depth_effects") c.depthEffects = parseBool(v);
        else if (key == "camera_near") c.cameraNear = f;
        else if (key == "camera_far") c.cameraFar = f;
        else if (key == "color_depth") c.colorDepth = i;
        else if (key == "msaa") c.msaa = i;
        else if (key == "anisotropy") c.anisotropy = i;
        else if (key == "trilinear") c.trilinear = parseBool(v);
        else if (key == "unity_tweaks") c.unityTweaks = true;  // always on (the setting was removed)
        else if (key == "target_fps") c.targetFps = i;
        else if (key == "addon_thread") c.addonThread = i != 0;
        else if (key == "skip_repeats") c.skipRepeats = i != 0;
        else if (key == "shadow_distance") c.shadowDistance = f;
        else if (key == "shadow_resolution") c.shadowResolution = i;
        else if (key == "shadow_cascades") c.shadowCascades = i;
        else if (key == "lod_bias") c.lodBias = f;
        else if (key == "pixel_lights") c.pixelLights = i;
        else if (key == "texture_limit") c.textureLimit = i;
        else if (key == "world_tweaks") c.worldTweaks = parseBool(v);
        else if (key == "world_mob_draw") c.worldMobDraw = std::max(1, i);
        else if (key == "world_player_draw") c.worldPlayerDraw = std::max(1, i);
        else if (key == "world_draw_mult") c.worldDrawMult = std::max(0.1f, f);
        else if (key == "world_max_distance") c.worldMaxDistance = parseBool(v);
        else if (key == "world_entity_distance") c.worldEntityDistance = std::max(45.0f, std::min(90.0f, f));  // 45..90 m
        else if (key == "world_terrain_distance") c.worldTerrainDistance = f;
        else if (key == "thermal_limit") c.thermalLimit = f;
        else if (key == "addon_nameplates") c.addonNameplates = parseBool(v);
        else if (key == "addon_plates_players") c.addonPlatesPlayers = parseBool(v);
        else if (key == "addon_plates_npcs") c.addonPlatesNpcs = parseBool(v);
        else if (key == "addon_hide_names") c.addonHideGameNames = parseBool(v);
        else if (key == "addon_plate_distance") c.addonPlateDistance = std::max(10.0f, std::min(90.0f, f));
        else if (key == "addon_meter") c.addonMeter = parseBool(v);
        else if (key == "addon_party") c.addonParty = parseBool(v);
        else if (key == "addon_party_solo") c.addonPartySolo = parseBool(v);
        else if (key == "addon_plates_mine") c.addonPlatesMine = parseBool(v);
        else if (key == "addon_plates_mine_enemies") c.addonPlatesMineEnemies = parseBool(v);
        else if (key == "addon_party_mine") c.addonPartyMine = parseBool(v);
        else if (key == "addon_hide_game_party") c.addonHideGameParty = parseBool(v);
        else if (key == "addon_raid") c.addonRaid = parseBool(v);
        else if (key == "addon_aggro") master = parseBool(v);
        else if (key == "addon_aggro_plates") plates = parseBool(v);
        else if (key == "addon_aggro_party") party = parseBool(v);
        else if (key == "addon_timer") c.addonTimer = parseBool(v);
        else if (key == "addon_timer_boss") c.addonTimerBoss = parseBool(v);
        else if (key == "addon_meter_mode") c.addonMeterHeal = (v == "healing");
        else if (key == "world_zoom_out") c.worldZoomOut = std::max(1.0f, std::min(2.0f, f));
        else if (key == "addon_raid_range") c.addonRaidRange = std::max(20.0f, std::min(150.0f, f));
        else if (key == "preset" && !v.empty()) {
            std::lock_guard<std::mutex> g(c.lock);
            c.preset = v;
        } else if (key == "lut") {
            std::lock_guard<std::mutex> g(c.lock);
            c.lut = v;
        }
    }
    c.aggroPlates = master && plates && c.addonNameplates;
    c.aggroParty = master && party && c.addonParty;
    c.addonAggro = c.aggroPlates || c.aggroParty;
    c.generation++;
}

// Only migrate known Enhanced v1 and v2 defaults.
// Edited shaders with any other changes stay intact until Reset Enhanced.
static bool legacyEnhanced(const std::string &text) {
    uint64_t hash = 14695981039346656037ULL;
    for (unsigned char b : text) if (b != '\r') hash = (hash ^ b) * 1099511628211ULL;
    return hash == 0x960841ce987e619cULL || hash == 0x8f52becb3830fa06ULL || hash == 0xb8cc77f90a61b8c6ULL;
}

static void upgradeEnhanced(const std::string &file, const std::string &previous, const char *source) {
    std::string backup = file + ".pre-v3.bak", tmp = file + ".v3.tmp", check;
    if (mtimeOf(backup) < 0) writeFile(backup, previous);
    if (!readFile(backup, check) || check != previous) return;
    writeFile(tmp, source);
    if (!readFile(tmp, check) || check != source || rename(tmp.c_str(), file.c_str()) != 0) unlink(tmp.c_str());
}

void installDefaults() {
    mkdir("/sdcard/Download", 0775);
    mkdir(kDir, 0775);
    for (const auto &p : kDefaultPresets) {
        std::string file = path(std::string(p.name) + ".frag");
        std::string existing;
        if (!readFile(file, existing)) {
            writeFile(file, p.source);
        } else if (std::string(p.name) == "enhanced") {
            if (legacyEnhanced(existing)) upgradeEnhanced(file, existing, p.source);
        } else if (existing.find(SHADERFX_PRESET_TAG) == std::string::npos &&
                   existing.find("#version") == std::string::npos) {
            writeFile(file + ".bak", existing);
            writeFile(file, applyConstFloats(p.source, parseConstFloats(existing)));
        }
    }
    if (mtimeOf(path("warm_film.cube")) < 0) {
        writeFile(path("warm_film.cube"), makeCube("ShaderFx warm film", 17, gradeWarmFilm));
    }
    if (mtimeOf(path("teal_orange.cube")) < 0) {
        writeFile(path("teal_orange.cube"), makeCube("ShaderFx teal orange", 17, gradeTealOrange));
    }
    std::string existing;
    if (!readFile(path("config.txt"), existing) || existing.find("color_depth") == std::string::npos) {
        writeFile(path("config.txt"), kDefaultConfig);
    }
    writeFile(path("README.txt"), kReadme);
}

}
