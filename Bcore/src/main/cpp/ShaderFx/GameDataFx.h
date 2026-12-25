// Celtic Heroes 6.17 reads its item / mob / skill database from one 102 MB text file and then keeps that text in
// memory twice for as long as it runs: the text asset itself and the byte array made from it for the reader
// (205 MB; the database built from it is separate and stays). On devices with little memory Android then closes
// the game on its title screen. Both copies are given back once the game has read them. Devices with 4 GB or
// more are left alone. Included by WorldFx.cpp.

bool readOwn(uintptr_t address, void *to, size_t size) {  // fails instead of crashing if it isn't there
    iovec local{to, size}, remote{(void *) address, size};
    return syscall(__NR_process_vm_readv, getpid(), &local, 1UL, &remote, 1UL, 0UL) == (long) size;
}

// The reader's byte array: a script array of exactly the text's length ending in the same text. Large script
// blocks start on a page. 0 = there is none.
uintptr_t findReaderCopy(uintptr_t kind, const char *tail, size_t tailSize, size_t length) {
    const size_t header = 4 * sizeof(void *), page = (size_t) sysconf(_SC_PAGESIZE);
    std::string maps;
    readFile("/proc/self/maps", maps);
    char there[256];
    for (size_t at = 0; at < maps.size();) {
        size_t end = maps.find('\n', at);
        if (end == std::string::npos) end = maps.size();
        unsigned long long from = 0, to = 0, inode = 1;
        char mode[8] = "";
        const bool area = sscanf(maps.substr(at, end - at).c_str(), "%llx-%llx %7s %*s %*s %llu", &from, &to, mode, &inode) == 4;
        at = end + 1;
        if (!area || inode != 0 || mode[0] != 'r' || mode[1] != 'w') continue;
        for (uintptr_t p = (uintptr_t) from; p + header + length <= to; p += page) {
            uintptr_t head[4];
            if (readOwn(p, head, sizeof head) && head[0] == kind && head[2] == 0 && head[3] == length &&
                readOwn(p + header + length - tailSize, there, tailSize) && memcmp(there, tail, tailSize) == 0)
                return p;
        }
    }
    return 0;
}

// On the game's thread. First the text asset, as soon as the reader has its own copy; then that copy, once the
// database is built. Nothing in the game looks at either again.
void freeDatabaseText(void *controller) {
    static bool done = false;
    static double next = 0, built = 0, status = 0;
    static uintptr_t kind = 0, copy = 0;
    static size_t length = 0;
    static char tail[256];
    if (done || !controller || !lowMemoryDevice() || nowSec() < next) return;
    next = nowSec() + 1;
    void *k = gA.object_get_class(controller);
    static const size_t text = instOff(k, "balanceClientJson"), database = instOff(k, "<Balance>k__BackingField");
    static const void *cleanUp = findMethod(findClassIn("UnityEngine.CoreModule.dll", "UnityEngine", "Resources"), "UnloadUnusedAssets", 0);
    if (!text || !database || !cleanUp) {
        done = true;
        return;
    }
    const bool ready = at<void *>(controller, database) != nullptr;
    if (!length) {
        void *il2cpp = xdl_open("libil2cpp.so", XDL_DEFAULT);
        void *(*icall)(const char *) = nullptr;
        void *(*arrayClass)(void *, uint32_t) = nullptr;
        void *byte = findClassIn("mscorlib.dll", "System", "Byte");
        if (il2cpp && byte) load(il2cpp, "il2cpp_resolve_icall", icall), load(il2cpp, "il2cpp_array_class_get", arrayClass);
        auto dataOf = icall ? (const char *(*)(void *)) icall("UnityEngine.TextAsset::GetDataPtr_Injected") : nullptr;
        auto sizeOf = icall ? (int64_t (*)(void *)) icall("UnityEngine.TextAsset::GetDataSize_Injected") : nullptr;
        const size_t pointer = instOff(findClassIn("UnityEngine.CoreModule.dll", "UnityEngine", "Object"), "m_CachedPtr");
        void *asset = at<void *>(controller, text), *native = asset && pointer ? at<void *>(asset, pointer) : nullptr;
        const char *data = native && dataOf ? dataOf(native) : nullptr;
        const size_t size = data && sizeOf ? (size_t) sizeOf(native) : 0;
        if (size < 8 * 1024 * 1024 || !arrayClass) {
            done = true;
            return;
        }
        length = size;
        memcpy(tail, data + size - sizeof tail, sizeof tail);
        kind = (uintptr_t) arrayClass(byte, 1);
    }
    if (!copy) {
        copy = findReaderCopy(kind, tail, sizeof tail, length);
        if (nowSec() > status) {
            status = nowSec() + 10;
        }
        if (!copy && !ready) return;
        // Resources.UnloadAsset is stripped from this game: let go of the last reference and have Unity clean up.
        at<void *>(controller, text) = nullptr;
        invoke(cleanUp, nullptr);
        if (!copy) done = true;
        return;
    }
    if (!ready) {
        if (nowSec() > status) {
            status = nowSec() + 10;
        }
        return;
    }
    if (built == 0) built = nowSec();
    if (nowSec() - built < 4) return;  // let the loader finish its last step
    done = true;
    void (*stopWorld)() = nullptr, (*startWorld)() = nullptr;
    void *il2cpp = xdl_open("libil2cpp.so", XDL_DEFAULT);
    if (!il2cpp || !load(il2cpp, "il2cpp_stop_gc_world", stopWorld) || !load(il2cpp, "il2cpp_start_gc_world", startWorld)) return;
    // Only the whole pages of text go back to the system (they'd read as zeros); the array itself stays valid.
    // The script world stands still meanwhile, so the block can't be handed out again between look and free.
    const size_t header = 4 * sizeof(void *), page = (size_t) sysconf(_SC_PAGESIZE);
    uintptr_t head[4];
    char there[sizeof tail];
    stopWorld();  // no memory may be allocated until startWorld
    bool freed = readOwn(copy, head, sizeof head) && head[0] == kind && head[2] == 0 && head[3] == length &&
                 readOwn(copy + header + length - sizeof tail, there, sizeof there) && memcmp(there, tail, sizeof tail) == 0;
    if (freed) {
        const uintptr_t from = (copy + header + page - 1) & ~(page - 1), to = (copy + header + length) & ~(page - 1);
        freed = madvise((void *) from, to - from, MADV_DONTNEED) == 0;
    }
    startWorld();
}
