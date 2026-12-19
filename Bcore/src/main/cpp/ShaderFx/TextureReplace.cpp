// HD texture replacement, in the style of emulator texture packs.
//
// Every 2D texture the game uploads is fingerprinted (64-bit hash of its level-0 data plus size
// and format). With texture_dump=1 the original is written to textures/dump/<key>.ktx; when
// textures/replace/<key>.png exists, that image is uploaded instead (any size, typically an
// AI-upscaled version of the dump) with a full mipmap chain, and the game's own mip levels
// for that texture are dropped.
//
// textures/replace/<key>.ktx (BC7 with its full mip chain, made on the PC by shaderfx_textures.py
// compress) is preferred over the PNG: it stays compressed on the GPU (1 byte per pixel instead of
// 4, no mipmap generation), so 4x as many HD textures fit in texture_budget_mb. The budget counts
// textures that are alive: a texture the game deletes gives its share back.
//
// Immutable textures (glTexStorage2D + glTex[Compressed]SubImage2D, which is how Unity uploads
// on GLES3) cannot be resized once allocated, so their storage is deferred until the level-0
// data arrives. Anything that needs the storage earlier (framebuffer attach, copy, mipmap
// generation, a partial or non-zero-level upload) allocates it as the game asked.

#include "Common.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include <dirent.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <set>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO_WRITE
#define STBI_ASSERT(x) ((void) 0)
#include "third_party/stb_image.h"

namespace fx {

// Provided by RenderTargetFx (it owns the glTexStorage2D / glTexImage2D / glFramebufferTexture2D
// hooks and forwards to us).
void *rtOrigTexStorage2D();
void *rtOrigTexImage2D();

namespace {

using TexStorageFn = void (*)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
using TexImageFn = void (*)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);

void (*orig_glCompressedTexImage2D)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void *) = nullptr;
void (*orig_glCompressedTexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei,
                                       const void *) = nullptr;
void (*orig_glTexSubImage2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *) = nullptr;
void (*orig_glDeleteTextures)(GLsizei, const GLuint *) = nullptr;
void (*orig_glCopyTexSubImage2D)(GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei) = nullptr;
void (*orig_glGenerateMipmap)(GLenum) = nullptr;
void *gSpare[16];

std::string texDir() { return std::string(kDir) + "/textures"; }
std::string dumpDir() { return texDir() + "/dump"; }
std::string replaceDir() { return texDir() + "/replace"; }

// ---------------------------------------------------------------------------------------------
// Formats

bool isCompressed(GLenum f) {
    return (f >= 0x9270 && f <= 0x9279) ||                  // ETC2 / EAC
           f == 0x8D64 ||                                   // ETC1
           (f >= 0x93B0 && f <= 0x93BD) ||                  // ASTC RGBA
           (f >= 0x93D0 && f <= 0x93DD) ||                  // ASTC sRGB
           (f >= 0x83F0 && f <= 0x83F3) ||                  // S3TC / DXT
           (f >= 0x8C00 && f <= 0x8C03);                    // PVRTC
}

bool isSrgb(GLenum f) {
    return f == GL_SRGB8_ALPHA8 || f == GL_SRGB8 || f == 0x9275 || f == 0x9277 || f == 0x9279 ||
           (f >= 0x93D0 && f <= 0x93DD);
}

// Uncompressed storage formats we are willing to defer (colour textures; never depth/float,
// which are render targets).
bool deferrableUncompressed(GLenum f) {
    return f == GL_RGBA8 || f == GL_SRGB8_ALPHA8 || f == GL_RGB8 || f == GL_RGB565 || f == GL_RGBA4 ||
           f == GL_RGB5_A1 || f == GL_R8 || f == GL_RG8;
}

int bytesPerPixel(GLenum format, GLenum type) {
    if (type == GL_UNSIGNED_SHORT_5_6_5 || type == GL_UNSIGNED_SHORT_4_4_4_4 || type == GL_UNSIGNED_SHORT_5_5_5_1)
        return 2;
    if (type != GL_UNSIGNED_BYTE) return 0;
    switch (format) {
        case GL_RGBA: return 4;
        case GL_RGB: return 3;
        case GL_RG:
        case GL_LUMINANCE_ALPHA: return 2;
        case GL_RED:
        case GL_LUMINANCE:
        case GL_ALPHA: return 1;
        default: return 0;
    }
}

// ---------------------------------------------------------------------------------------------
// Hashing (64-bit, word-at-a-time multiply/rotate; fast enough for every upload)

uint64_t hashBytes(const uint8_t *p, size_t n, uint64_t seed) {
    const uint64_t k1 = 0x9E3779B185EBCA87ULL, k2 = 0xC2B2AE3D27D4EB4FULL;
    uint64_t h = seed ^ (n * k1);
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        w *= k2;
        w = (w << 31) | (w >> 33);
        h ^= w * k1;
        h = ((h << 27) | (h >> 37)) * k1 + 0x52DCE729;
    }
    for (; i < n; i++) {
        h ^= p[i] * k1;
        h = ((h << 11) | (h >> 53)) * k2;
    }
    h ^= h >> 33;
    h *= k2;
    h ^= h >> 29;
    h *= k1;
    h ^= h >> 32;
    return h;
}

// ---------------------------------------------------------------------------------------------
// Pixel-unpack state helpers

struct Unpack {
    GLint pbo = 0, alignment = 4, rowLength = 0, skipRows = 0, skipPixels = 0;
    void read() {
        pbo = unpackBufferBinding();
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &rowLength);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS, &skipRows);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &skipPixels);
    }
    void setTight() const {
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    }
    void restore() const {
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
        glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, rowLength);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, skipRows);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, skipPixels);
    }
    // Client-memory data we can read directly (no PBO, no sub-rectangle unpacking).
    bool plain() const { return pbo == 0 && rowLength == 0 && skipRows == 0 && skipPixels == 0; }
};

// ---------------------------------------------------------------------------------------------
// State

