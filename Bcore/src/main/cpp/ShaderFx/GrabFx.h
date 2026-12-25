// Celtic Heroes 6.17 (Unity 6000.3.27f2, 32-bit): one copy of the screen for all "ice" pieces instead of one for each.
// Two of the game's shaders (Custom/S_yule25_IceShader: the Yule 2025 outfits, and S_CromSkull) look through themselves at
// a copy of the screen. They ask for it without giving it a name, and for those the engine copies the whole screen again
// for every single piece: 43 full-screen passes in one measured frame, 10 frames a second
// (the copying code was running then; which pieces asked for it was not seen).
// With a name the engine copies once per camera and uses that for all. Two instructions decide "has it no name?"; here
// they always say no, and the engine goes by the name it has for those anyway (_GrabTexture).
// The one difference: such a piece does not show another such piece behind it through its ice.
// Only this exact engine build; "grabs" in rewrites_off (config.txt) turns it off. Included by WorldFx.cpp after AnimFx.h.
#if defined(__arm__) || defined(__aarch64__)

constexpr int kGrabs = 1 << 29;

bool writeCode(uintptr_t at, const void *code, size_t size) {
    const uintptr_t page = (uintptr_t) sysconf(_SC_PAGESIZE), from = at & ~(page - 1), to = (at + size + page - 1) & ~(page - 1);
    if (mprotect((void *) from, to - from, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) return false;
    memcpy((void *) at, code, size);
    __builtin___clear_cache((char *) at, (char *) at + size);
    mprotect((void *) from, to - from, PROT_READ | PROT_EXEC);
    return memcmp((void *) at, code, size) == 0;
}
void hookGrabs() {
    if (config().rewritesOff.load() == -1 || !wanted(kGrabs)) return;
    struct { uint32_t at, size, crc; } const code[] = {  // preparing a copy, copying at once, copying when drawn, finding the copy
#if defined(__aarch64__)
        {0x740d94, 0x308, 0xe1d96e5a}, {0x74166c, 0xc4, 0x7aac22dc}, {0x7412bc, 0x280, 0xc5837c1e}};
    const uint32_t prepared[] = {0x2a1f03f9}, atOnce[] = {0x2a1f03e2}, look[] = {0x2a1f03e2};  // mov w25, wzr | mov w2, wzr (twice)
    constexpr uint32_t kPrepared = 0x740dd4, kAtOnce = 0x7416b4, kLook = 0x740e34;
#else
        {0x3c0a20, 0x258, 0xac09b364}, {0x3c1108, 0x48, 0x29b73964}, {0x3c11ac, 0x74, 0x558fdc43}, {0x3c0e38, 0x1d8, 0x7808e1e0}};
    const uint16_t prepared[] = {0xf04f, 0x0800}, atOnce[] = {0x2200};  // mov.w r8, #0 | movs r2, #0
    constexpr uint32_t kPrepared = 0x3c0a8c, kAtOnce = 0x3c113c;
#endif
    uintptr_t base = 0;
    xdl_iterate_phdr(unityAt, &base, XDL_DEFAULT);
    bool ok = base != 0;
    for (const auto &c : code) ok = ok && (uint32_t) crc32(0, (const Bytef *) (base + c.at), c.size) == c.crc;
    ok = ok && writeCode(base + kPrepared, prepared, sizeof prepared) && writeCode(base + kAtOnce, atOnce, sizeof atOnce);
#if defined(__aarch64__)
    ok = ok && writeCode(base + kLook, look, sizeof look);
#endif
}

#else
void hookGrabs() {}
#endif
