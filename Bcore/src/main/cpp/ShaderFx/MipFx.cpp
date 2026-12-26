// Smaller sizes (mipmaps) for textures the game ships without any.
//
// Celtic Heroes 6.17 has them for its zones, but not for characters, armour, weapons and some particles: 5,955 textures.
// Drawn small, such a texture is sampled by skipping most of its pixels, so it sparkles with every movement. Here the
// sizes are made on the device from what the game uploads: the storage is created with room for them, a background thread
// shrinks and compresses again (MipCodec.h), and the drawing thread adds a few finished ones at the end of a frame. Until
// then the texture looks as before. Nothing is stored and nothing of the game comes with this app.
// Textures shown pixel by pixel (the icons) stay as they are. A texture put together on the graphics chip (PageFx.h) is
// read back once, and only gets as many sizes as the margins around its parts allow.
// Only while the effects are enabled: switched off, the game's own filtering is back and nothing is made. Textures that
// were loaded meanwhile get their sizes when the effects are switched on, one each frame; with little memory no room is
// kept for that, there it is for what is loaded from then on. texture_auto_mips=0 in config.txt: never.
#include "Common.h"
#include "MipCodec.h"

#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>

#include <condition_variable>
#include <deque>
#include <sys/resource.h>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fx {
namespace {

struct Chain {
    int w = 0, h = 0, levels = 1, least = 1 << 20;  // least: the smallest part that was copied in
    GLenum internal = 0;
    bool plain = false;                    // not compressed: the driver makes the sizes
    bool ready = false, dirty = false, mustRead = false, stale = false, drawnInto = false;
    unsigned version = 0, changed = 0, made = 0;
    GLint filter = GL_LINEAR;              // what the game had set
    GLfloat aniso = 0;                     // 0: this device has no such setting
    bool alpha() const { return internal == GL_COMPRESSED_RGBA8_ETC2_EAC || internal == GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC; }
    bool srgb() const { return internal == GL_COMPRESSED_SRGB8_ETC2 || internal == GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC; }
    int last() const {                     // the smallest size to use
        int fits = 0;
        while (least >> (fits + 1)) fits++;
        return std::min(levels - 1, fits);
    }
};
struct Job {
    GLuint texture;
    unsigned version;
    int w, h, count;
    bool alpha, srgb, pixels;              // pixels: RGBA instead of compressed blocks
    std::vector<uint8_t> data;
    std::vector<std::vector<uint8_t>> made;
};
struct Reading { GLuint texture; unsigned version; GLuint buffer; GLsync done; int w, h; };

std::mutex gLock;
std::condition_variable gWork;
// Made on first use: hooks are set up from a library constructor, before this file's globals.
std::unordered_map<GLuint, Chain> &chains() { static auto *m = new std::unordered_map<GLuint, Chain>(); return *m; }
std::deque<Job> &waiting() { static auto *q = new std::deque<Job>(); return *q; }
std::deque<Job> &finished() { static auto *q = new std::deque<Job>(); return *q; }
std::unordered_set<GLuint> &pending() { static auto *s = new std::unordered_set<GLuint>(); return *s; }  // something to do at the end of a frame
std::vector<Reading> &readings() { static auto *v = new std::vector<Reading>(); return *v; }
size_t gWaitingBytes = 0;
bool gOn = false, gRunning = false, gShown = false;
std::atomic<bool> gBusy{false};            // pending, finished or readings have something
unsigned gFrame = 1;
thread_local bool tOwn = false;

void (*orig_CompressedSub)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const void *) = nullptr;
void (*orig_Sub)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *) = nullptr;
void (*orig_Delete)(GLsizei, const GLuint *) = nullptr;
using CopyImage = void (*)(GLuint, GLenum, GLint, GLint, GLint, GLint, GLuint, GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei);
CopyImage orig_Copy[3] = {};

bool wanted() { return config().enabled && config().textureAutoMips; }
GLuint bound() {
    GLint t = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &t);
    return (GLuint) t;
}
bool compressed(GLenum f) {
    return f == GL_COMPRESSED_RGB8_ETC2 || f == GL_COMPRESSED_SRGB8_ETC2 || f == GL_COMPRESSED_RGBA8_ETC2_EAC ||
           f == GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC || f == GL_ETC1_RGB8_OES;
}
bool ignored() { return !gOn || tOwn || renderHooksBusy() || !isUnityThread(); }

