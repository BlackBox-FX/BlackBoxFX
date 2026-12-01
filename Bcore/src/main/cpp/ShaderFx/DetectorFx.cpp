// Game anti-cheat detector hooks (CodeStage ACTk): kept from the former chat bridge module, which was
// removed when BlackBox FX became graphics-only. Runs once the game's scripts have started.

#include "Common.h"

#include "xdl.h"

#include <pthread.h>
#include <unistd.h>

#include <cstdint>
#include <cstring>

namespace fx {
namespace {

struct Il2Cpp {
    void *(*domain_get)() = nullptr;
    void *(*thread_attach)(void *) = nullptr;
    const void **(*domain_get_assemblies)(const void *, size_t *) = nullptr;
    const void *(*assembly_get_image)(const void *) = nullptr;
    const char *(*image_get_name)(const void *) = nullptr;
    size_t (*image_get_class_count)(const void *) = nullptr;
    void *(*image_get_class)(const void *, size_t) = nullptr;
    const char *(*class_get_namespace)(void *) = nullptr;
    const void *(*class_get_methods)(void *, void **) = nullptr;
    const char *(*method_get_name)(const void *) = nullptr;
    uint32_t (*method_get_param_count)(const void *) = nullptr;
    uint32_t (*method_get_flags)(const void *, uint32_t *) = nullptr;
};

Il2Cpp gApi;
constexpr uint32_t kMethodStatic = 0x10;

template<typename T>
bool load(void *handle, const char *name, T &out) {
    void *p = xdl_sym(handle, name, nullptr);
    if (!p) p = xdl_dsym(handle, name, nullptr);
    out = reinterpret_cast<T>(p);
    return p != nullptr;
}

bool loadApi(void *h) {
    bool ok = true;
    ok &= load(h, "il2cpp_domain_get", gApi.domain_get);
    ok &= load(h, "il2cpp_thread_attach", gApi.thread_attach);
    ok &= load(h, "il2cpp_domain_get_assemblies", gApi.domain_get_assemblies);
    ok &= load(h, "il2cpp_assembly_get_image", gApi.assembly_get_image);
    ok &= load(h, "il2cpp_image_get_name", gApi.image_get_name);
    ok &= load(h, "il2cpp_image_get_class_count", gApi.image_get_class_count);
    ok &= load(h, "il2cpp_image_get_class", gApi.image_get_class);
    ok &= load(h, "il2cpp_class_get_namespace", gApi.class_get_namespace);
    ok &= load(h, "il2cpp_class_get_methods", gApi.class_get_methods);
    ok &= load(h, "il2cpp_method_get_name", gApi.method_get_name);
    ok &= load(h, "il2cpp_method_get_param_count", gApi.method_get_param_count);
    ok &= load(h, "il2cpp_method_get_flags", gApi.method_get_flags);
    return ok;
}

void noOpInstance(void *, const void *) {
}

void *followBranch(void *p) {
    for (int i = 0; p && i < 4; i++) {
        uint32_t insn = *reinterpret_cast<const uint32_t *>(p);
        if ((insn & 0xFC000000u) != 0x14000000u) break;
        int64_t offset = (int64_t) ((int32_t) (insn << 6) >> 6) * 4;
        p = reinterpret_cast<char *>(p) + offset;
    }
    return p;
}

void disableCheatDetectors(void *domain) {
    size_t count = 0;
    const void **assemblies = gApi.domain_get_assemblies(domain, &count);
    int hooked = 0;
    for (size_t a = 0; a < count; a++) {
        const void *image = gApi.assembly_get_image(assemblies[a]);
        const char *imageName = gApi.image_get_name(image);
        if (!imageName || strcmp(imageName, "ACTk.Runtime.dll") != 0) continue;
        size_t n = gApi.image_get_class_count(image);
        for (size_t i = 0; i < n; i++) {
            void *klass = gApi.image_get_class(image, i);
            if (!klass) continue;
            const char *ns = gApi.class_get_namespace(klass);
            if (!ns || strcmp(ns, "CodeStage.AntiCheat.Detectors") != 0) continue;
            void *it = nullptr;
            while (const void *m = gApi.class_get_methods(klass, &it)) {
                uint32_t iflags = 0;
                bool isStatic = gApi.method_get_flags(m, &iflags) & kMethodStatic;
                const char *name = gApi.method_get_name(m);
                if (isStatic || gApi.method_get_param_count(m) != 0) continue;
                if (strcmp(name, "InvokeCheatingDetectedEvent") != 0 && strcmp(name, "StartDetectionAutomatically") != 0) {
                    continue;
                }
                void *code = *reinterpret_cast<void *const *>(m);
                void *orig = nullptr;
                if (code && hookFunction(followBranch(code), (void *) noOpInstance, &orig, name)) hooked++;
            }
        }
    }
    LOGI("%d methods disabled", hooked);
}

void *detectorThread(void *) {
    void *handle = nullptr;
    for (int i = 0; i < 240 && !handle; i++) {
        handle = xdl_open("libil2cpp.so", XDL_DEFAULT);
        if (!handle) usleep(250 * 1000);
    }
    if (!handle || !loadApi(handle)) return nullptr;
    for (int i = 0; i < 600 && !unityScriptsRunning(); i++) usleep(250 * 1000);
    if (!unityScriptsRunning()) return nullptr;
    sleep(5);
    void *domain = gApi.domain_get();
    if (!domain) return nullptr;
    gApi.thread_attach(domain);
    disableCheatDetectors(domain);
    return nullptr;
}

}  // namespace

void startDetectorHooks() {
    pthread_t thread;
    if (pthread_create(&thread, nullptr, detectorThread, nullptr) == 0) pthread_detach(thread);
}

}  // namespace fx