struct TexState {
    bool deferred = false;   // storage requested but not yet allocated
    GLsizei levels = 1;
    GLenum internal = 0;
    GLsizei width = 0, height = 0;
    bool replaced = false;   // game uploads to this texture are now ignored
    bool autoMip = false;    // the game made it without mipmaps; we keep a generated chain on it
    bool mipFailed = false;  // the driver refused a chain for this render texture: don't retry every frame
    long long bytes = 0;     // GPU memory our replacement uses (counted in the budget)
};

// The containers are created on first use, never as globals: ShaderFx's start-up code runs from
// a library constructor, which can run before this file's global constructors - a global
// unordered_set used then is still zeroed memory (that crashed with '__next_prime overflow').
std::mutex gLock;  // constexpr-constructed, safe as a global
std::unordered_map<GLuint, TexState> &texStates() { static auto *m = new std::unordered_map<GLuint, TexState>(); return *m; }
std::unordered_set<std::string> &replacements() { static auto *s = new std::unordered_set<std::string>(); return *s; }  // keys with a PNG in textures/replace
std::unordered_set<std::string> &replacementsKtx() { static auto *s = new std::unordered_set<std::string>(); return *s; }  // keys with a BC7 .ktx in textures/replace
std::unordered_set<std::string> &dumped() { static auto *s = new std::unordered_set<std::string>(); return *s; }        // keys already in textures/dump
bool gInstalled = false;

std::atomic<int> gSeen{0}, gDumpCount{0}, gReplacedCount{0}, gFailed{0};
std::atomic<long long> gReplacedBytes{0};
std::atomic<int> gAutoMipCount{0}, gRtMipRegens{0};

// Drops what we know about `tex` and returns its replacement memory to the budget. gLock held.
void forgetLocked(GLuint tex) {
    auto it = texStates().find(tex);
    if (it == texStates().end()) return;
    if (it->second.bytes) gReplacedBytes -= it->second.bytes;
    texStates().erase(it);
}
// Framebuffer -> textures attached to it that carry generated mipmaps (regenerated when the game
// stops drawing into that framebuffer).

// ---- Mipmaps for textures the game renders into (per-character combined textures) ----------
// Character looks are layered on the GPU into one render texture each, made without mipmaps.
// Nothing is done during the game's drawing: switching framebuffers only marks the textures it
// drew into; their mipmaps are generated once at the end of the frame (eglSwapBuffers).
std::unordered_map<GLuint, std::vector<GLuint>> &fboTargets() { static auto *m = new std::unordered_map<GLuint, std::vector<GLuint>>(); return *m; }
std::unordered_set<GLuint> &dirtyTargets() { static auto *s = new std::unordered_set<GLuint>(); return *s; }
bool isPow2(int v) { return v > 0 && (v & (v - 1)) == 0; }
// Power-of-two textures 128..2048, at most 2:1: what character composites look like. Frame
// buffers (screen-sized), shadow maps and post-processing targets don't match.
bool rtMipCandidate(int w, int h) {
    return isPow2(w) && isPow2(h) && std::min(w, h) >= 128 && std::max(w, h) <= 2048 && std::max(w, h) <= 2 * std::min(w, h);
}
std::map<GLenum, int> &formatCensus() { static auto *m = new std::map<GLenum, int>(); return *m; }

thread_local bool tInside = false;  // our own GL calls must not re-enter the hooks

struct Guard {
    bool was;
    Guard() : was(tInside) { tInside = true; }
    ~Guard() { tInside = was; }
};

bool bypass() { return tInside || renderHooksBusy() || !gInstalled || !isUnityThread(); }

GLuint boundTexture2D() {
    GLint t = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &t);
    return (GLuint) t;
}

std::string makeKey(uint64_t hash, int w, int h, GLenum internal, GLenum format, GLenum type) {
    char buf[64];
    if (format == 0) {
        snprintf(buf, sizeof(buf), "%016llx_%dx%d_c%04x", (unsigned long long) hash, w, h, internal);
    } else {
        snprintf(buf, sizeof(buf), "%016llx_%dx%d_u%04x-%04x", (unsigned long long) hash, w, h, format, type);
    }
    return buf;
}

void scanDir(const std::string &dir, const char *ext, std::unordered_set<std::string> &out) {
    DIR *d = opendir(dir.c_str());
    if (!d) return;
    size_t extLen = strlen(ext);
    while (dirent *e = readdir(d)) {
        std::string name = e->d_name;
        if (name.size() > extLen && name.compare(name.size() - extLen, extLen, ext) == 0) {
            out.insert(name.substr(0, name.size() - extLen));
        }
    }
    closedir(d);
}

void noteFormat(GLenum f) {
    int seen = ++gSeen;
    {
        std::lock_guard<std::mutex> g(gLock);
        formatCensus()[f]++;
    }
    if (seen == 50 || seen % 500 == 0) {
        std::string census;
        {
            std::lock_guard<std::mutex> g(gLock);
            for (const auto &kv : formatCensus()) {
                char buf[32];
                snprintf(buf, sizeof(buf), " 0x%04x:%d", kv.first, kv.second);
                census += buf;
            }
        }
        LOGI("textures: %d uploads | dumped %d | replaced %d (%lld MB) | formats%s", seen, gDumpCount.load(),
             gReplacedCount.load(), gReplacedBytes.load() >> 20, census.c_str());
    }
}

// ---------------------------------------------------------------------------------------------
// Dumping (KTX 1.1, level 0 only, written on a background thread)

struct DumpJob {
    std::string path;
    std::vector<uint8_t> bytes;
};
std::mutex gDumpLock;
std::condition_variable gDumpCv;
std::deque<DumpJob> &dumpQueue() { static auto *q = new std::deque<DumpJob>(); return *q; }
size_t gDumpQueuedBytes = 0;
constexpr size_t kMaxDumpQueueBytes = 256u << 20;