void worker() {
    setpriority(PRIO_PROCESS, 0, 10);
    std::unique_lock<std::mutex> lock(gLock);
    for (;;) {
        gWork.wait(lock, [] { return !waiting().empty(); });
        Job job = std::move(waiting().front());
        waiting().pop_front();
        gWaitingBytes -= job.data.size();
        auto it = chains().find(job.texture);
        if (it == chains().end() || it->second.version != job.version) continue;
        lock.unlock();
        mip::Image full = job.pixels ? mip::Image{job.w, job.h, std::move(job.data)} : mip::decode(job.data.data(), job.w, job.h, job.alpha);
        job.data = {};
        job.made = mip::chain(std::move(full), job.count, job.alpha, job.srgb);
        lock.lock();
        finished().push_back(std::move(job));
        gBusy = true;
    }
}
size_t mostWaiting() { return lowMemoryDevice() ? 24u << 20 : 96u << 20; }
void queue(Job &&job) {  // gLock held
    gWaitingBytes += job.data.size();
    waiting().push_back(std::move(job));
    if (!gRunning) {
        gRunning = true;
        std::thread(worker).detach();
    }
    gWork.notify_one();
}
// The full size is another one now: the smaller ones don't belong to it any more. gLock held.
void changed(GLuint texture, Chain &c) {
    c.version++;
    c.changed = gFrame;
    if (c.ready) c.stale = true;
    c.ready = c.mustRead = c.dirty = false;
}
void later(GLuint texture) { pending().insert(texture); gBusy = true; }  // gLock held

// Past our own hook, which would ask here whether to keep the sizes.
void limit(int last) {
    tOwn = true;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, last);
    tOwn = false;
}

bool copied(GLuint to, GLenum target, GLint level, GLsizei w, GLsizei h) {
    if (ignored() || target != GL_TEXTURE_2D || level != 0) return false;
    std::lock_guard<std::mutex> g(gLock);
    auto it = chains().find(to);
    if (it == chains().end()) return false;
    Chain &c = it->second;
    changed(to, c);
    if (w < c.w || h < c.h) c.least = std::min(c.least, (int) std::min(w, h));
    (c.plain ? c.dirty : c.mustRead) = true;
    later(to);
    return true;
}
template<int N> void my_Copy(GLuint from, GLenum fromTarget, GLint fromLevel, GLint fx, GLint fy, GLint fz, GLuint to, GLenum toTarget,
                             GLint toLevel, GLint tx, GLint ty, GLint tz, GLsizei w, GLsizei h, GLsizei d) {
    orig_Copy[N](from, fromTarget, fromLevel, fx, fy, fz, to, toTarget, toLevel, tx, ty, tz, w, h, d);
    copied(to, toTarget, toLevel, w, h);
}
void my_CompressedSub(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLsizei size, const void *data) {
    orig_CompressedSub(target, level, x, y, w, h, format, size, data);
    mipsUploaded(target, level, x, y, w, h, size, data);
}
void my_Sub(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, const void *data) {
    orig_Sub(target, level, x, y, w, h, format, type, data);
    mipsUploaded(target, level, x, y, w, h, 0, nullptr);
}
void my_Delete(GLsizei n, const GLuint *textures) {
    mipsDeleted(n, textures);
    orig_Delete(n, textures);
}

// The texture is bound. Pixel by pixel: the game doesn't want it smooth.
bool hasAniso() {                          // asked by trying it: emulators leave it out of their list
    static int has = -1;
    if (has < 0) {
        GLfloat v = 0;
        while (glGetError() != GL_NO_ERROR) {}
        glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, &v);
        has = glGetError() == GL_NO_ERROR;
    }
    return has == 1;
}
bool wantsSmooth(Chain &c) {
    if (c.made) return true;               // the filter is ours by now
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &c.filter);
    if (hasAniso()) glGetTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, &c.aniso);
    return c.filter != GL_NEAREST;
}
void use(const Chain &c, bool on) {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, on ? c.last() : 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, on ? GL_LINEAR_MIPMAP_LINEAR : c.filter);
    if (!on && c.aniso >= 1) glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, c.aniso);
}
}  // namespace

