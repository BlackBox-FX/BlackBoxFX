// Celtic Heroes 6.17 (Unity 6000.3.27f2) bends every character piece into shape on the processor, every frame, although
// Unity's own compute skinning is in the package: the player setting "mesh deformation" was left at 0 (processor). It is
// set to 1 (graphics chip) here while the engine starts, before the first character is loaded. The engine itself still
// decides: without compute support, or for a piece it can't handle, it keeps using the processor.
// Setting 2 is the same work with up to five pieces of one kind in each job and all bones in one buffer. The engine
// decides about that by itself as well (16 storage buffers, at least three pieces). "batch" in rewrites_off (config.txt)
// goes back to 1, also while playing.
// Anything but this exact engine build is left alone. gpu_skinning=0 in config.txt turns it off.
#include "Common.h"

#if defined(__arm__) || defined(__aarch64__)

#include <link.h>
#include <pthread.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>
#include <zlib.h>

#include "xdl.h"

namespace fx {
namespace {

struct Code {
    uint32_t at;
    uint8_t size, bytes[36];
};
// "Skin on the graphics chip?", the getters of the player settings (two) and of the graphics capabilities.
constexpr Code kCode[] = {
#if defined(__aarch64__)
        {0xd3f5f4, 36, {0xfe, 0x4f, 0xbf, 0xa9, 0xfb, 0xd2, 0x08, 0x94, 0x08, 0x88, 0x42, 0xb9, 0x08, 0x03, 0x00, 0x34, 0xe6, 0xcf, 0xe6, 0x97, 0x08, 0xb0, 0x51, 0x39, 0x68, 0x00, 0x00, 0x37, 0xe8, 0x03, 0x1f, 0x2a, 0x13, 0x00, 0x00, 0x14}},
        {0xf741e4, 8, {0xe0, 0x03, 0x1f, 0x2a, 0xef, 0x69, 0xd9, 0x17}},
        {0x5ce9a4, 16, {0xa8, 0x83, 0x00, 0xd0, 0x08, 0x21, 0x24, 0x91, 0x00, 0xd9, 0x60, 0xf8, 0xc0, 0x03, 0x5f, 0xd6}},
        {0x6f359c, 12, {0x88, 0x7d, 0x00, 0x90, 0x00, 0xa1, 0x45, 0xf9, 0xc0, 0x03, 0x5f, 0xd6}},
#else
        {0x8838bc, 36, {0x10, 0x40, 0x2d, 0xe9, 0x84, 0x2f, 0x09, 0xfa, 0xd8, 0x01, 0x90, 0xe5, 0x00, 0x40, 0xa0, 0xe3, 0x00, 0x00,
                        0x50, 0xe3, 0x19, 0x00, 0x00, 0x0a, 0x60, 0x1a, 0xec, 0xfa, 0xdc, 0x03, 0xd0, 0xe5, 0x01, 0x00, 0x10, 0xe3}},
        {0xacf6d8, 6, {0x00, 0x20, 0xda, 0xf7, 0x07, 0x9f}},
        {0x2aa4ec, 16, {0x02, 0x49, 0x79, 0x44, 0x51, 0xf8, 0x20, 0x00, 0x70, 0x47, 0x00, 0xbf, 0xae, 0x86, 0xdd, 0x00}},
        {0x38a25c, 12, {0x01, 0x48, 0x78, 0x44, 0x00, 0x68, 0x70, 0x47, 0x9e, 0xc3, 0xd2, 0x00}},
#endif
};
#if defined(__aarch64__)
constexpr uint32_t kSettings = 0x1644908, kCapabilities = 0x16a3b40;  // where the getters look
constexpr uint32_t kDeformation = 0x288, kCanSkin = 0x46c;
constexpr uint32_t kCanBatch = 0xd40b58, kCanBatchCrc = 0x55f3d12e;  // "batches here?", the only one that asks for a 2
#else
constexpr uint32_t kSettings = 0x1082ba0, kCapabilities = 0x10b6600;
constexpr uint32_t kDeformation = 0x1d8, kCanSkin = 0x3dc;
constexpr uint32_t kCanBatch = 0x8850bc, kCanBatchCrc = 0x2550a716;
#endif
constexpr uint32_t kCanBatchSize = 0xac;
std::atomic<uint32_t *> gSetting{nullptr};  // once it has been set here, and only if the engine knows how to batch
uint32_t wantedSetting() { return config().batchOff.load(std::memory_order_relaxed) ? 1u : 2u; }

bool readOwn(uintptr_t address, void *to, size_t size) {  // fails instead of crashing if it isn't there
    iovec local{to, size}, remote{(void *) address, size};
    return syscall(__NR_process_vm_readv, getpid(), &local, 1UL, &remote, 1UL, 0UL) == (long) size;
}

int onLibrary(dl_phdr_info *info, size_t, void *base) {
    const char *name = info->dlpi_name ? strrchr(info->dlpi_name, '/') : nullptr;
    if (!name || strcmp(name, "/libunity.so") != 0) return 0;
    *(uintptr_t *) base = info->dlpi_addr;
    return 1;
}

void *watch(void *) {
    uintptr_t base = 0;
    for (int i = 0; i < 60000 && !base; i++) {
        xdl_iterate_phdr(onLibrary, &base, XDL_DEFAULT);
        if (!base) usleep(2 * 1000);
    }
    if (!base) return nullptr;
    for (const Code &c : kCode) {
        uint8_t there[sizeof c.bytes];
        if (!readOwn(base + c.at, there, c.size) || memcmp(there, c.bytes, c.size) != 0) {
            return nullptr;
        }
    }
    uint8_t code[kCanBatchSize];
    const bool batches = readOwn(base + kCanBatch, code, sizeof code) && (uint32_t) crc32(0, code, sizeof code) == kCanBatchCrc;
    // The settings object is there a moment before its values are read from the game's files, so keep looking for a
    // while and set the value again if it was overwritten.
    int writes = 0;
    double until = nowSec() + 120, told = 0;
    while (nowSec() < until) {
        uintptr_t settings = 0;
        uint32_t value = 0;
        if (readOwn(base + kSettings, &settings, sizeof settings) && settings && readOwn(settings + kDeformation, &value, 4)) {
            if (value > 2) break;
            if (value == 0) {
                __atomic_store_n((uint32_t *) (settings + kDeformation), batches ? wantedSetting() : 1u, __ATOMIC_RELEASE);
                if (batches) gSetting.store((uint32_t *) (settings + kDeformation), std::memory_order_release);
                if (++writes == 1) until = nowSec() + 20;
            } else if (batches && !gSetting.load(std::memory_order_relaxed)) {  // 1 or 2 from the start: skinningTick goes on from here
                gSetting.store((uint32_t *) (settings + kDeformation), std::memory_order_release);
            }
        }
        uintptr_t caps = 0;
        uint32_t can = 0;
        if (writes && told == 0 && readOwn(base + kCapabilities, &caps, sizeof caps) && caps && readOwn(caps + kCanSkin, &can, 4) && can) {
            told = nowSec();
        }
        usleep(told != 0 ? 5 * 1000 : 1000);
    }
    return nullptr;
}

}  // namespace

void skinningTick() {
    uint32_t *setting = gSetting.load(std::memory_order_acquire);
    if (!setting) return;
    const uint32_t now = __atomic_load_n(setting, __ATOMIC_RELAXED), wanted = wantedSetting();
    if (now != wanted && (now == 1 || now == 2)) __atomic_store_n(setting, wanted, __ATOMIC_RELEASE);
}

void startSkinningFix() {
    if (!config().gpuSkinning) {
        return;
    }
    pthread_t thread;
    if (pthread_create(&thread, nullptr, watch, nullptr) == 0) pthread_detach(thread);
}

}  // namespace fx

#else

namespace fx {
void startSkinningFix() {}
void skinningTick() {}
}

#endif
