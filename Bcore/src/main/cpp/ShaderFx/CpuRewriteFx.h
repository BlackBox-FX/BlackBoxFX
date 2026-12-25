// Celtic Heroes 6.17: work the game's main thread repeats, done once. Same results, same order.
// Offsets come from reading the game's code; each part first checks that the code is exactly the code that was read.
// Included by WorldFx.cpp after GameRewriteFx.h; switches in rewrites_off (config.txt) as there.
#if defined(__arm__) || defined(__aarch64__)

enum CpuRewrite { kTime = 1 << 13, kMobs = 1 << 14, kNetwork = 1 << 15, kEvents = 1 << 16, kDeaths = 1 << 17, kIcons = 1 << 18,
                  kCountdown = 1 << 19, kAnimation = 1 << 20, kCompanions = 1 << 21, kLogs = 1 << 22, kLoadScreen = 1 << 23 };

bool sameCode(void *code, size_t size, uint32_t want, size_t size64, uint32_t want64) {  // the first bytes may already carry a hook
    if (sizeof(void *) == 8) { size = size64; want = want64; }
    return code && crc32(0, static_cast<const Bytef *>(code) + 16, (uInt) (size - 16)) == want;
}

// ---- one server time for a whole pass over the characters
double (*orig_ServerTime)(void *, const void *) = nullptr;
struct { int depth; void *net; double value; } gPass = {};
double my_ServerTime(void *net, const void *method) {
    if (!gPass.depth) return orig_ServerTime(net, method);
    if (gPass.net != net) { gPass.net = net; gPass.value = orig_ServerTime(net, method); }
    return gPass.value;
}
void beginPass() { if (!gPass.depth++) gPass.net = nullptr; }
void endPass() { gPass.depth--; }
void (*orig_MobsAndPlayers)(void *, V3, uint32_t, const void *) = nullptr;
void my_MobsAndPlayers(void *game, V3 at_, uint32_t make, const void *method) {
    beginPass();
    orig_MobsAndPlayers(game, at_, make, method);
    endPass();
}
void (*orig_Npcs)(void *, const void *) = nullptr;
void my_Npcs(void *game, const void *method) { beginPass(); orig_Npcs(game, method); endPass(); }

// ---- every creature of the zone: place and distance here, the game's own code only when something changes
void (*orig_Mob)(void *, void *, V3, uint32_t, const void *) = nullptr;
void my_Mob(void *game, void *mob, V3 me, uint32_t make, const void *method) {
    void *ctrl = game ? at<void *>(game, AT(0x90, 0xd8)) : nullptr, *net = ctrl ? at<void *>(ctrl, AT(0x138, 0x200)) : nullptr;
    if (!mob || !net) return orig_Mob(game, mob, me, make, method);
    const double now = my_ServerTime(net, nullptr), end = at<double>(mob, AT(0x40, 0x50)), start = at<double>(mob, AT(0x38, 0x48));
    const V3 from = at<V3>(mob, AT(0x1c, 0x2c)), to = at<V3>(mob, AT(0x28, 0x38));
    V3 p = to;
    if (end > now && end - start > 0) {
        const float t = (float) ((now - start) / (end - start));
        p = {from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t, from.z + (to.z - from.z) * t};
    }
    at<V3>(mob, AT(0x10, 0x20)) = p;
    const float dx = p.x - me.x, dz = p.z - me.z, size = at<float>(mob, AT(0x70, 0x80)), k = 3.0f / (size * size);
    const float d = (dx * dx + dz * dz) * (k < 1 ? k : 1.0f);
    at<float>(mob, AT(0x7c, 0x8c)) = d;
    void *shown = at<void *>(mob, AT(0x80, 0x90));
    bool same_;
    if (!shown) same_ = !(d < at<float>(game, AT(0x20, 0x30)));                         // too far to be made
    else if (at<uint8_t>(mob, AT(0x8c, 0xa8))) same_ = true;
    else if (d > at<float>(game, AT(0x24, 0x34))) same_ = false;                        // far enough to go
    else same_ = at<uint8_t>(shown, AT(0x198, 0x1ec)) == (d < at<float>(game, AT(0xbc, 0x120)) && d > 0.25f);  // seen or not as before
    if (same_) return;
    orig_Mob(game, mob, me, make, method);
}