// From the glTexStorage2D hook, with the texture bound: how many sizes to make room for.
int mipsStorage(unsigned target, int levels, unsigned internal, int w, int h, bool screenSized) {
    if (target != GL_TEXTURE_2D || ignored()) return levels;
    const GLuint texture = bound();
    const bool blocks = compressed(internal);
    const bool plain = !textureReplaceActive() && !screenSized && w <= 2048 && h <= 2048 &&  // else TextureReplace.cpp does it
                       (internal == GL_RGBA8 || internal == GL_SRGB8_ALPHA8 || internal == GL_RGB8);
    const bool room = (lowMemoryDevice() ? wanted() : config().textureAutoMips.load()) && levels == 1 && (blocks || plain) && std::max(w, h) >= 32 && std::min(w, h) >= 4;
    std::lock_guard<std::mutex> g(gLock);
    chains().erase(texture);
    if (!room || !texture) return levels;
    Chain c;
    c.w = w;
    c.h = h;
    c.internal = internal;
    c.plain = !blocks;
    while (std::max(w, h) >> c.levels) c.levels++;
    static unsigned versions = 0;
    c.version = versions += 1u << 12;      // never one a texture of the same number had
    chains()[texture] = c;
    limit(0);
    return c.levels;
}

// After an upload into the bound texture. data: the blocks of a compressed one.
void mipsUploaded(unsigned target, int level, int x, int y, int w, int h, int size, const void *data) {
    if (target != GL_TEXTURE_2D || level != 0 || ignored()) return;
    const GLuint texture = bound();
    std::lock_guard<std::mutex> g(gLock);
    auto it = chains().find(texture);
    if (it == chains().end()) return;
    Chain &c = it->second;
    changed(texture, c);
    if (c.stale) { c.stale = false; limit(0); }
    if (c.plain) {
        c.dirty = true;
        return later(texture);
    }
    const bool whole = x == 0 && y == 0 && w == c.w && h == c.h && size == (int) mip::etcSize(w, h, c.alpha());
    if (whole) c.least = 1 << 20;
    static const size_t most = mostWaiting();
    if (wanted() && whole && data && unpackBufferBinding() == 0 && gWaitingBytes < most) {
        const auto *from = static_cast<const uint8_t *>(data);
        queue({texture, c.version, w, h, c.levels - 1, c.alpha(), c.srgb(), false, std::vector<uint8_t>(from, from + size), {}});
        return;
    }
    c.mustRead = true;                     // in parts, not in memory we can see, or for later
    later(texture);
}
void mipsDeleted(int n, const unsigned *textures) {
    if (!gOn || !textures || n <= 0) return;
    std::lock_guard<std::mutex> g(gLock);
    for (int i = 0; i < n; i++) { chains().erase(textures[i]); pending().erase(textures[i]); }
}
void mipsCopied(unsigned to, unsigned target, int level, int w, int h) { copied(to, target, level, w, h); }
void mipsAttached(unsigned texture) {      // the game draws into it: its content changes unseen
    if (ignored()) return;
    std::lock_guard<std::mutex> g(gLock);
    auto it = chains().find(texture);
    if (it == chains().end() || it->second.drawnInto) return;
    changed(texture, it->second);
    it->second.drawnInto = true;
    if (it->second.stale) later(texture);
}
bool mipsKeep(unsigned texture) {
    if (!gOn || tOwn || !texture) return false;
    std::lock_guard<std::mutex> g(gLock);
    auto it = chains().find(texture);
    return gShown && it != chains().end() && it->second.ready;
}

