// Devices with little memory (under 4 GB): the game's large textures without their largest size.
//
// Celtic Heroes 6.17 fills about 500 MB of graphics memory while its title screen is still showing; on a 2 GB
// Galaxy Tab A Android then closes the game. The textures come with their smaller sizes (mipmaps) included, so a
// large one is created at half the width and height and its first size is not uploaded: size 1 becomes size 0 and so
// on. That takes a quarter of the memory. With about 2 GB, 2048 textures (140 of them in the world) lose two sizes. Only compressed textures with mipmaps: those are never drawn into.
#include "Common.h"

#include <GLES3/gl31.h>
#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace fx {

bool lowMemoryDevice() {
    static const bool low = (int64_t) sysconf(_SC_PHYS_PAGES) * sysconf(_SC_PAGESIZE) < 3600LL * 1024 * 1024;
    return low;
}

namespace {

struct Slim { int skipped; };
std::mutex gLock;
std::unordered_map<GLuint, Slim> gSlim;
std::atomic<bool> gOn{false};

void (*orig_CompressedSub)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const void *) = nullptr;
void (*orig_Delete)(GLsizei, const GLuint *) = nullptr;
void (*orig_CopyImage)(GLuint, GLenum, GLint, GLint, GLint, GLint, GLuint, GLenum, GLint, GLint, GLint, GLint,
                       GLsizei, GLsizei, GLsizei) = nullptr;

bool blockFormat(GLenum f, int &bw, int &bh, int &bytes) {
    static const uint8_t kAstc[14][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {6, 6}, {8, 5}, {8, 6},
                                         {8, 8}, {10, 5}, {10, 6}, {10, 8}, {10, 10}, {12, 10}, {12, 12}};
    const int astc = f >= 0x93B0 && f <= 0x93BD ? (int) (f - 0x93B0) : f >= 0x93D0 && f <= 0x93DD ? (int) (f - 0x93D0) : -1;
    if (astc >= 0) {
        bw = kAstc[astc][0], bh = kAstc[astc][1], bytes = 16;
        return true;
    }
    if (f >= 0x9270 && f <= 0x9279) {  // EAC / ETC2
        bw = bh = 4;
        bytes = f == 0x9272 || f == 0x9273 || f >= 0x9278 ? 16 : 8;
        return true;
    }
    return false;
}

GLuint boundTexture() {
    GLint t = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &t);
    return (GLuint) t;
}

int skippedFor(GLuint texture) {
    std::lock_guard<std::mutex> g(gLock);
    auto it = gSlim.find(texture);
    return it == gSlim.end() ? 0 : it->second.skipped;
}

void my_CompressedSub(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLsizei size,
                      const void *data) {
    const int skipped = target == GL_TEXTURE_2D ? skippedFor(boundTexture()) : 0;
    if (level < skipped) return;
    orig_CompressedSub(target, level - skipped, x, y, w, h, format, size, data);
    if (!skipped) mipsUploaded(target, level, x, y, w, h, size, data);
}

void my_Delete(GLsizei n, const GLuint *textures) {
    if (textures && n > 0) {
        std::lock_guard<std::mutex> g(gLock);
        for (GLsizei i = 0; i < n; i++) gSlim.erase(textures[i]);
    }
    mipsDeleted(n, textures);
    orig_Delete(n, textures);
}

void my_CopyImage(GLuint from, GLenum fromTarget, GLint fromLevel, GLint fx, GLint fy, GLint fz, GLuint to, GLenum toTarget,
                  GLint toLevel, GLint tx, GLint ty, GLint tz, GLsizei w, GLsizei h, GLsizei d) {
    const int a = skippedFor(from), b = skippedFor(to);
    if (fromLevel < a || toLevel < b) return;
    orig_CopyImage(from, fromTarget, fromLevel - a, fx, fy, fz, to, toTarget, toLevel - b, tx, ty, tz, w, h, d);
    if (!b) mipsCopied(to, toTarget, toLevel, w, h);
}

void (*orig_BufferData)(GLenum, GLsizeiptr, const void *, GLenum) = nullptr;

void my_BufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage) {
    noteBufferWritten(target);
    orig_BufferData(target, size, data, usage);
}
void (*orig_DeleteBuffers)(GLsizei, const GLuint *) = nullptr;
void my_DeleteBuffers(GLsizei n, const GLuint *buffers) {
    noteBuffersDeleted(n, buffers);
    orig_DeleteBuffers(n, buffers);
}

}  // namespace

// From the glTexStorage2D hook: may lower the size and number of levels.
void dietStorage(unsigned target, int &levels, unsigned format, int &w, int &h) {
    if (!gOn) return;
    int skip = 0, bw, bh, bytes;
    if (target == GL_TEXTURE_2D && levels > 4 && std::max(w, h) >= 512 && blockFormat(format, bw, bh, bytes)) {
        static const bool veryLow = (int64_t) sysconf(_SC_PHYS_PAGES) * sysconf(_SC_PAGESIZE) < 2600LL * 1024 * 1024;
        skip = veryLow && std::max(w, h) >= 2048 ? 2 : 1;
    }
    if (skip) {
        w = std::max(w >> skip, 1);
        h = std::max(h >> skip, 1);
        levels -= skip;
    }
    std::lock_guard<std::mutex> g(gLock);
    if (target == GL_TEXTURE_2D) {
        const GLuint texture = boundTexture();
        if (skip) gSlim[texture] = {skip};
        else gSlim.erase(texture);
    }
}

static bool gSeesBuffers = false, gSeesCopies = false;
bool dietSeesUploads() { return gOn; }
bool dietSeesCopies() { return gSeesCopies; }
bool dietSeesBuffers() { return gSeesBuffers; }  // new contents and deletions are passed on from here

void installTextureDiet() {
    if (!lowMemoryDevice()) return;
    // Both libraries have their own entry for each call and the game may use either: all of them, or it doesn't count.
    auto hook = [](const char *name, void *mine, void **orig) {
        static void *spare[16];
        static int used = 0;
        void *addresses[] = {findSymbol("libGLESv3.so", name), findSymbol("libGLESv2.so", name)};
        if (addresses[1] == addresses[0]) addresses[1] = nullptr;
        int found = 0, hooked = 0;
        for (void *address : addresses) {
            if (!address) continue;
            found++;
            void **slot = *orig ? &spare[used++ % 16] : orig;
            if (hookFunction(address, mine, slot, name)) hooked++;
        }
        return found > 0 && hooked == found;
    };
    // Needed for a correct picture; if texture replacement already has the upload call, stay off.
    const bool ok = hook("glCompressedTexSubImage2D", (void *) my_CompressedSub, (void **) &orig_CompressedSub) &&
                    hook("glDeleteTextures", (void *) my_Delete, (void **) &orig_Delete);
    gSeesCopies = hook("glCopyImageSubData", (void *) my_CopyImage, (void **) &orig_CopyImage);
    if (hook("glDeleteBuffers", (void *) my_DeleteBuffers, (void **) &orig_DeleteBuffers)) {
        gSeesBuffers = hook("glBufferData", (void *) my_BufferData, (void **) &orig_BufferData);
    }
    gOn = ok;
}

}  // namespace fx