// ---- messages from the server: a burst is spread over a few frames, always in order and never held for long
void *(*orig_ReadMessage)(void *, const void *) = nullptr;
void (*orig_NetUpdate)(void *, const void *) = nullptr;
struct { bool on, held; int reads, streak; double from; } gNet = {};
void *my_ReadMessage(void *peer, const void *method) {
    if (gNet.on && gNet.streak < 3 && gNet.reads >= 6 && nowSec() - gNet.from > 0.006 * (1 + gNet.streak)) {
        gNet.held = true;
        return nullptr;  // the rest waits in the game's own queue
    }
    gNet.reads++;
    return orig_ReadMessage(peer, method);
}
void my_NetUpdate(void *self, const void *method) {
    gNet.on = gSc.zone != nullptr;  // in the world only
    gNet.held = false;
    gNet.reads = 0;
    gNet.from = nowSec();
    orig_NetUpdate(self, method);
    gNet.on = false;
    gNet.streak = gNet.held ? gNet.streak + 1 : 0;
}

// ---- event queues: the time limit counts the time the events really take
struct EventClass { bool (*trigger)(void *, void *, const void *); void (*orig)(void *, const void *); };
EventClass gEv[2] = {};
void *queueCall(void *queue, size_t slot) {  // System.Collections.Queue, the way the game's own code calls it
    void *k = at<void *>(queue, 0);
    return at<void *(*)(void *, const void *)>(k, slot)(queue, at<const void *>(k, slot + sizeof(void *)));
}
void eventUpdate(EventClass &e, void *self, const void *method) {
    if (!at<uint8_t>(self, AT(8, 0x10)) || !at<void *>(self, AT(0x14, 0x20))) return e.orig(self, method);  // no limit: everything is done at once anyway
    static bool told = false;
    if (!told) { told = true; }
    const double from = nowSec();
    do {
        void *queue = at<void *>(self, AT(0x14, 0x20));
        if (!queue || (int) (intptr_t) queueCall(queue, AT(0x110, 0x1d8)) <= 0) return;
        e.trigger(self, queueCall(queue, AT(0x150, 0x258)), nullptr);
    } while (nowSec() - from <= at<float>(self, AT(0xc, 0x14)));
}
void my_Events0(void *self, const void *method) { eventUpdate(gEv[0], self, method); }
void my_Events1(void *self, const void *method) { eventUpdate(gEv[1], self, method); }

// ---- a death: only characters that have something to do with the dead one go through the full reaction
void (*orig_React)(void *, void *, const void *) = nullptr;
void my_React(void *self, void *dead, const void *method) {
    void *data = dead ? at<void *>(dead, AT(0x188, 0x1d0)) : nullptr, *player = at<void *>(self, AT(8, 0x10)), *list = player ? at<void *>(player, AT(0xc, 0x18)) : nullptr;
    if (!data || !list || at<void *>(self, AT(0xe8, 0x108)) == dead || at<void *>(self, AT(0xe4, 0x100)) == dead) return orig_React(self, dead, method);
    const int id = at<int32_t>(data, AT(0x28, 0x50));
    List pending(list);
    for (int i = 0; i < pending.size; i++) {
        void *d = pending[i];
        if (!d || at<int32_t>(d, AT(8, 0x10)) == id) return orig_React(self, dead, method);
    }
}