void dumpWorker() {
    for (;;) {
        DumpJob job;
        {
            std::unique_lock<std::mutex> g(gDumpLock);
            gDumpCv.wait(g, [] { return !dumpQueue().empty(); });
            job = std::move(dumpQueue().front());
            dumpQueue().pop_front();
            gDumpQueuedBytes -= job.bytes.size();
        }
        std::string tmp = job.path + ".part";
        FILE *f = fopen(tmp.c_str(), "wb");
        if (!f) continue;
        bool ok = fwrite(job.bytes.data(), 1, job.bytes.size(), f) == job.bytes.size();
        fclose(f);
        if (ok) rename(tmp.c_str(), job.path.c_str());
        else remove(tmp.c_str());
    }
}

void put32(std::vector<uint8_t> &v, uint32_t x) {
    v.push_back(x & 0xFF);
    v.push_back((x >> 8) & 0xFF);
    v.push_back((x >> 16) & 0xFF);
    v.push_back((x >> 24) & 0xFF);
}

// format == 0: compressed data of `internal`. Otherwise uncompressed rows with `alignment`.
void queueDump(const std::string &key, int w, int h, GLenum internal, GLenum format, GLenum type,
               const uint8_t *data, size_t size, int alignment) {
    {
        std::lock_guard<std::mutex> g(gLock);
        if (!dumped().insert(key).second) return;
    }
    std::vector<uint8_t> out;
    static const uint8_t id[12] = {0xAB, 'K', 'T', 'X', ' ', '1', '1', 0xBB, '\r', '\n', 0x1A, '\n'};
    out.insert(out.end(), id, id + 12);
    put32(out, 0x04030201);
    bool compressed = format == 0;
    int typeSize = compressed ? 1 : (type == GL_UNSIGNED_BYTE ? 1 : 2);
    put32(out, compressed ? 0 : type);
    put32(out, typeSize);
    put32(out, compressed ? 0 : format);
    put32(out, internal ? internal : format);
    put32(out, compressed ? GL_RGBA : format);
    put32(out, w);
    put32(out, h);
    put32(out, 0);  // depth
    put32(out, 0);  // array elements
    put32(out, 1);  // faces
    put32(out, 1);  // mip levels
    put32(out, 0);  // key/value bytes
    if (compressed) {
        put32(out, (uint32_t) size);
        out.insert(out.end(), data, data + size);
    } else {
        // KTX rows are 4-byte aligned.
        int bpp = bytesPerPixel(format, type);
        size_t row = (size_t) w * bpp;
        size_t srcStride = (row + alignment - 1) / alignment * alignment;
        size_t dstStride = (row + 3) / 4 * 4;
        put32(out, (uint32_t) (dstStride * h));
        size_t base = out.size();
        out.resize(base + dstStride * h, 0);
        for (int y = 0; y < h; y++) memcpy(&out[base + y * dstStride], data + y * srcStride, row);
    }
    while (out.size() % 4) out.push_back(0);

    std::lock_guard<std::mutex> g(gDumpLock);
    if (gDumpQueuedBytes + out.size() > kMaxDumpQueueBytes) {
        std::lock_guard<std::mutex> g2(gLock);
        dumped().erase(key);  // try again next time the game uploads it
        return;
    }
    gDumpQueuedBytes += out.size();
    dumpQueue().push_back({dumpDir() + "/" + key + ".ktx", std::move(out)});
    gDumpCount++;
    gDumpCv.notify_one();
}

// ---------------------------------------------------------------------------------------------
// Replacement

struct Image {
    int w = 0, h = 0;
    long long bytes = 0;
    stbi_uc *pixels = nullptr;
    ~Image() { if (pixels) stbi_image_free(pixels); }
};

// textures/replace_skip.txt: one key or key fragment per line (e.g. "_u1907-1401" = every plain RGB
// texture, which is what the game's lightmaps are). Matching textures keep the game's original.
std::vector<std::string> &skipList() { static auto *v = new std::vector<std::string>(); return *v; }

void loadSkipList() {
    std::string text;
    if (!readFile(texDir() + "/replace_skip.txt", text)) return;
    size_t s = 0;
    while (s < text.size()) {
        size_t e = text.find('\n', s);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(s, e - s);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty() && line[0] != '#') skipList().push_back(line);
        s = e + 1;
    }
    LOGI("texture replacement: %zu skip pattern(s) from replace_skip.txt", skipList().size());
}

bool skipped(const std::string &key) {
    for (const auto &p : skipList())
        if (key.find(p) != std::string::npos) return true;
    return false;
}

// textures/replaced_log.txt: every replacement this session, with the time (for finding which
// HD textures a zone uses). Rewritten each launch.
void logReplaced(const std::string &key, int w, int h, const char *kind) {
    if (!config().debugFiles) return;  // diagnostics only (debug_files=1)
    static FILE *f = nullptr;
    static bool opened = false;
    if (!opened) {
        opened = true;
        f = fopen((texDir() + "/replaced_log.txt").c_str(), "w");
    }
    if (!f) return;
    time_t t = time(nullptr);
    struct tm lt;
    localtime_r(&t, &lt);
    fprintf(f, "%02d:%02d:%02d %s %dx%d %s\n", lt.tm_hour, lt.tm_min, lt.tm_sec, key.c_str(), w, h, kind);
    fflush(f);
}

bool hasReplacement(const std::string &key) {
    std::lock_guard<std::mutex> g(gLock);
    if (replacements().count(key) == 0 && replacementsKtx().count(key) == 0) return false;
    return !skipped(key);
}

bool loadReplacement(const std::string &key, Image &img) {
    std::string file = replaceDir() + "/" + key + ".png";
    double t0 = nowSec();
    int comp = 0;
    stbi_set_flip_vertically_on_load_thread(1);  // PNGs are upright; GL rows start at the bottom
    img.pixels = stbi_load(file.c_str(), &img.w, &img.h, &comp, 4);
    if (!img.pixels) {
        if (gFailed++ < 20) LOGW("texture %s: could not read replacement (%s)", key.c_str(), stbi_failure_reason());
        return false;
    }
    long long bytes = (long long) img.w * img.h * 4 * 4 / 3;
    if (((gReplacedBytes.load() + bytes) >> 20) > config().textureBudgetMb.load()) {
        if (gFailed++ < 20) LOGW("texture %s: skipped, texture_budget_mb (%d) reached", key.c_str(),
                                 config().textureBudgetMb.load());
        return false;
    }
    img.bytes = bytes;
    int n = ++gReplacedCount;
    if (n <= 20 || n % 100 == 0) {
        LOGI("texture %s replaced with %dx%d (%.0f ms)", key.c_str(), img.w, img.h, (nowSec() - t0) * 1000.0);
    }
    return true;
}

