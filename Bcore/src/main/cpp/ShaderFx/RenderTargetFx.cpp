#include "Common.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <set>

namespace fx {
namespace {

void (*orig_glTexStorage2D)(GLenum, GLsizei, GLenum, GLsizei, GLsizei) = nullptr;
void (*orig_glTexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *) = nullptr;
void (*orig_glRenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei) = nullptr;
void (*orig_glFramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint) = nullptr;
void (*orig_glFramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint) = nullptr;
void *gSpare[16];

PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC pFramebufferTexture2DMultisample = nullptr;
PFNGLRENDERBUFFERSTORAGEMULTISAMPLEEXTPROC pRenderbufferStorageMultisample = nullptr;

std::mutex gLock;
std::set<GLuint> gScreenColorTextures;
std::set<GLuint> gMsaaFbos;
bool gMsaaUnsupported = false;
bool gRtEnabled = false;  // 32-bit / MSAA render-target upgrades (hook_render_targets)
int gLogs = 0;

bool screenSized(GLsizei w, GLsizei h) {
    EGLint winW = 0, winH = 0;
    EGLDisplay d = eglGetCurrentDisplay();
    EGLSurface s = eglGetCurrentSurface(EGL_DRAW);
    if (s == EGL_NO_SURFACE) return false;
    eglQuerySurface(d, s, EGL_WIDTH, &winW);
    eglQuerySurface(d, s, EGL_HEIGHT, &winH);
    if (winW <= 0 || winH <= 0) return false;
    float ratio = (float) w * h / ((float) winW * winH);
    return ratio >= 0.4f && ratio <= 2.5f;
}

bool active() {
    return gRtEnabled && !renderHooksBusy() && isUnityThread();
}

bool want32Bit() { return config().colorDepth >= 24; }

int wantedSamples() {
    int s = config().msaa;
    if (s <= 1 || gMsaaUnsupported) return 0;
    if (!pFramebufferTexture2DMultisample || !pRenderbufferStorageMultisample) {
        const char *ext = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
        if (!ext || !strstr(ext, "GL_EXT_multisampled_render_to_texture")) {
            LOGW("EXT_multisampled_render_to_texture unavailable, no MSAA on the scene");
            gMsaaUnsupported = true;
            return 0;
        }
        pFramebufferTexture2DMultisample = (PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC)
                eglGetProcAddress("glFramebufferTexture2DMultisampleEXT");
        pRenderbufferStorageMultisample = (PFNGLRENDERBUFFERSTORAGEMULTISAMPLEEXTPROC)
                eglGetProcAddress("glRenderbufferStorageMultisampleEXT");
        if (!pFramebufferTexture2DMultisample || !pRenderbufferStorageMultisample) {
            gMsaaUnsupported = true;
            return 0;
        }
        GLint maxSamples = 0;
        glGetIntegerv(GL_MAX_SAMPLES_EXT, &maxSamples);
        LOGI("scene MSAA available, max %d samples", maxSamples);
    }
    GLint maxSamples = 4;
    glGetIntegerv(GL_MAX_SAMPLES_EXT, &maxSamples);
    return std::min(s, (int) maxSamples);
}

GLuint boundTexture2D() {
    GLint t = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &t);
    return (GLuint) t;
}


std::atomic<unsigned> gStorageGeneration{1};

void my_glTexStorage2D(GLenum target, GLsizei levels, GLenum internal, GLsizei w, GLsizei h) {
    gStorageGeneration++;
    freezeNewTexture();
    if (target == GL_TEXTURE_2D && active() && screenSized(w, h)) {
        if (internal == GL_RGB565 && want32Bit()) {
            internal = GL_RGB8;
            if (gLogs++ < 8) LOGI("scene target %dx%d: RGB565 -> RGB8 (TexStorage)", w, h);
        }
        if (internal == GL_RGB8 || internal == GL_RGBA8 || internal == GL_RGB565 ||
            internal == GL_RGB10_A2 || internal == GL_R11F_G11F_B10F || internal == GL_RGBA16F) {
            std::lock_guard<std::mutex> g(gLock);
            gScreenColorTextures.insert(boundTexture2D());
        }
    }
    if (textureReplaceActive() && !screenSized(w, h) &&
        texReplaceTexStorage2D(target, levels, internal, w, h, nullptr)) {
        return;  // storage deferred until the texture's data arrives (TextureReplace.cpp)
    }
    orig_glTexStorage2D(target, levels, internal, w, h);
}

void my_glTexImage2D(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border,
                     GLenum format, GLenum type, const void *data) {
    gStorageGeneration++;
    if (level == 0) freezeNewTexture();
    if (target == GL_TEXTURE_2D && level == 0 && data == nullptr && active() && screenSized(w, h)) {
        bool is565 = internal == GL_RGB565 || (format == GL_RGB && type == GL_UNSIGNED_SHORT_5_6_5);
        if (is565 && want32Bit()) {
            internal = GL_RGB8;
            format = GL_RGB;
            type = GL_UNSIGNED_BYTE;
            if (gLogs++ < 8) LOGI("scene target %dx%d: RGB565 -> RGB8 (TexImage)", w, h);
        }
        if (format == GL_RGB || format == GL_RGBA) {
            std::lock_guard<std::mutex> g(gLock);
            gScreenColorTextures.insert(boundTexture2D());
        }
    }
    if (data != nullptr && textureReplaceActive() &&
        texReplaceTexImage2D(target, level, internal, w, h, border, format, type, data, nullptr)) {
        return;
    }
    orig_glTexImage2D(target, level, internal, w, h, border, format, type, data);
    if (textureReplaceActive() && target == GL_TEXTURE_2D && level == 0) {
        texReplaceAfterTexImage2D(target, level, internal, w, h, data, data == nullptr && screenSized(w, h));
    }
}

std::atomic<unsigned> gTargetGeneration{1};
void (*orig_glDeleteFramebuffers)(GLsizei, const GLuint *) = nullptr;
void (*orig_glRenderbufferStorageMultisample)(GLenum, GLsizei, GLenum, GLsizei, GLsizei) = nullptr;

void my_glDeleteFramebuffers(GLsizei n, const GLuint *fbos) {
    gTargetGeneration++;
    orig_glDeleteFramebuffers(n, fbos);
}

void my_glRenderbufferStorageMultisample(GLenum target, GLsizei samples, GLenum internal, GLsizei w, GLsizei h) {
    gTargetGeneration++;
    orig_glRenderbufferStorageMultisample(target, samples, internal, w, h);
}

void my_glRenderbufferStorage(GLenum target, GLenum internal, GLsizei w, GLsizei h) {
    if (internal == GL_RGB565 && want32Bit() && active() && screenSized(w, h)) {
        internal = GL_RGB8;
        if (gLogs++ < 8) LOGI("scene renderbuffer %dx%d: RGB565 -> RGB8", w, h);
    }
    gTargetGeneration++;
    orig_glRenderbufferStorage(target, internal, w, h);
}


GLuint boundFbo(GLenum target) {
    GLint f = 0;
    glGetIntegerv(target == GL_READ_FRAMEBUFFER ? GL_READ_FRAMEBUFFER_BINDING : GL_DRAW_FRAMEBUFFER_BINDING, &f);
    return (GLuint) f;
}

bool multisampleDepth(GLenum target, int samples) {
    GLenum points[] = {GL_DEPTH_STENCIL_ATTACHMENT, GL_DEPTH_ATTACHMENT};
    for (GLenum point : points) {
        GLint type = GL_NONE, name = 0;
        glGetFramebufferAttachmentParameteriv(target, point, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type);
        if (type == GL_NONE) {
            while (glGetError() != GL_NO_ERROR) {}
            continue;
        }
        glGetFramebufferAttachmentParameteriv(target, point, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &name);
        if (type == GL_RENDERBUFFER) {
            GLint previous = 0, w = 0, h = 0, fmt = 0, current = 0;
            glGetIntegerv(GL_RENDERBUFFER_BINDING, &previous);
            glBindRenderbuffer(GL_RENDERBUFFER, name);
            glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &w);
            glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_HEIGHT, &h);
            glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_INTERNAL_FORMAT, &fmt);
            glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_SAMPLES, &current);
            if (current != samples) pRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, fmt, w, h);
            glBindRenderbuffer(GL_RENDERBUFFER, previous);
        } else if (type == GL_TEXTURE) {
            pFramebufferTexture2DMultisample(target, point, GL_TEXTURE_2D, name, 0, samples);
        }
        return true;
    }
    return true;
}

