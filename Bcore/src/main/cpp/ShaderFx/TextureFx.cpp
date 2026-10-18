// Item 2: anisotropic + trilinear filtering for the game's mipmapped textures.
//
// Whenever the game sets a mipmapped minification filter on a texture or sampler object,
// we also raise GL_TEXTURE_MAX_ANISOTROPY_EXT (and optionally upgrade to trilinear).
// Textures without mipmaps (UI, render targets, shadow maps) are left untouched.
#include "Common.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include <algorithm>
#include <cstring>

namespace fx {
namespace {

void (*orig_glTexParameteri)(GLenum, GLenum, GLint) = nullptr;
void (*orig_glTexParameterf)(GLenum, GLenum, GLfloat) = nullptr;
void (*orig_glSamplerParameteri)(GLuint, GLenum, GLint) = nullptr;
void (*orig_glSamplerParameterf)(GLuint, GLenum, GLfloat) = nullptr;
// Extra slots for additional copies of the same entry point (libGLESv2 vs libGLESv3).
void *gSpare[16];

thread_local float tMaxAniso = -1.0f;

float maxAniso() {
    if (tMaxAniso < 0) {
        const char *ext = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
        if (ext && strstr(ext, "GL_EXT_texture_filter_anisotropic")) {
            GLfloat v = 1.0f;
            glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &v);
            tMaxAniso = v;
        } else {
            tMaxAniso = 1.0f;
        }
    }
    return tMaxAniso;
}

std::atomic<int> gAnisoApplied{0};

float wantedAniso() {
    int a = config().anisotropy.load();
    if (a <= 1) return 0;
    float v = std::min((float) a, maxAniso());
    int n = ++gAnisoApplied;
    if (n == 1 || n == 100 || n == 1000) LOGI("anisotropic x%.0f applied to %d mipmapped textures so far", v, n);
    return v;
}

// Only smoothly filtered (bilinear/trilinear) mipmapped textures are upgraded. Point-filtered
// (NEAREST) textures are left exactly as the game set them: that look is intentional, and
// pixel-exact checks such as ACTk's WallHack detector rely on it.
bool isMipmapFilter(GLint f) {
    return f == GL_LINEAR_MIPMAP_NEAREST || f == GL_LINEAR_MIPMAP_LINEAR;
}

void my_glTexParameteri(GLenum target, GLenum pname, GLint param) {
    if (pname == GL_TEXTURE_MIN_FILTER && isMipmapFilter(param)) {
        if (config().trilinear) param = GL_LINEAR_MIPMAP_LINEAR;
        orig_glTexParameteri(target, pname, param);
        float a = wantedAniso();
        if (a > 1 && orig_glTexParameterf) orig_glTexParameterf(target, GL_TEXTURE_MAX_ANISOTROPY_EXT, a);
        return;
    }
    if (pname == GL_TEXTURE_MAX_ANISOTROPY_EXT) {
        param = std::max(param, (GLint) wantedAniso());
    }
    orig_glTexParameteri(target, pname, param);
}

void my_glTexParameterf(GLenum target, GLenum pname, GLfloat param) {
    if (pname == GL_TEXTURE_MAX_ANISOTROPY_EXT) {
        param = std::max(param, wantedAniso());
    } else if (pname == GL_TEXTURE_MIN_FILTER && isMipmapFilter((GLint) param)) {
        if (orig_glTexParameteri) {
            my_glTexParameteri(target, pname, (GLint) param);
            return;
        }
    }
    orig_glTexParameterf(target, pname, param);
}

void my_glSamplerParameteri(GLuint sampler, GLenum pname, GLint param) {
    if (pname == GL_TEXTURE_MIN_FILTER && isMipmapFilter(param)) {
        if (config().trilinear) param = GL_LINEAR_MIPMAP_LINEAR;
        orig_glSamplerParameteri(sampler, pname, param);
        float a = wantedAniso();
        if (a > 1 && orig_glSamplerParameterf) orig_glSamplerParameterf(sampler, GL_TEXTURE_MAX_ANISOTROPY_EXT, a);
        return;
    }
    if (pname == GL_TEXTURE_MAX_ANISOTROPY_EXT) {
        param = std::max(param, (GLint) wantedAniso());
    }
    orig_glSamplerParameteri(sampler, pname, param);
}

void my_glSamplerParameterf(GLuint sampler, GLenum pname, GLfloat param) {
    if (pname == GL_TEXTURE_MAX_ANISOTROPY_EXT) {
        param = std::max(param, wantedAniso());
    } else if (pname == GL_TEXTURE_MIN_FILTER && isMipmapFilter((GLint) param)) {
        if (orig_glSamplerParameteri) {
            my_glSamplerParameteri(sampler, pname, (GLint) param);
            return;
        }
    }
    orig_glSamplerParameterf(sampler, pname, param);
}

// Hooks every distinct copy of `name` (libGLESv3 / libGLESv2 exports). The first original
// becomes the one we call; others go to spare slots (they dispatch to the same driver).
void hookAll(const char *name, void *replacement, void **orig, int &spare) {
    void *addresses[] = {findSymbol("libGLESv3.so", name), findSymbol("libGLESv2.so", name)};
    for (void *address : addresses) {
        if (!address) continue;
        void **slot = *orig == nullptr ? orig : &gSpare[spare++ % 16];
        hookFunction(address, replacement, slot, name);
    }
}

}  // namespace

void installTextureHooks() {
    if (config().anisotropy <= 1 && !config().trilinear) {
        LOGI("texture filtering upgrade disabled in config");
        return;
    }
    int spare = 0;
    hookAll("glTexParameteri", (void *) my_glTexParameteri, (void **) &orig_glTexParameteri, spare);
    hookAll("glTexParameterf", (void *) my_glTexParameterf, (void **) &orig_glTexParameterf, spare);
    hookAll("glSamplerParameteri", (void *) my_glSamplerParameteri, (void **) &orig_glSamplerParameteri, spare);
    hookAll("glSamplerParameterf", (void *) my_glSamplerParameterf, (void **) &orig_glSamplerParameterf, spare);
}

}  // namespace fx