int fullMipCount(int w, int h) {
    int levels = 1;
    for (int s = std::max(w, h); s > 1; s >>= 1) levels++;
    return levels;
}

// Uploads `img` into the currently bound texture. Immutable path: allocates storage itself.
void uploadReplacement(GLenum target, const Image &img, bool srgb, bool wantMips, bool immutable) {
    Guard guard;
    Unpack u;
    u.read();
    u.setTight();
    GLenum internal = srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8;
    int levels = wantMips ? fullMipCount(img.w, img.h) : 1;
    if (immutable) {
        reinterpret_cast<TexStorageFn>(rtOrigTexStorage2D())(target, levels, internal, img.w, img.h);
        orig_glTexSubImage2D(target, 0, 0, 0, img.w, img.h, GL_RGBA, GL_UNSIGNED_BYTE, img.pixels);
    } else {
        reinterpret_cast<TexImageFn>(rtOrigTexImage2D())(target, 0, internal, img.w, img.h, 0, GL_RGBA,
                                                          GL_UNSIGNED_BYTE, img.pixels);
        if (!wantMips) glTexParameteri(target, GL_TEXTURE_MAX_LEVEL, 0);
    }
    if (wantMips) {
        if (orig_glGenerateMipmap) orig_glGenerateMipmap(target);
        else glGenerateMipmap(target);
        // A 2x texture drawn small without mipmaps sparkles/looks pixelated (characters often
        // come without mips), so replacements always sample their full chain.
        glTexParameteri(target, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(target, GL_TEXTURE_MAX_LEVEL, levels - 1);
        glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    }
    u.restore();
}

bool autoMipCandidate(int w, int h, GLenum internal);

// Allocates deferred storage as the game asked (plus room for mipmaps, see autoMip). Caller holds no lock.
void materialize(GLuint tex, GLenum target) {
    TexState s;
    {
        std::lock_guard<std::mutex> g(gLock);
        auto it = texStates().find(tex);
        if (it == texStates().end() || !it->second.deferred) return;
        s = it->second;
        it->second.deferred = false;
    }
    GLsizei levels = s.levels;
    if (levels == 1 && autoMipCandidate(s.width, s.height, s.internal)) {
        levels = fullMipCount(s.width, s.height);  // room for the chain we generate after uploads
        std::lock_guard<std::mutex> g(gLock);
        texStates()[tex].autoMip = true;
    }
    Guard guard;
    reinterpret_cast<TexStorageFn>(rtOrigTexStorage2D())(target, levels, s.internal, s.width, s.height);
}

void materializeBound(GLenum target) {
    if (target != GL_TEXTURE_2D || bypass()) return;
    materialize(boundTexture2D(), target);
}

bool isReplaced(GLuint tex) {
    std::lock_guard<std::mutex> g(gLock);
    auto it = texStates().find(tex);
    return it != texStates().end() && it->second.replaced;
}

// ---- Generated mipmaps for textures the game ships/builds without any ----------------------
// Celtic Heroes' character, NPC, armour and weapon textures have no mipmaps (6155 of 6525 in its
// files), and the per-character textures it combines at run time have none either, so anything
// not right next to the camera is drawn by skipping texels: pixelated, sparkling characters.

bool autoMipFormat(GLenum internal) {
    return internal == GL_RGBA8 || internal == GL_SRGB8_ALPHA8 || internal == GL_RGB8 || internal == GL_RGB565 ||
           internal == GL_RGBA4 || internal == GL_RGB5_A1 || internal == GL_RGBA || internal == GL_RGB;
}

bool autoMipCandidate(int w, int h, GLenum internal) {
    return config().textureAutoMips && autoMipFormat(internal) && std::max(w, h) >= 64 && std::min(w, h) >= 16;
}

bool hasAutoMip(GLuint tex) {
    std::lock_guard<std::mutex> g(gLock);
    auto it = texStates().find(tex);
    return it != texStates().end() && it->second.autoMip;
}

void noteAutoMip(int w, int h, const char *how) {
    int n = ++gAutoMipCount;
    if (n <= 10 || n == 100 || n == 1000) LOGI("mipmaps generated for %dx%d texture (%s) - %d so far", w, h, how, n);
}

// Generates the chain for the texture bound to 	arget and switches it to trilinear filtering.
void generateMips(GLenum target) {
    static std::atomic<int> calls{0};
    if (calls++ < 3) LOGI("generating mipmaps (call %d)...", calls.load());
    Guard guard;
    if (orig_glGenerateMipmap) orig_glGenerateMipmap(target);
    else glGenerateMipmap(target);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
}

// ---- BC7 replacements (textures/replace/<key>.ktx, KTX 1.1, all mip levels) ----------------
constexpr GLenum kBc7 = 0x8E8C, kBc7Srgb = 0x8E8D;  // GL_COMPRESSED_RGBA_BPTC_UNORM / _SRGB_ALPHA
// Phones: ASTC 4x4 (the same pack made for mobile GPUs, which have no BC7)
constexpr GLenum kAstc = 0x93B0, kAstcSrgb = 0x93D0;  // GL_COMPRESSED_RGBA_ASTC_4x4 / SRGB8_ALPHA8_ASTC_4x4

// The file is memory-mapped (no read into a heap copy): the GPU upload reads straight from it.
// The file is read with one large read() into a per-thread buffer that is reused for every
// texture (no allocation per texture). One big sequential read is much faster than memory-mapping
// on /sdcard, which is a FUSE filesystem (on BlueStacks especially: mmap page faults became many
// small round trips while the texture uploaded = hitches).
struct MappedFile {
    const uint8_t *ptr = nullptr;
    size_t len = 0;
    size_t size() const { return len; }
    const uint8_t &operator[](size_t i) const { return ptr[i]; }
};

std::vector<uint8_t> &readBuffer() {
    thread_local std::vector<uint8_t> buf;
    return buf;
}

struct Ktx {
    int w = 0, h = 0;
    GLenum internal = 0;  // kBc7 or kAstc
    MappedFile file;
    std::vector<std::pair<size_t, uint32_t>> levels;  // offset, size
    long long bytes = 0;
};

// Which compressed pack formats the GPU takes; checked once with a context current.
bool bc7Supported() {
    static int ok = -1;
    if (ok < 0) {
        const char *ext = (const char *) glGetString(GL_EXTENSIONS);
        ok = ext && strstr(ext, "GL_EXT_texture_compression_bptc") ? 1 : 0;
        LOGI("BC7 texture replacements %s", ok ? "supported" : "not supported by this GPU");
    }
    return ok == 1;
}
bool astcSupported() {
    static int ok = -1;
    if (ok < 0) {
        const char *ext = (const char *) glGetString(GL_EXTENSIONS);
        ok = ext && strstr(ext, "GL_KHR_texture_compression_astc_ldr") ? 1 : 0;
        LOGI("ASTC texture replacements %s", ok ? "supported" : "not supported by this GPU");
    }
    return ok == 1;
}

bool loadKtx(const std::string &key, Ktx &k) {
    std::string file = replaceDir() + "/" + key + ".ktx";
    int fd = open(file.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st {};
    if (fstat(fd, &st) != 0 || st.st_size < 68) { close(fd); return false; }
    std::vector<uint8_t> &buf = readBuffer();
    if (buf.size() < (size_t) st.st_size) buf.resize((size_t) st.st_size);
    size_t got = 0;
    while (got < (size_t) st.st_size) {
        ssize_t r = read(fd, buf.data() + got, (size_t) st.st_size - got);
        if (r <= 0) break;
        got += (size_t) r;
    }
    close(fd);
    if (got != (size_t) st.st_size) return false;
    k.file.ptr = buf.data();
    k.file.len = got;
    auto u32 = [&](size_t off) { uint32_t v; memcpy(&v, &k.file[off], 4); return v; };
    k.internal = u32(28);
    if (k.file[0] != 0xAB || u32(12) != 0x04030201 || (k.internal != kBc7 && k.internal != kAstc)) {
        if (gFailed++ < 20) LOGW("texture %s: .ktx is not BC7 or ASTC 4x4", key.c_str());
        return false;
    }
    if (k.internal == kBc7 ? !bc7Supported() : !astcSupported()) {
        static std::atomic<int> told{0};
        if (told++ == 0)
            LOGW("this HD pack is %s, which this GPU can't use - install the %s pack", k.internal == kBc7 ? "BC7 (PC)" : "ASTC (phone)",
                 k.internal == kBc7 ? "phone" : "PC");
        return false;
    }
    k.w = (int) u32(36);
    k.h = (int) u32(40);
    uint32_t levels = std::max(1u, u32(56));
    size_t off = 64 + u32(60);
    for (uint32_t l = 0; l < levels; l++) {
        if (off + 4 > k.file.size()) return false;
        uint32_t size = u32(off);
        off += 4;
        if (off + size > k.file.size()) return false;
        k.levels.push_back({off, size});
        k.bytes += size;
        off += (size + 3) & ~3u;
    }
    if (((gReplacedBytes.load() + k.bytes) >> 20) > config().textureBudgetMb.load()) {
        if (gFailed++ < 20) LOGW("texture %s: skipped, texture_budget_mb (%d) reached", key.c_str(),
                                 config().textureBudgetMb.load());
        return false;
    }
    int c = ++gReplacedCount;
    if (c <= 20 || c % 100 == 0)
        LOGI("texture %s replaced with %dx%d %s, %zu levels (%lld MB in use)", key.c_str(), k.w, k.h,
             k.internal == kAstc ? "ASTC" : "BC7", k.levels.size(), gReplacedBytes.load() >> 20);
    return true;
}

// Uploads the BC7 chain into the bound texture. False (nothing allocated) if the GPU refused it.
bool uploadKtx(GLenum target, const Ktx &k, bool srgb, bool immutable) {
    Guard guard;
    Unpack u;
    u.read();
    u.setTight();
    GLenum fmt = k.internal == kAstc ? (srgb ? kAstcSrgb : kAstc) : (srgb ? kBc7Srgb : kBc7);
    while (glGetError() != GL_NO_ERROR) {}
    // Only levels of at least one whole 4x4 block: BlueStacks passes BC7 on to DirectX, which
    // drops the 2x2 / 1x1 levels - distant surfaces (sampling those) then came out black.
    int n = 0;
    while (n < (int) k.levels.size() && std::max(1, k.w >> n) >= 4 && std::max(1, k.h >> n) >= 4) n++;
    if (config().textureBc7Levels > 0) n = std::min(n, config().textureBc7Levels.load());
    if (n == 0) { u.restore(); return false; }
    // texture_bc7_mutable: send every level with glCompressedTexImage2D even where the game would
    // have made immutable storage (BlueStacks loses BC7 mip levels written with SubImage).
    if (config().textureBc7Mutable) immutable = false;
    if (immutable) {
        reinterpret_cast<TexStorageFn>(rtOrigTexStorage2D())(target, n, fmt, k.w, k.h);
        if (glGetError() != GL_NO_ERROR) { u.restore(); return false; }
    }
    int good = 0;  // levels the GPU accepted; sampling never goes past them
    for (int l = 0; l < n; l++) {
        int w = std::max(1, k.w >> l), h = std::max(1, k.h >> l);
        const uint8_t *d = &k.file[k.levels[l].first];
        if (immutable) orig_glCompressedTexSubImage2D(target, l, 0, 0, w, h, fmt, (GLsizei) k.levels[l].second, d);
        else orig_glCompressedTexImage2D(target, l, fmt, w, h, 0, (GLsizei) k.levels[l].second, d);
        GLenum err = glGetError();
        if (err != GL_NO_ERROR) {
            static std::atomic<int> warned{0};
            if (warned++ < 10) LOGW("BC7 %dx%d: level %d (%dx%d) refused (0x%x) - stopping the chain there", k.w, k.h, l, w, h, err);
            break;
        }
        good++;
    }
    if (good == 0) { u.restore(); return false; }
    n = good;
    glTexParameteri(target, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(target, GL_TEXTURE_MAX_LEVEL, n - 1);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, n > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    u.restore();
    return true;
}

// Level-0 data seen for `tex`: census, dump, and maybe replace. Returns true if replaced
// (storage + data now set by us).
bool handleLevel0(GLuint tex, GLenum target, int w, int h, GLenum internal, GLenum format, GLenum type,
                  const void *data, size_t size, int alignment, bool immutable, bool wantMips) {
    FreezeTimer timer(kFreezeTextures);
    PerfScope perf(kPerfTextures);
    noteFormat(format == 0 ? internal : (internal ? internal : format));
    uint64_t hash = hashBytes(static_cast<const uint8_t *>(data), size, ((uint64_t) w << 32) ^ h);
    std::string key = makeKey(hash, w, h, internal, format, type);
    if (config().textureDump) {
        queueDump(key, w, h, internal, format, type, static_cast<const uint8_t *>(data), size, alignment);
    }
    if (!hasReplacement(key)) return false;
    long long bytes = 0;
    bool haveKtx, havePng;
    {
        std::lock_guard<std::mutex> g(gLock);
        haveKtx = replacementsKtx().count(key) > 0;
        havePng = replacements().count(key) > 0;
    }
    bool done = false;
    if (haveKtx && config().textureBc7) {  // BC7 or ASTC; loadKtx checks the GPU takes it
        Ktx k;
        if (loadKtx(key, k) && uploadKtx(target, k, isSrgb(internal), immutable)) {
            done = true;
            bytes = k.bytes;
        }
    }
    if (!done && havePng) {
        Image img;
        if (!loadReplacement(key, img)) return false;
        uploadReplacement(target, img, isSrgb(internal), wantMips, immutable);
        bytes = img.bytes;
        done = true;
    }
    if (!done) return false;
    logReplaced(key, w, h, haveKtx && bytes && !havePng ? "bc7" : (haveKtx ? "bc7/png" : "png"));
    std::lock_guard<std::mutex> g(gLock);
    forgetLocked(tex);  // re-specified with new data: the old share goes back first
    gReplacedBytes += bytes;
    TexState &s = texStates()[tex];
    s.deferred = false;
    s.replaced = true;
    s.bytes = bytes;
    return true;
}

// ---------------------------------------------------------------------------------------------
// Hooks

void my_glCompressedTexImage2D(GLenum target, GLint level, GLenum internal, GLsizei w, GLsizei h, GLint border,
                               GLsizei size, const void *data) {
    if (target != GL_TEXTURE_2D || bypass()) {
        orig_glCompressedTexImage2D(target, level, internal, w, h, border, size, data);
        return;
    }
    GLuint tex = boundTexture2D();
    if (level > 0) {
        if (isReplaced(tex)) return;  // our mip chain is already complete
        orig_glCompressedTexImage2D(target, level, internal, w, h, border, size, data);
        return;
    }
    {
        std::lock_guard<std::mutex> g(gLock);
        forgetLocked(tex);  // mutable re-specification: forget previous state
    }
    Unpack u;
    u.read();
    if (data && u.pbo == 0 && size > 0 &&
        handleLevel0(tex, target, w, h, internal, 0, 0, data, (size_t) size, 4, false, true)) {
        return;
    }
    orig_glCompressedTexImage2D(target, level, internal, w, h, border, size, data);
}

void my_glCompressedTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format,
                                  GLsizei size, const void *data) {
    if (target != GL_TEXTURE_2D || bypass()) {
        orig_glCompressedTexSubImage2D(target, level, x, y, w, h, format, size, data);
        return;
    }
    GLuint tex = boundTexture2D();
    TexState s;
    {
        std::lock_guard<std::mutex> g(gLock);
        auto it = texStates().find(tex);
        if (it != texStates().end()) s = it->second;
    }
    if (s.replaced) return;
    if (s.deferred) {
        bool fullLevel0 = level == 0 && x == 0 && y == 0 && w == s.width && h == s.height;
        Unpack u;
        u.read();
        if (fullLevel0 && data && u.pbo == 0 && size > 0 &&
            handleLevel0(tex, target, w, h, s.internal, 0, 0, data, (size_t) size, 4, true, true)) {
            return;
        }
        materialize(tex, target);
    }
    orig_glCompressedTexSubImage2D(target, level, x, y, w, h, format, size, data);
}

void my_glTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format,
                        GLenum type, const void *data) {
    if (target != GL_TEXTURE_2D || bypass()) {
        orig_glTexSubImage2D(target, level, x, y, w, h, format, type, data);
        return;
    }
    GLuint tex = boundTexture2D();
    TexState s;
    {
        std::lock_guard<std::mutex> g(gLock);
        auto it = texStates().find(tex);
        if (it != texStates().end()) s = it->second;
    }
    if (s.replaced) return;
    if (s.deferred) {
        bool fullLevel0 = level == 0 && x == 0 && y == 0 && w == s.width && h == s.height;
        int bpp = bytesPerPixel(format, type);
        Unpack u;
        u.read();
        if (fullLevel0 && data && bpp > 0 && u.plain()) {
            size_t row = (size_t) w * bpp;
            size_t stride = (row + u.alignment - 1) / u.alignment * u.alignment;
            size_t size = stride * (h - 1) + row;
            if (handleLevel0(tex, target, w, h, s.internal, format, type, data, size, u.alignment, true, true)) {
                return;
            }
        }
        materialize(tex, target);
    }
    orig_glTexSubImage2D(target, level, x, y, w, h, format, type, data);
    if (level == 0 && hasAutoMip(tex)) {
        bool first = !s.autoMip;
        generateMips(target);
        if (first) noteAutoMip(s.width ? s.width : w, s.height ? s.height : h, "uploaded");
    }
}

void my_glDeleteTextures(GLsizei n, const GLuint *textures) {
    if (n > 0 && textures) {
        std::lock_guard<std::mutex> g(gLock);
        for (GLsizei i = 0; i < n; i++) forgetLocked(textures[i]);
        for (GLsizei i = 0; i < n; i++) dirtyTargets().erase(textures[i]);
        for (auto &kv : fboTargets()) {
            auto &v = kv.second;
            for (GLsizei i = 0; i < n; i++) v.erase(std::remove(v.begin(), v.end(), textures[i]), v.end());
        }
    }
    orig_glDeleteTextures(n, textures);
}

void my_glCopyTexSubImage2D(GLenum target, GLint level, GLint xo, GLint yo, GLint x, GLint y, GLsizei w, GLsizei h) {
    materializeBound(target);
    orig_glCopyTexSubImage2D(target, level, xo, yo, x, y, w, h);
}

void my_glGenerateMipmap(GLenum target) {
    if (target == GL_TEXTURE_2D && !bypass()) {
        GLuint tex = boundTexture2D();
        if (isReplaced(tex)) return;  // already has our mip chain
        materialize(tex, target);
    }
    orig_glGenerateMipmap(target);
}

void hookAll(const char *name, void *replacement, void **orig, int &spare) {
    void *addresses[] = {findSymbol("libGLESv3.so", name), findSymbol("libGLESv2.so", name)};
    for (void *address : addresses) {
        if (!address) continue;
        void **slot = *orig == nullptr ? orig : &gSpare[spare++ % 16];
        hookFunction(address, replacement, slot, name);
    }
}

const char *kReadme = R"(HD texture replacement
======================

dump/      With texture_dump=1 in config.txt, every texture the game loads is saved here once
           as <key>.ktx (the game's original data). Use the PC script shaderfx_textures.py to
           turn them into PNGs.
replace/   Put <key>.png here (same name as the dump, .png instead of .ktx) and the game shows
           that image instead, at whatever size it is, with full mipmaps. Upright images, as
           exported by the script. A <key>.ktx (BC7, made by "shaderfx_textures.py compress")
           is used in preference: it takes a quarter of the GPU memory. Applies the next time
           the game starts.

texture_budget_mb in config.txt caps the extra GPU memory used by replacements.
The keys depend on how the device stores textures, so a pack made on one device (or emulator)
may not match another.
)";

}  // namespace