// ---- status effect icons: nothing new and nothing gone = nothing to build
void (*orig_Grid)(void *, void *, const void *) = nullptr;
bool gridUnchanged(void *self, void *effects) {
    void *list = at<void *>(self, AT(0x18, 0x30));
    if (!effects || !list || living(at<void *>(self, AT(0x24, 0x48)))) return false;  // with the details box open: the game's way
    List icons(list), all(effects);
    if (icons.size != all.size || icons.size > 64) return false;
    uint64_t used = 0;
    int ids[64];
    for (int i = 0; i < icons.size; i++) {
        void *image = icons[i] ? at<void *>(icons[i], AT(0x28, 0x38)) : nullptr;
        if (!living(image) || !living(at<void *>(image, AT(0x80, 0xd8)))) return false;  // picture still missing
        ids[i] = at<int32_t>(icons[i], AT(0x24, 0x34));
    }
    for (int i = 0; i < all.size; i++) {
        void *t = all[i] ? at<void *>(all[i], AT(0x18, 0x20)) : nullptr;
        if (!t) return false;
        int k = 0;
        while (k < icons.size && ids[k] != at<int32_t>(t, AT(8, 0x10))) k++;
        if (k == icons.size) return false;
        used |= 1ull << k;
    }
    for (int i = 0; i < icons.size; i++) if (!(used >> i & 1)) return false;  // one has to go
    for (int i = 0; i < icons.size; i++) at<uint8_t>(icons[i], AT(0x11, 0x21)) = 0;
    setRef(self, AT(0x20, 0x40), effects);
    return true;
}
void my_Grid(void *self, void *effects, const void *method) {
    if (gridUnchanged(self, effects)) return;
    orig_Grid(self, effects, method);
}

// ---- the countdown in the details box: written when the number on it changes
void (*orig_Box)(void *, const void *) = nullptr;
double (*gSystemSeconds)(void *, const void *) = nullptr;
void my_Box(void *self, const void *method) {
    static struct { void *box, *label, *text; double end; int kind, minutes, seconds; } last = {};
    void *ctrl = at<void *>(self, AT(0x10, 0x20)), *label = at<void *>(self, AT(0x2c, 0x50));
    const double end = at<double>(self, AT(0x18, 0x30));
    if (!(end > 0) || !ctrl || !label) return orig_Box(self, method);
    const double left = end - gSystemSeconds(ctrl, nullptr);
    if (!(left >= 0) || left > 1e9) return orig_Box(self, method);
    const int whole = (int) left, kind = whole < 60 ? 0 : whole < 120 ? 1 : 2, seconds = (int) nearbyint(fmod(left, 60.0));
    if (last.box == self && last.label == label && last.text == at<void *>(self, AT(0x48, 0x80)) && last.end == end && last.kind == kind &&
        last.minutes == whole / 60 && last.seconds == seconds) return;
    last = {self, label, at<void *>(self, AT(0x48, 0x80)), end, kind, whole / 60, seconds};
    orig_Box(self, method);
}

// ---- how far an animation is: the object's Animation part is remembered, its progress is always read fresh
struct AnimAt { void *model, *object, *handle; };
AnimAt gAnims[256] = {};
float (*orig_Progress)(void *, const void *) = nullptr;
void *(*gAnimState)(void *, void *, const void *) = nullptr;
float (*gAnimTime)(void *, const void *) = nullptr;
const void *gObjectComponent = nullptr;
void *gAnimationType = nullptr;
float my_Progress(void *self, const void *method) {
    void *name = at<void *>(self, AT(0x30, 0x60)), *object = at<void *>(self, AT(0x40, 0x78));
    if (!name) return orig_Progress(self, method);
    if (at<int32_t>(name, kStrLength) == 0 || !living(object)) return 0;
    void *native = at<void *>(object, gE.cached);
    AnimAt &a = gAnims[slotFor(self, 0, 256)];
    void *animation = a.model == self && a.object == native && a.handle ? gE.handleTarget(a.handle) : nullptr;
    if (!living(animation)) {
        void *args[] = {gAnimationType};
        animation = invoke(gObjectComponent, object, args);
        if (!living(animation)) return orig_Progress(self, method);
        if (a.handle) gE.handleFree(a.handle);
        a = {self, native, gE.weakHandle(animation, false)};
    }
    void *state = gAnimState(animation, name, nullptr);
    return state ? fmodf(gAnimTime(state, nullptr), 1.0f) : orig_Progress(self, method);
}

