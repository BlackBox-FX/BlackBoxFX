// 32-bit only: Unity reading files of 2 to 4 GB.
//
// Celtic Heroes 6.17's asset pack is 2.43 GB. A 32-bit game keeps positions in it in 32 bits, so anything past
// 2 GB (settings.json, catalog.bin) turns into a negative position, the read fails and the game waits on its title
// screen forever (Galaxy Tab A SM-T510, also without BlackBox FX). A seek from the start of a file can never be
// negative, so such a position is given its real value back. Only libunity.so's own calls are touched.
// 64-bit builds of the game don't have the problem and don't get any of this.
#include "Common.h"

#if defined(__arm__)

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <elf.h>
#include <link.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "xdl.h"

namespace fx {
namespace {

int64_t wideOffset(int64_t offset) {
    if (offset >= 0 || offset < INT32_MIN) return offset;
    const int64_t real = (int64_t) (uint32_t) offset;
    return real;
}

off64_t my_lseek64(int fd, off64_t offset, int whence) {
    if (whence == SEEK_SET) offset = wideOffset(offset);
    return lseek64(fd, offset, whence);
}

void *my_mmap(void *address, size_t size, int protection, int flags, int fd, off_t offset) {
    if (offset >= 0 || (flags & MAP_ANONYMOUS)) return mmap(address, size, protection, flags, fd, offset);
    const int64_t real = wideOffset(offset);
    if (real & 4095) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    return (void *) syscall(__NR_mmap2, address, size, protection, flags, fd, (unsigned long) (real >> 12));
}

struct Import { const char *name; void *mine; };
const Import kImports[] = {{"lseek64", (void *) my_lseek64}, {"mmap", (void *) my_mmap}};

// Points libunity's imports at the functions above. Returns how many now are.
int patchImports(const dl_phdr_info *info) {
    const ElfW(Dyn) *dynamic = nullptr;
    for (int i = 0; i < info->dlpi_phnum; i++)
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC)
            dynamic = (const ElfW(Dyn) *) (info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
    if (!dynamic) return 0;
    const ElfW(Rel) *rel = nullptr;
    const ElfW(Sym) *symbols = nullptr;
    const char *strings = nullptr;
    size_t size = 0;
    for (; dynamic->d_tag != DT_NULL; dynamic++) {
        if (dynamic->d_tag == DT_JMPREL) rel = (const ElfW(Rel) *) (info->dlpi_addr + dynamic->d_un.d_ptr);
        else if (dynamic->d_tag == DT_PLTRELSZ) size = dynamic->d_un.d_val;
        else if (dynamic->d_tag == DT_SYMTAB) symbols = (const ElfW(Sym) *) (info->dlpi_addr + dynamic->d_un.d_ptr);
        else if (dynamic->d_tag == DT_STRTAB) strings = (const char *) (info->dlpi_addr + dynamic->d_un.d_ptr);
    }
    if (!rel || !symbols || !strings) return 0;
    int done = 0;
    const uintptr_t page = (uintptr_t) sysconf(_SC_PAGESIZE);
    for (size_t i = 0; i < size / sizeof(*rel); i++) {
        const char *name = strings + symbols[ELF32_R_SYM(rel[i].r_info)].st_name;
        for (const Import &want : kImports) {
            if (strcmp(name, want.name) != 0) continue;
            void **slot = (void **) (info->dlpi_addr + rel[i].r_offset);
            if (*slot != want.mine) {
                void *start = (void *) ((uintptr_t) slot & ~(page - 1));
                if (mprotect(start, page, PROT_READ | PROT_WRITE) != 0) continue;
                __atomic_store_n(slot, want.mine, __ATOMIC_RELEASE);
                mprotect(start, page, PROT_READ);
            }
            done++;
        }
    }
    return done;
}

int onLibrary(dl_phdr_info *info, size_t, void *result) {
    const char *name = info->dlpi_name ? strrchr(info->dlpi_name, '/') : nullptr;
    if (!name || strcmp(name, "/libunity.so") != 0) return 0;
    *(int *) result = patchImports(info);
    return 1;
}

void *watch(void *) {
    // Ready before the game opens its asset list. The library can be listed while the system is still filling in
    // its imports, so look again for a few seconds after the first time.
    int found = 0;
    for (int i = 0; i < 12000 && found < 500; i++) {
        int done = 0;
        xdl_iterate_phdr(onLibrary, &done, XDL_DEFAULT);
        if (done || found) found++;
        usleep(10 * 1000);
    }
    return nullptr;
}

}  // namespace

void startBigFileFix() {
    pthread_t thread;
    if (pthread_create(&thread, nullptr, watch, nullptr) == 0) pthread_detach(thread);
}

}  // namespace fx

#else

namespace fx {
void startBigFileFix() {}
}

#endif