bool textureReplaceActive() { return gInstalled; }

bool texReplaceIsReplaced(unsigned int texture) {
    return gInstalled && texture != 0 && (isReplaced(texture) || hasAutoMip(texture));
}

// After the game's glTexImage2D (mutable textures). screenSized ones are the game's frame buffers.
void texReplaceAfterTexImage2D(GLenumFx target, int level, int internal, int w, int h, const void *data,
                               bool screenSized) {
    if (target != GL_TEXTURE_2D || level != 0 || screenSized || bypass()) return;
    GLuint tex = boundTexture2D();
    if (!data) {  // a render texture: remember its size (mipmaps come at frame end, see texReplaceFlushMips)
        if (tex == 0) return;
        std::lock_guard<std::mutex> g(gLock);
        TexState &st = texStates()[tex];
        st.width = w;
        st.height = h;
        st.internal = (GLenum) internal;
        st.mipFailed = false;  // new storage: worth one new try
        return;
    }
    if (!autoMipCandidate(w, h, (GLenum) internal)) return;
    if (tex == 0 || isReplaced(tex)) return;
    {
        std::lock_guard<std::mutex> g(gLock);
        TexState &s = texStates()[tex];
        s.autoMip = true;
        s.width = w;
        s.height = h;
        s.internal = (GLenum) internal;
    }
    if (data) {
        generateMips(GL_TEXTURE_2D);
        noteAutoMip(w, h, "uploaded");
    }
    // No data: a render target - its chain is generated when the game finishes drawing into it.
}

