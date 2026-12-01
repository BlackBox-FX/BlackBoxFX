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
void *gSpare[16];

thread_local float tMaxAniso = -1.0f;
thread_local int tAnisoProbes = 0;

// The limit is only cached once it has really been read. Before, the first call could happen
// with no GL context current (or with an extension string an emulator leaves incomplete) and
// then stuck at 1x for the rest of the session. The query is tried even when the extension
// isn't listed, since the GL error tells us whether it's supported.
float maxAniso() {
    if (tMaxAniso > 0) return tMaxAniso;
    if (eglGetCurrentContext() == EGL_NO_CONTEXT) return 1.0f;
    if (tAnisoProbes++ > 8) {
        tMaxAniso = 1.0f;
        return tMaxAniso;
    }
    while (glGetError() != GL_NO_ERROR) {}
    GLfloat v = 0.0f;
    glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &v);
    if (glGetError() == GL_NO_ERROR && v >= 1.0f) {
        tMaxAniso = v;
        const char *ext = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
        LOGI("anisotropic filtering: max x%.0f (extension %s)", v,
             ext && strstr(ext, "GL_EXT_texture_filter_anisotropic") ? "listed" : "not listed");
    }
    return tMaxAniso > 0 ? tMaxAniso : 1.0f;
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

bool isMipmapFilter(GLint f) {
    return f == GL_LINEAR_MIPMAP_NEAREST || f == GL_LINEAR_MIPMAP_LINEAR;
}

// Replaced (HD) textures always have a full mip chain; don't let the game switch it off.
bool keepMipsOnBound(GLenum target, GLenum pname) {
    if (target != GL_TEXTURE_2D || !textureReplaceActive()) return false;
    if (pname != GL_TEXTURE_MIN_FILTER && pname != GL_TEXTURE_MAX_LEVEL) return false;
    GLint t = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &t);
    return texReplaceIsReplaced((unsigned int) t);
}

void my_glTexParameteri(GLenum target, GLenum pname, GLint param) {
    if (!isUnityThread()) { orig_glTexParameteri(target, pname, param); return; }
    if (keepMipsOnBound(target, pname)) {
        if (pname == GL_TEXTURE_MAX_LEVEL) return;  // keep our full chain
        if (!isMipmapFilter(param)) param = GL_LINEAR_MIPMAP_LINEAR;
    }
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
    if (!isUnityThread()) { orig_glTexParameterf(target, pname, param); return; }
    if ((pname == GL_TEXTURE_MIN_FILTER || pname == GL_TEXTURE_MAX_LEVEL) && orig_glTexParameteri &&
        keepMipsOnBound(target, pname)) {
        my_glTexParameteri(target, pname, (GLint) param);
        return;
    }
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
    if (!isUnityThread()) { orig_glSamplerParameteri(sampler, pname, param); return; }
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
    if (!isUnityThread()) { orig_glSamplerParameterf(sampler, pname, param); return; }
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

void hookAll(const char *name, void *replacement, void **orig, int &spare) {
    void *addresses[] = {findSymbol("libGLESv3.so", name), findSymbol("libGLESv2.so", name)};
    for (void *address : addresses) {
        if (!address) continue;
        void **slot = *orig == nullptr ? orig : &gSpare[spare++ % 16];
        hookFunction(address, replacement, slot, name);
    }
}

}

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

}