std::set<GLuint> gNoMsaaTextures;

bool isDepthOrStencil(GLenum attachment) {
    return attachment == GL_DEPTH_ATTACHMENT || attachment == GL_DEPTH_STENCIL_ATTACHMENT ||
           attachment == GL_STENCIL_ATTACHMENT;
}

bool statusOk(GLenum status) {
    return status == GL_FRAMEBUFFER_COMPLETE || status == GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT;
}

void revertFramebuffer(GLenum target, const char *why) {
    GLuint fbo = boundFbo(target);
    GLint colorType = GL_NONE, colorName = 0;
    glGetFramebufferAttachmentParameteriv(target, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &colorType);
    if (colorType == GL_TEXTURE) {
        glGetFramebufferAttachmentParameteriv(target, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &colorName);
        orig_glFramebufferTexture2D(target, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colorName, 0);
    }
    multisampleDepth(target, 0);
    while (glGetError() != GL_NO_ERROR) {}
    LOGW("scene MSAA on fbo %u reverted to single-sample (%s), status now 0x%x", fbo, why,
         glCheckFramebufferStatus(target));
    std::lock_guard<std::mutex> g(gLock);
    gMsaaFbos.erase(fbo);
    if (colorName) gNoMsaaTextures.insert((GLuint) colorName);
}