// The game attached `texture` to framebuffer `fbo` (colour attachment 0).
void texReplaceOnAttach(unsigned int fbo, unsigned int texture, int w, int h) {
    if (bypass() || texture == 0) return;
    texReplaceMaterialize(texture);
    std::lock_guard<std::mutex> g(gLock);
    if (w <= 0 || h <= 0) {
        auto it = texStates().find(texture);
        if (it == texStates().end()) return;
        w = it->second.width;
        h = it->second.height;
    }
    if (fbo == 0 || !rtMipCandidate(w, h)) return;
    auto &v = fboTargets()[fbo];
    if (std::find(v.begin(), v.end(), texture) == v.end()) v.push_back(texture);
}

// The game is switching away from framebuffer `fbo`: only remembers what it drew into.
void texReplaceOnFramebufferLeave(unsigned int fbo) {
    if (!gInstalled || fbo == 0) return;
    std::lock_guard<std::mutex> g(gLock);
    auto it = fboTargets().find(fbo);
    if (it == fboTargets().end()) return;
    for (GLuint t : it->second) {
        auto st = texStates().find(t);
        if (st == texStates().end() || !st->second.mipFailed) dirtyTargets().insert(t);
    }
}

// End of frame (render thread, before the swap): generate mipmaps for drawn-into textures.
void texReplaceFlushMips() {
    if (!gInstalled || !config().textureRtMips) return;
    std::vector<GLuint> todo;
    {
        std::lock_guard<std::mutex> g(gLock);
        if (dirtyTargets().empty()) return;
        for (GLuint t : dirtyTargets()) {
            todo.push_back(t);
            if (todo.size() >= 24) break;
        }
        for (GLuint t : todo) dirtyTargets().erase(t);
    }
    GLint active = 0, previous = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    while (glGetError() != GL_NO_ERROR) {}
    for (GLuint t : todo) {
        if (!glIsTexture(t)) continue;
        glBindTexture(GL_TEXTURE_2D, t);
        GLint oldFilter = GL_LINEAR;
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &oldFilter);
        while (glGetError() != GL_NO_ERROR) {}  // judge this texture by its own errors only
        generateMips(GL_TEXTURE_2D);
        if (GLenum err = glGetError()) {
            while (glGetError() != GL_NO_ERROR) {}
            // Without a chain a mipmap filter would make the texture incomplete (black).
            if (!hasAutoMip(t)) glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, oldFilter);
            while (glGetError() != GL_NO_ERROR) {}
            std::lock_guard<std::mutex> g(gLock);
            TexState &st = texStates()[t];
            st.mipFailed = true;
            static int logs = 0;
            if (logs++ < 20)
                LOGI("no mipmaps on rendered texture %u (%dx%d format 0x%x): error 0x%x, not retried", t, st.width,
                     st.height, st.internal, err);
            continue;
        }
        bool first;
        {
            std::lock_guard<std::mutex> g(gLock);
            TexState &st = texStates()[t];
            first = !st.autoMip;
            st.autoMip = true;
        }
        if (first) {
            int n = ++gRtMipRegens;
            if (n <= 5 || n == 50 || n == 500) LOGI("mipmaps on rendered texture %u (%d textures so far)", t, n);
        }
    }
    glBindTexture(GL_TEXTURE_2D, (GLuint) previous);
    glActiveTexture((GLenum) active);
}