// Drawing thread, end of a frame.
void mipsFlush() {
    if (!gOn) return;
    gFrame++;
    const bool show = wanted();
    if (!gBusy && show == gShown) return;
    GLint active = 0, before = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &before);
    const int unpack = unpackBufferBinding();
    if (unpack) glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    tOwn = true;
    std::unique_lock<std::mutex> lock(gLock);
    if (show != gShown) {
        gShown = show;
        for (auto &kv : chains()) if (kv.second.ready || kv.second.stale) {
            glBindTexture(GL_TEXTURE_2D, kv.first);
            use(kv.second, show && kv.second.ready);
            kv.second.stale = false;
        }
    }
    const double start = nowSec();
    while (!finished().empty() && nowSec() - start < 0.002) {
        Job job = std::move(finished().front());
        finished().pop_front();
        auto it = chains().find(job.texture);
        if (it == chains().end() || it->second.version != job.version) continue;
        Chain &c = it->second;
        glBindTexture(GL_TEXTURE_2D, job.texture);
        if (!wantsSmooth(c)) continue;
        for (int i = 0; i < (int) job.made.size(); i++)
            glCompressedTexSubImage2D(GL_TEXTURE_2D, i + 1, 0, 0, std::max(1, c.w >> (i + 1)), std::max(1, c.h >> (i + 1)), c.internal,
                                      (GLsizei) job.made[i].size(), job.made[i].data());
        use(c, show);
        c.ready = true;
        c.made++;
    }
    for (auto r = readings().begin(); r != readings().end();) {
        const GLenum state = glClientWaitSync(r->done, 0, 0);
        if (state == GL_TIMEOUT_EXPIRED || gWaitingBytes > mostWaiting()) { ++r; continue; }
        auto it = chains().find(r->texture);
        if (state != GL_WAIT_FAILED && it != chains().end() && it->second.version == r->version) {
            GLint pack = 0;
            glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack);
            glBindBuffer(GL_PIXEL_PACK_BUFFER, r->buffer);
            const size_t size = (size_t) r->w * r->h * 4;
            if (const auto *px = (const uint8_t *) glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr) size, GL_MAP_READ_BIT)) {
                const Chain &c = it->second;
                queue({r->texture, r->version, r->w, r->h, c.last(), c.alpha(), c.srgb(), true, std::vector<uint8_t>(px, px + size), {}});
                glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
            }
            glBindBuffer(GL_PIXEL_PACK_BUFFER, pack);
        }
        glDeleteSync(r->done);
        glDeleteBuffers(1, &r->buffer);
        r = readings().erase(r);
    }
    bool read = false;
    for (auto p = pending().begin(); show && p != pending().end();) {
        const GLuint texture = *p;
        auto it = chains().find(texture);
        if (it == chains().end()) { p = pending().erase(p); continue; }
        Chain &c = it->second;
        if (c.stale) {
            c.stale = false;
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        }
        if (c.drawnInto) c.dirty = c.mustRead = false;
        if (!c.dirty && !c.mustRead) { p = pending().erase(p); continue; }
        // One that keeps changing gets its sizes when it has come to rest.
        if (gFrame - c.changed < std::min(60u, 1 + c.made * 4)) { ++p; continue; }
        if (c.dirty) {
            c.dirty = false;
            glBindTexture(GL_TEXTURE_2D, texture);
            if (wantsSmooth(c)) {
                use(c, true);
                glGenerateMipmap(GL_TEXTURE_2D);
                c.ready = true;
                c.made++;
            }
            p = pending().erase(p);
            continue;
        }
        if (read || readings().size() > (lowMemoryDevice() ? 0u : 2u) || c.last() < 1) { if (c.last() < 1) p = pending().erase(p); else ++p; continue; }
        read = true;                       // one for each frame
        c.mustRead = false;
        Reading r = {texture, c.version, 0, nullptr, c.w, c.h};
        glBindTexture(GL_TEXTURE_2D, before);
        glActiveTexture(active);
        if (readTexture(texture, c.w, c.h, c.srgb(), r.buffer)) {
            r.done = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            readings().push_back(r);
        }
        glActiveTexture(GL_TEXTURE0);
        p = pending().erase(p);
    }
    gBusy = (show && !pending().empty()) || !finished().empty() || !readings().empty();
    lock.unlock();
    tOwn = false;
    if (unpack) glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpack);
    glBindTexture(GL_TEXTURE_2D, before);
    glActiveTexture(active);
}

// After TextureReplace.cpp and TextureDiet.cpp, which may hold some of these calls and then pass them on.
void installMips(bool storageSeen) {
    if (!config().textureAutoMips || !storageSeen) return;
    auto hook = [](const char *name, void *mine, void **orig) {
        static void *spare[16];
        static int used = 0;
        void *addresses[] = {findSymbol("libGLESv3.so", name), findSymbol("libGLESv2.so", name)};
        if (addresses[1] == addresses[0]) addresses[1] = nullptr;
        int found = 0, hooked = 0;
        for (void *address : addresses) {
            if (!address) continue;
            found++;
            if (hookFunction(address, mine, *orig ? &spare[used++ % 16] : orig, name)) hooked++;
        }
        return found == hooked;            // a call this device doesn't have can't be missed
    };
    const bool pack = textureReplaceActive();
    bool ok = pack || dietSeesUploads() || (hook("glCompressedTexSubImage2D", (void *) my_CompressedSub, (void **) &orig_CompressedSub) &&
                                            hook("glDeleteTextures", (void *) my_Delete, (void **) &orig_Delete));
    ok = ok && (pack || hook("glTexSubImage2D", (void *) my_Sub, (void **) &orig_Sub));
    // Missing a copy would leave the old small sizes on a page of armour.
    ok = ok && (dietSeesCopies() || hook("glCopyImageSubData", (void *) my_Copy<0>, (void **) &orig_Copy[0]));
    ok = ok && hook("glCopyImageSubDataEXT", (void *) my_Copy<1>, (void **) &orig_Copy[1]) &&
         hook("glCopyImageSubDataOES", (void *) my_Copy<2>, (void **) &orig_Copy[2]);
    gOn = ok;
}

}  // namespace fx