void verifyOrRevert(GLenum target, const char *step) {
    GLenum status = glCheckFramebufferStatus(target);
    if (!statusOk(status)) {
        char why[64];
        snprintf(why, sizeof(why), "incomplete 0x%x after %s", status, step);
        revertFramebuffer(target, why);
    }
}

void my_glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level) {
    gTargetGeneration++;
    if (textureReplaceActive() && textarget == GL_TEXTURE_2D) {
        if (attachment == GL_COLOR_ATTACHMENT0) texReplaceOnAttach(boundFbo(target), texture, 0, 0);
        else texReplaceMaterialize(texture);
    }
    if (!active() || config().msaa <= 1 || texture == 0 || textarget != GL_TEXTURE_2D || level != 0) {
        orig_glFramebufferTexture2D(target, attachment, textarget, texture, level);
        return;
    }
    GLuint fbo = boundFbo(target);
    bool colorCandidate = false, msaaFbo = false;
    {
        std::lock_guard<std::mutex> g(gLock);
        colorCandidate = attachment == GL_COLOR_ATTACHMENT0 && gScreenColorTextures.count(texture) > 0 &&
                         gNoMsaaTextures.count(texture) == 0;
        msaaFbo = gMsaaFbos.count(fbo) > 0;
    }
    int samples = (colorCandidate || msaaFbo) ? wantedSamples() : 0;

    if (colorCandidate && samples > 1) {
        while (glGetError() != GL_NO_ERROR) {}
        pFramebufferTexture2DMultisample(target, attachment, textarget, texture, level, samples);
        multisampleDepth(target, samples);
        {
            std::lock_guard<std::mutex> g(gLock);
            if (gMsaaFbos.insert(fbo).second) {
                LOGI("scene MSAA x%d enabled on fbo %u (texture %u)", samples, fbo, texture);
            }
        }
        verifyOrRevert(target, "colour attach");
        return;
    }
    if (msaaFbo && samples > 1 && isDepthOrStencil(attachment)) {
        pFramebufferTexture2DMultisample(target, attachment, textarget, texture, level, samples);
        LOGI("scene MSAA: depth texture %u attached multisampled on fbo %u", texture, fbo);
        verifyOrRevert(target, "depth texture attach");
        return;
    }
    if (msaaFbo && attachment == GL_COLOR_ATTACHMENT0) {
        orig_glFramebufferTexture2D(target, attachment, textarget, texture, level);
        multisampleDepth(target, 0);
        std::lock_guard<std::mutex> g(gLock);
        gMsaaFbos.erase(fbo);
        return;
    }
    orig_glFramebufferTexture2D(target, attachment, textarget, texture, level);
}