void installTextureReplaceHooks() {
    if (!config().textureReplace) {
        LOGI("texture replacement disabled in config");
        return;
    }
    mkdir(texDir().c_str(), 0777);
    mkdir(dumpDir().c_str(), 0777);
    mkdir(replaceDir().c_str(), 0777);
    std::string readme = texDir() + "/README.txt";
    if (mtimeOf(readme) < 0) writeFile(readme, kReadme);
    scanDir(replaceDir(), ".png", replacements());
    scanDir(replaceDir(), ".ktx", replacementsKtx());
    loadSkipList();
    scanDir(dumpDir(), ".ktx", dumped());
    if (!config().textureDump && replacements().empty() && replacementsKtx().empty()) {
        LOGI("texture replacement: nothing in textures/replace and dumping is off, hooks not installed");
        return;
    }
    if (!rtOrigTexStorage2D() || !rtOrigTexImage2D()) {
        LOGW("texture replacement unavailable (glTexStorage2D/glTexImage2D hooks missing)");
        return;
    }
    int spare = 0;
    hookAll("glCompressedTexImage2D", (void *) my_glCompressedTexImage2D, (void **) &orig_glCompressedTexImage2D, spare);
    hookAll("glCompressedTexSubImage2D", (void *) my_glCompressedTexSubImage2D,
            (void **) &orig_glCompressedTexSubImage2D, spare);
    hookAll("glTexSubImage2D", (void *) my_glTexSubImage2D, (void **) &orig_glTexSubImage2D, spare);
    hookAll("glDeleteTextures", (void *) my_glDeleteTextures, (void **) &orig_glDeleteTextures, spare);
    hookAll("glCopyTexSubImage2D", (void *) my_glCopyTexSubImage2D, (void **) &orig_glCopyTexSubImage2D, spare);
    hookAll("glGenerateMipmap", (void *) my_glGenerateMipmap, (void **) &orig_glGenerateMipmap, spare);
    if (!orig_glCompressedTexImage2D || !orig_glCompressedTexSubImage2D || !orig_glTexSubImage2D ||
        !orig_glDeleteTextures || !orig_glCopyTexSubImage2D || !orig_glGenerateMipmap) {
        LOGW("texture replacement: some upload hooks failed, staying off");
        return;
    }
    if (config().textureDump) std::thread(dumpWorker).detach();
    gInstalled = true;
    LOGI("texture replacement on: %zu compressed (BC7/ASTC) + %zu PNG replacement(s), dumping %s (%zu already dumped)",
         replacementsKtx().size(), replacements().size(), config().textureDump ? "on" : "off", dumped().size());
}

