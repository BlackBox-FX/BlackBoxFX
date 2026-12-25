// The engine prepares the scene for drawing (sorting, materials, shader values) in a job, one for each part of the picture.
// The game was built to run those jobs on the helper threads, but one rule in the engine turns that off for OpenGL ES, so
// the game thread worked through all of them itself: a third of its time in a crowd. The engine's OpenGL code is the same
// one that may do it on a desktop. This lets it through: every job records its commands, and the drawing thread plays them
// back in the old order, so the picture is the same.
// Chosen once, when the game starts. "parallel" in rewrites_off (config.txt) turns it off for the next start.
// Only this exact engine build.
#include "Common.h"
#include <link.h>
#include <pthread.h>
#include <unistd.h>
#include <zlib.h>
#include "xdl.h"

namespace fx {
namespace {
constexpr int kOpenGles = 11, kOneThread = 2, kHelpersRecord = 3;  // device kind; the engine's threading modes
std::atomic<bool> gOn{false};
int (*orig_Mode)(int, int) = nullptr;

int my_Mode(int wanted, int device) {
    const int mode = orig_Mode(wanted, device);
    if (device != kOpenGles || mode != kOneThread) return mode;
    gOn = true;
    return kHelpersRecord;
}
int unityHere(dl_phdr_info *info, size_t, void *base) {
    const char *name = info->dlpi_name ? strrchr(info->dlpi_name, '/') : nullptr;
    if (!name || strcmp(name, "/libunity.so") != 0) return 0;
    *(uintptr_t *) base = info->dlpi_addr;
    return 1;
}
void *waitForUnity(void *) {
    uintptr_t base = 0;
    for (int i = 0; i < 60000 && !base; i++) {
        xdl_iterate_phdr(unityHere, &base, XDL_DEFAULT);
        if (!base) usleep(2 * 1000);
    }
    if (!base) return nullptr;
#if defined(__aarch64__)
    constexpr uint32_t at = 0xd7e3ec, size = 0x1b0, crc = 0x42ba5dfa;
#else
    constexpr uint32_t at = 0x8c93fc, size = 0x1c0, crc = 0xb72b78be;  // ARM code
#endif
    const bool same = (uint32_t) crc32(0, (const Bytef *) (base + at), size) == crc;
    if (same) hookFunction((void *) (base + at), (void *) my_Mode, (void **) &orig_Mode, "choice of the drawing mode");
    return nullptr;
}
}  // namespace

bool parallelDrawing() { return gOn.load(std::memory_order_relaxed); }
void startParallelDrawing() {
    if (config().parallelOff.load() || config().rewritesOff.load() == -1) return;
    pthread_t thread;
    if (pthread_create(&thread, nullptr, waitForUnity, nullptr) == 0) pthread_detach(thread);
}
}  // namespace fx