void my_glFramebufferRenderbuffer(GLenum target, GLenum attachment, GLenum rbTarget, GLuint rb) {
    gTargetGeneration++;
    orig_glFramebufferRenderbuffer(target, attachment, rbTarget, rb);
    if (!isDepthOrStencil(attachment) || rb == 0 || !active()) return;
    bool msaaFbo;
    {
        std::lock_guard<std::mutex> g(gLock);
        msaaFbo = gMsaaFbos.count(boundFbo(target)) > 0;
    }
    if (msaaFbo) {
        int samples = wantedSamples();
        if (samples > 1) {
            multisampleDepth(target, samples);
            verifyOrRevert(target, "depth renderbuffer attach");
        }
    }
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

bool repairFramebuffer(int fbo) {
    {
        std::lock_guard<std::mutex> g(gLock);
        if (gMsaaFbos.count((GLuint) fbo) == 0) return false;
    }
    GLint previous = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previous);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
    revertFramebuffer(GL_DRAW_FRAMEBUFFER, "unusable during rendering");
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previous);
    return true;
}

unsigned textureStorageGeneration() {
    return orig_glTexStorage2D && orig_glTexImage2D ? gStorageGeneration.load() : 0;
}

unsigned renderTargetGeneration() {
    const bool seen = textureStorageGeneration() && orig_glRenderbufferStorage && orig_glFramebufferTexture2D &&
                      orig_glFramebufferRenderbuffer && orig_glDeleteFramebuffers;
    return seen ? gStorageGeneration.load() + gTargetGeneration.load() : 0;  // both only go up
}

void *rtOrigTexStorage2D() { return (void *) orig_glTexStorage2D; }
void *rtOrigTexImage2D() { return (void *) orig_glTexImage2D; }

void installRenderTargetHooks() {
    gRtEnabled = config().hookRenderTargets && (config().colorDepth >= 24 || config().msaa > 1);
    bool textures = config().textureReplace.load();
    if (!gRtEnabled && !textures) return;
    int spare = 0;
    // Texture uploads go through these two hooks for texture replacement as well.
    hookAll("glTexStorage2D", (void *) my_glTexStorage2D, (void **) &orig_glTexStorage2D, spare);
    hookAll("glTexImage2D", (void *) my_glTexImage2D, (void **) &orig_glTexImage2D, spare);
    if (gRtEnabled) {
        hookAll("glRenderbufferStorage", (void *) my_glRenderbufferStorage, (void **) &orig_glRenderbufferStorage, spare);
    }
    if ((gRtEnabled && config().msaa > 1) || textures) {
        hookAll("glFramebufferTexture2D", (void *) my_glFramebufferTexture2D,
                (void **) &orig_glFramebufferTexture2D, spare);
    }
    if (gRtEnabled && config().msaa > 1) {
        hookAll("glFramebufferRenderbuffer", (void *) my_glFramebufferRenderbuffer,
                (void **) &orig_glFramebufferRenderbuffer, spare);
        hookAll("glRenderbufferStorageMultisample", (void *) my_glRenderbufferStorageMultisample,
                (void **) &orig_glRenderbufferStorageMultisample, spare);
        hookAll("glDeleteFramebuffers", (void *) my_glDeleteFramebuffers, (void **) &orig_glDeleteFramebuffers, spare);
    }
}

}