// Called from RenderTargetFx's glTexStorage2D hook.
bool texReplaceTexStorage2D(GLenumFx target, int levels, GLenumFx internal, int w, int h,
                            void (*)(GLenumFx, int, GLenumFx, int, int)) {
    if (target != GL_TEXTURE_2D || bypass()) return false;
    if (!isCompressed(internal) && !deferrableUncompressed(internal)) return false;
    GLuint tex = boundTexture2D();
    if (tex == 0) return false;
    std::lock_guard<std::mutex> g(gLock);
    forgetLocked(tex);
    TexState &s = texStates()[tex];
    s.deferred = true;
    s.levels = levels;
    s.internal = internal;
    s.width = w;
    s.height = h;
    return true;
}

// Called from RenderTargetFx's glTexImage2D hook (mutable, uncompressed uploads).
bool texReplaceTexImage2D(GLenumFx target, int level, int internal, int w, int h, int border,
                          GLenumFx format, GLenumFx type, const void *data,
                          void (*)(GLenumFx, int, int, int, int, int, GLenumFx, GLenumFx, const void *)) {
    if (target != GL_TEXTURE_2D || bypass()) return false;
    GLuint tex = boundTexture2D();
    if (level > 0) return isReplaced(tex);
    {
        std::lock_guard<std::mutex> g(gLock);
        forgetLocked(tex);
    }
    int bpp = bytesPerPixel(format, type);
    if (!data || bpp == 0) return false;
    Unpack u;
    u.read();
    if (!u.plain()) return false;
    size_t row = (size_t) w * bpp;
    size_t stride = (row + u.alignment - 1) / u.alignment * u.alignment;
    size_t size = stride * (h - 1) + row;
    return handleLevel0(tex, target, w, h, (GLenum) internal, format, type, data, size, u.alignment, false, true);
}

// Called from RenderTargetFx's glFramebufferTexture2D hook: render targets need real storage.
void texReplaceMaterialize(unsigned int texture) {
    if (bypass() || texture == 0) return;
    GLint previous = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    bool deferred;
    {
        std::lock_guard<std::mutex> g(gLock);
        auto it = texStates().find(texture);
        deferred = it != texStates().end() && it->second.deferred;
    }
    if (!deferred) return;
    glBindTexture(GL_TEXTURE_2D, texture);
    materialize(texture, GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, previous);
}

}  // namespace fx