// ---- pets: the ground under one that stands still is looked up twice a second, not twice a frame
struct Ground { void *pet; V3 in, out, toward; V4 turn, result; uint8_t flying; double when; };
Ground gGround[64] = {};
void (*orig_Ground)(void *, V3, const void *) = nullptr;
bool same(const V3 &a, const V3 &b) { return memcmp(&a, &b, sizeof(V3)) == 0; }
void my_Ground(void *self, V3 toward, const void *method) {
    void *pet = at<void *>(self, AT(8, 0x10)), *object = pet ? at<void *>(pet, AT(0x10, 0x20)) : nullptr;
    if (!living(object)) return orig_Ground(self, toward, method);
    const V4 turn = gE.rotation(gE.transformOf(object, nullptr), nullptr);
    const V3 in = at<V3>(self, AT(0x2c, 0x38));
    Ground &g = gGround[slotFor(self, 0, 64)];
    const double now = nowSec();
    if (g.pet == self && now - g.when < 0.5 && (same(g.in, in) || same(g.out, in)) && same(g.toward, toward) && same(g.turn, turn) &&
        g.flying == at<uint8_t>(self, AT(0x48, 0x54))) {
        at<V3>(self, AT(0x2c, 0x38)) = g.out;
        at<V4>(self, AT(0x38, 0x44)) = g.result;
        return;
    }
    orig_Ground(self, toward, method);
    g = {self, in, at<V3>(self, AT(0x2c, 0x38)), toward, turn, at<V4>(self, AT(0x38, 0x44)), at<uint8_t>(self, AT(0x48, 0x54)), now};
}

// ---- the game's notes to itself: written without collecting a list of every function they came through
void (*orig_Log)(int, int, void *, void *, const void *) = nullptr;
void my_Log(int type, int option, void *text, void *context, const void *method) {  // 0 error, 1 assert, 2 warning, 3 note, 4 exception
    if (type == 2 || type == 3) { option = 1; }
    orig_Log(type, option, text, context, method);
}

// ---- footsteps: how far the animation has got matters only while walking or running (1, 2, 50, 51 in the game's code), but
// it was worked out for everyone, every frame. "Not a number" as the last progress: the game compares with it, finds no
// step in the first frame of walking and stores the real one, as it does from then on.
void (*orig_Footsteps)(void *, const void *) = nullptr;
void my_Footsteps(void *self, const void *method) {
    void *who = self ? at<void *>(self, AT(0x8, 0x10)) : nullptr, *controller = who ? at<void *>(who, AT(0x50, 0x60)) : nullptr;
    if (controller && at<void *>(controller, AT(0x5c, 0x80))) {
        const int playing = at<int32_t>(controller, AT(0x50, 0x6c));
        if (playing != 1 && playing != 2 && playing != 50 && playing != 51) { at<uint32_t>(self, AT(0x18, 0x28)) = 0x7fc00000; return; }
    }
    orig_Footsteps(self, method);
}

// ---- the loading screen going away: the same two heavy requests come twice within one frame, just as the world appears
// It asks for unused things to be unloaded, then its own picture, on being destroyed, asks again. The second one also covers
// what the first would find, so only that one is done (or the first after all, when no second one comes).
struct { uintptr_t from, to; void *unload; double waiting, collected; int count; int (*collections)(int, const void *); } gLs = {};
void (*orig_Collect)(const void *) = nullptr;
bool fromLoadingScreen(uintptr_t a) { return gLs.from && a > gLs.from && a < gLs.to; }
bool secondUnloadComes(uintptr_t caller) {
    if (!fromLoadingScreen(caller)) { gLs.waiting = 0; return false; }
    gLs.waiting = nowSec();
    return true;
}
void my_Collect(const void *method) {  // script memory: not again when it was cleaned up moments ago
    if (fromLoadingScreen((uintptr_t) __builtin_return_address(0)) && gLs.collected > 0 && nowSec() - gLs.collected < 30) return;
    orig_Collect(method);
}
void tickLoadingScreen() {
    if (!gLs.from) return;
    const int n = gLs.collections(0, nullptr);
    if (n != gLs.count) { gLs.count = n; gLs.collected = nowSec(); }
    if (gLs.waiting > 0 && nowSec() - gLs.waiting > 0.5) {
        gLs.waiting = 0;
        reinterpret_cast<void *(*)(const void *)>(gLs.unload)(nullptr);
    }
}

void tickCpu() {
    tickLoadingScreen();
}

void hookCpu() {
    if (config().rewritesOff.load() == -1 || !gE.ok) return;
    auto hook = [](void *code, void *mine, void *orig, const char *what) { return code && hookFunction(code, mine, (void **) orig, what); };
    const char *core = "UnityEngine.CoreModule.dll", *ns = "UnityEngine";
    void *net = findClass("NetworkManager"), *kChar = findClass("CCharacter"), *model = findClass("CMD5_Model");
    if (wanted(kTime | kMobs)) {
        const bool ok = hook(codeOf(net, "getServerTime", 0), (void *) my_ServerTime, &orig_ServerTime, "NetworkManager.getServerTime");
        const bool a = ok && hook(codeOf(gKG, "updateMobsAndPlayers", 2), (void *) my_MobsAndPlayers, &orig_MobsAndPlayers, "CGame.updateMobsAndPlayers");
        if (ok) hook(codeOf(gKG, "updateNPCs", 0), (void *) my_Npcs, &orig_Npcs, "CGame.updateNPCs");
        void *mob = codeOf(gKG, "UpdateMob", 3);
        if (wanted(kMobs) && a && sameCode(mob, 0x298, 0x5bd5db98, 0x1ec, 0x78fcf9b6)) hook(mob, (void *) my_Mob, &orig_Mob, "CGame.UpdateMob");
    }
    if (wanted(kNetwork)) {
        void *peer = nullptr, *update = codeOf(net, "update", 0);
        for (const char *dll : {"Assembly-CSharp.dll", "Lidgren.Network.dll", "Assembly-CSharp-firstpass.dll"})
            if (!peer) peer = findClassIn(dll, "Lidgren.Network", "NetPeer");
        if (peer && gSc.combine && sameCode(update, 0x180, 0xaf3756a4, 0x910, 0xb966af02) && hook(codeOf(peer, "ReadMessage", 0), (void *) my_ReadMessage, &orig_ReadMessage, "NetPeer.ReadMessage")) hook(update, (void *) my_NetUpdate, &orig_NetUpdate, "NetworkManager.update");
    }
    if (wanted(kEvents)) {
        void *a = findClass("EventManager"), *b = findClass("GameEventManager"), *ua = codeOf(a, "Update", 0), *ub = codeOf(b, "Update", 0);
        if (sameCode(ua, 0x204, 0x368bf6d0, 0x1d0, 0xc5e56746) && take(gEv[0].trigger, a, "TriggerEvent", 1)) hook(ua, (void *) my_Events0, &gEv[0].orig, "EventManager.Update");
        if (sameCode(ub, 0x200, 0x2809db8b, 0x1d0, 0x2914dde5) && take(gEv[1].trigger, b, "TriggerGameEvent", 1)) hook(ub, (void *) my_Events1, &gEv[1].orig, "GameEventManager.Update");
    }
    if (wanted(kDeaths)) {
        void *react = codeOf(kChar, "ReactToEntityDeath", 1);
        const bool ok = sameCode(react, 0x1d0, 0xfdb2de89, 0x188, 0x67883b19) && sameCode(codeOf(kChar, "RemoveAllSkillsOnTarget", 5), 0x304, 0xe8fee017, 0x24c, 0xdccf0f8c) &&
                        sameCode(codeOf(kChar, "RemoveAllAttacksOnTarget", 5), 0x26c, 0x95501622, 0x1f8, 0x86dba30b);
        if (ok) hook(react, (void *) my_React, &orig_React, "CCharacter.ReactToEntityDeath");
    }
    if (wanted(kIcons)) {
        void *grid = codeOf(findClass("HUDStatusEffectGrid"), "UpdateStatusEffects", 1);
        if (sameCode(grid, 0x588, 0xe2d9166e, 0x488, 0x466c1d79)) hook(grid, (void *) my_Grid, &orig_Grid, "HUDStatusEffectGrid.UpdateStatusEffects");
    }
    if (wanted(kCountdown)) {
        void *box = codeOf(findClass("StatusEffectBox"), "Update", 0);
        gSystemSeconds = reinterpret_cast<decltype(gSystemSeconds)>(codeOf(findClass("CController"), "SystemcurrentTimeSeconds", 0));
        if (gSystemSeconds && sameCode(box, 0x4f0, 0x38322364, 0x444, 0x6bcb5d8f)) hook(box, (void *) my_Box, &orig_Box, "StatusEffectBox.Update");
    }
    if (wanted(kAnimation)) {
        void *anim = findClassIn("UnityEngine.AnimationModule.dll", ns, "Animation"), *state = findClassIn("UnityEngine.AnimationModule.dll", ns, "AnimationState");
        void *code = codeOf(model, "GetCurrentAnimationProgress", 0);
        gAnimationType = typeOf(anim);
        gObjectComponent = methodTaking(gE.kGameObject, "GetComponent", {"System.Type"});
        if (anim && state && gAnimationType && gObjectComponent && take(gAnimState, anim, "get_Item", 1) && take(gAnimTime, state, "get_normalizedTime", 0) && sameCode(code, 0x118, 0x1af0a13b, 0xd8, 0xce4c35cb)) hook(code, (void *) my_Progress, &orig_Progress, "CMD5_Model.GetCurrentAnimationProgress");
    }
    if (wanted(kAnimation)) {
        void *steps = codeOf(findClass("FootStepTracker"), "UpdateFootsteps", 0);
        if (sameCode(steps, 0x10c, 0xa02db338, 0x110, 0xf73a72b2)) hook(steps, (void *) my_Footsteps, &orig_Footsteps, "FootStepTracker.UpdateFootsteps");
    }
    if (wanted(kCompanions)) {
        void *ground = codeOf(findClass("FollowCompanionBehaviour"), "UpdateGroundOrientation", 1);
        if (sameCode(ground, 0x5c4, 0xe235dab5, 0x510, 0x1ab14485)) hook(ground, (void *) my_Ground, &orig_Ground, "UpdateGroundOrientation");
    }
    if (wanted(kLogs)) hook(codeOf(findClassIn(core, ns, "DebugLogHandler"), "Internal_Log", 4), (void *) my_Log, &orig_Log, "DebugLogHandler.Internal_Log");
    if (wanted(kLoadScreen)) {
        void *screen = findClass("ControllerLoadingScreen"), *step = nullptr, *it = nullptr, *gc = findClassIn("mscorlib.dll", "System", "GC");
        void *(*nested)(void *, void **) = nullptr;
        if (void *h = xdl_open("libil2cpp.so", XDL_DEFAULT)) load(h, "il2cpp_class_get_nested_types", nested);
        while (void *k = screen && nested ? nested(screen, &it) : nullptr) if (className(k).find("WaitAndDestroy") != std::string::npos) step = codeOf(k, "MoveNext", 0);
        gLs.unload = codeOf(findClassIn(core, ns, "Resources"), "UnloadUnusedAssets", 0);
        gLs.collections = reinterpret_cast<decltype(gLs.collections)>(codeOf(gc, "CollectionCount", 1));
        const bool ok = gLs.unload && gLs.collections && sameCode(step, 0x194, 0xdad429fe, 0x164, 0x6a49c170) && hook(codeOf(gc, "Collect", 0), (void *) my_Collect, &orig_Collect, "GC.Collect");
        if (ok) { gLs.to = (uintptr_t) step + AT(0x194, 0x164); gLs.count = gLs.collections(0, nullptr); gLs.from = (uintptr_t) step; }
    }
}

#else
void hookCpu() {}
void tickCpu() {}
bool secondUnloadComes(uintptr_t) { return false; }
#endif
