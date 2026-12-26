// Celtic Heroes 6.17: particles left out, by whose they are (show_particles_* in config.txt), decided where the game
// makes them, so nothing has to be looked for while playing. A spell or gear effect that is off gets an empty object in
// its place: nothing is loaded, made or moved for it. What is more than particles, and everything that is there already,
// is stopped, emptied and not drawn; the game never starts a particle system itself, so it stays that way. Turned on
// again, stopped effects go on and the game attaches the gear effects of a character once more.
// Costs nothing while everything is shown. Included by WorldFx.cpp after MergeFx.h.
#if defined(__arm__) || defined(__aarch64__)

// Systems hanging below one another are one effect for the engine: "play on awake" set on one is set on all of them. So
// it is read once, before the first part is switched off, and kept for all.
struct HiddenEffect { void *native, *top; bool awake; int parts; };  // the topmost system, top is a weak handle
struct HiddenPart { void *renderer, *system; int group; bool drawn, loops; HiddenEffect *effect; };  // the first two are weak handles
struct Bare { void *handle; int group; };
struct {
    bool ok = false, hide[kParticleGroups] = {};
    void *particle = nullptr, *trail = nullptr, *otherClass = nullptr, *myClass = nullptr, *componentClass = nullptr;
    void *rendererType = nullptr, *particleType = nullptr, *trailType = nullptr, *petType = nullptr, *systemType = nullptr, *destroyerType = nullptr;
    bool (*enabled)(void *, const void *) = nullptr;
    void (*enable)(void *, bool, const void *) = nullptr;
    void *(*objectOf)(void *, const void *) = nullptr;  // Component.gameObject
    void (*pause)(void *, bool, const void *) = nullptr;
    void (*clear)(void *, bool, const void *) = nullptr;
    void (*play)(void *, bool, const void *) = nullptr;
    void (*setAwake)(void *, bool, const void *) = nullptr;
    bool (*awake)(void *, const void *) = nullptr;
    bool (*loops)(void *, const void *) = nullptr;
    const void *find = nullptr, *name = nullptr, *layer = nullptr, *material = nullptr, *queue = nullptr, *component = nullptr;
    const void *objectCtor = nullptr, *attachGear = nullptr;
    size_t me = 0, others = 0, model = 0, root = 0, primary = 0, attached = 0, emitterObject = 0, mount = 0, mountModel = 0, saddle = 0;
    size_t data = 0, id = 0, creator = 0, creatorIsMob = 0, petModel = 0, petFlying = 0, wearer = 0, worn = 0;
    void *empty = nullptr;
    int gear = -1;                                   // whose gear effects are being attached
    bool leftOut = false, scan = false;
    std::unordered_map<void *, HiddenPart> off;      // the engine's renderer -> what was switched off
    std::unordered_map<void *, HiddenEffect *> effects;  // the engine's topmost system -> effects with parts in "off"
    std::unordered_map<void *, Bare> bare;           // CMD5_ModelController -> characters with gear effects left out
    std::unordered_map<void *, bool> cosmetic;       // CParticleTemplate -> nothing but particles
    std::unordered_map<void *, bool> glittering;     // what objects are copied from -> has particles
    std::vector<void *> fresh;                       // weak handles of new objects with particles
    size_t checked = 200;
} gHd;

void freePart(const HiddenPart &p) {
    gE.handleFree(p.renderer);
    if (p.system) gE.handleFree(p.system);
    HiddenEffect *e = p.effect;
    if (!e || --e->parts) return;
    auto it = gHd.effects.find(e->native);
    if (it != gHd.effects.end() && it->second == e) gHd.effects.erase(it);
    gE.handleFree(e->top);
    delete e;
}
void *partOf(void *object, void *type) {
    void *args[] = {type}, *c = type && living(object) ? invoke(gHd.component, object, args) : nullptr;
    return living(c) ? c : nullptr;
}
HiddenEffect *effectOf(void *system) {
    void *top = system, *t = gE.componentTransform(system, nullptr);
    while (living(t = gE.parentOf(t, nullptr))) {
        void *above = partOf(gHd.objectOf(t, nullptr), gHd.systemType);
        if (!above) break;
        top = above;
    }
    HiddenEffect *&e = gHd.effects[at<void *>(top, gE.cached)];
    if (!e || gE.handleTarget(e->top) != top)        // none yet, or the address was used again: its old parts free the old one
        e = new HiddenEffect{at<void *>(top, gE.cached), gE.weakHandle(top, false), gHd.awake(system, nullptr), 0};
    e->parts++;
    return e;
}
bool endsItself(void *transform) {  // it is removed once its particles are gone: must run to its end
    for (int i = 0; gHd.destroyerType && i < 16 && living(transform); i++, transform = gE.parentOf(transform, nullptr))
        if (partOf(gHd.objectOf(transform, nullptr), gHd.destroyerType)) return true;
    return false;
}
bool isOff(void *renderer) {
    auto it = gHd.off.find(at<void *>(renderer, gE.cached));
    return it != gHd.off.end() && gE.handleTarget(it->second.renderer) == renderer && !gHd.enabled(renderer, nullptr);
}
void hidePart(void *renderer, int group) {
    void *native = at<void *>(renderer, gE.cached);
    const bool drawn = gHd.enabled(renderer, nullptr);
    auto it = gHd.off.find(native);
    if (it != gHd.off.end()) {
        if (gE.handleTarget(it->second.renderer) == renderer) {
            it->second.group = group;
            if (drawn) gHd.enable(renderer, false, nullptr);
            return;
        }
        freePart(it->second);                        // the address was used again
        gHd.off.erase(it);
    }
    const bool particles = gA.object_get_class(renderer) == gHd.particle;
    if (!drawn && !particles) return;                // off by the game's own choice
    HiddenPart p = {gE.weakHandle(renderer, false), nullptr, group, drawn, false, nullptr};
    void *system = particles ? partOf(gHd.objectOf(renderer, nullptr), gHd.systemType) : nullptr;
    if (system && !endsItself(gE.componentTransform(renderer, nullptr))) {
        p.system = gE.weakHandle(system, false);
        p.effect = effectOf(system);
        p.loops = gHd.loops(system, nullptr);
        gHd.setAwake(system, false, nullptr);        // or it starts again when the game shows its object again
        gHd.pause(system, false, nullptr);
        gHd.clear(system, false, nullptr);
    }
    if (drawn) gHd.enable(renderer, false, nullptr);
    gHd.off[native] = p;
}
void showPart(const HiddenPart &p, bool fromStart) {
    void *renderer = gE.handleTarget(p.renderer), *system = p.system ? gE.handleTarget(p.system) : nullptr;
    if (living(renderer) && p.drawn) gHd.enable(renderer, true, nullptr);
    if (living(system)) {
        gHd.setAwake(system, p.effect->awake, nullptr);
        if (p.effect->awake && (p.loops || fromStart) && gE.activeInHierarchy(gHd.objectOf(system, nullptr), nullptr)) gHd.play(system, false, nullptr);
    }
    freePart(p);
}
bool isParticle(void *renderer) {
    void *k = gA.object_get_class(renderer);
    return k == gHd.particle || k == gHd.trail;
}
void *renderersOf(void *object) {
    bool inactive = true;
    void *args[] = {gHd.rendererType, &inactive};
    return living(object) ? invoke(gE.childComponents, object, args) : nullptr;
}
template<class Each> void eachOf(void *array, Each each) {
    for (uint32_t i = 0; array && i < at<uint32_t>(array, kArrLength); i++) {
        void *o = at<void *>(array, kArrData + i * sizeof(void *));
        if (living(o)) each(o);
    }
}
bool seeThrough(void *renderer) {
    void *m = invoke(gHd.material, renderer), *queue = living(m) ? invoke(gHd.queue, m) : nullptr;
    return queue && at<int32_t>(queue, kObjFirst) > 2500;
}
void hideEffect(void *object, int group) {  // an object that is an effect as a whole: its see-through meshes belong to it
    eachOf(renderersOf(object), [&](void *r) {
        if (isParticle(r) || (gHd.enabled(r, nullptr) && seeThrough(r))) hidePart(r, group);
    });
}
void showGroup(int group) {
    for (auto it = gHd.off.begin(); it != gHd.off.end();) {
        if (it->second.group != group) { ++it; continue; }
        showPart(it->second, false);
        it = gHd.off.erase(it);
    }
}
void showEffect(void *object) {
    eachOf(renderersOf(object), [&](void *r) {
        auto it = gHd.off.find(at<void *>(r, gE.cached));
        if (it == gHd.off.end()) return;
        if (gE.handleTarget(it->second.renderer) == r) showPart(it->second, true);
        else freePart(it->second);
        gHd.off.erase(it);
    });
}
int layerOf(void *object) {
    void *layer = living(object) ? invoke(gHd.layer, object) : nullptr;
    return layer ? at<int32_t>(layer, kObjFirst) : 5;
}
bool inMenu(void *object) { const int l = layerOf(object); return l == 5 || l == gRg.inspection; }
int ownerOf(void *character) {  // -1: neither you nor another player
    void *k = character ? gA.object_get_class(character) : nullptr;
    return k && k == gHd.otherClass ? kParticlesOthers : k && k == gHd.myClass ? kParticlesYou : -1;
}
int spellGroup(void *spell) {
    const int32_t from = at<int32_t>(spell, gHd.creator);
    if (from == -1) {
        const int owner = ownerOf(gSpellCaster);
        return owner == kParticlesYou ? kParticlesSpells : owner == kParticlesOthers ? kParticlesOtherSpells : kParticlesMobSpells;
    }
    if (at<uint8_t>(spell, gHd.creatorIsMob)) return kParticlesMobSpells;
    void *game = staticObj(fGInst), *me = game ? at<void *>(game, gHd.me) : nullptr, *data = me ? at<void *>(me, gHd.data) : nullptr;
    return data && from == at<int32_t>(data, gHd.id) ? kParticlesSpells : kParticlesOtherSpells;
}
void hideSpell(void *spell) {  // its objects in gSpellMade were just made or taken into use again, maybe from another caster
    if (!gHd.ok) return;
    const int group = spellGroup(spell);
    for (void *object : gSpellMade) {
        CloneInfo *c = cloneInfo(object);
        if (!c) continue;
        c->group = group;
        if (gHd.hide[group]) hideEffect(object, group);
        else if (c->reused && !gHd.off.empty()) showEffect(object);
    }
}
void *emptyObject() {
    void *o = gHd.empty ? gE.handleTarget(gHd.empty) : nullptr;
    if (living(o)) return o;
    if (gHd.empty) gE.handleFree(gHd.empty);
    o = gA.object_new(gE.kGameObject);
    gHd.empty = o ? gA.gchandle_new(o, false) : nullptr;
    if (o) invoke(gHd.objectCtor, o);
    return living(o) ? o : nullptr;
}
void *(*orig_SpellParticles)(void *, const void *) = nullptr;
void *my_SpellParticles(void *self, const void *method) {  // loads the effect if it is not there yet
    if (gSpell && gHd.ok && gHd.hide[spellGroup(gSpell)])
        if (void *o = emptyObject()) return o;
    return orig_SpellParticles(self, method);
}
void *nativeOf(void *o) { return living(o) ? at<void *>(o, gE.cached) : nullptr; }
CloneInfo *spellAround(void *transform) {
    for (int i = 0; i < 64 && living(transform); i++, transform = gE.parentOf(transform, nullptr)) {
        if (CloneInfo *c = cloneInfo(gHd.objectOf(transform, nullptr))) return c;
    }
    return nullptr;
}

// ---- gear effects: CMD5_ModelController.loadParticleAttachments attaches all of a character ----------------------
void hideCharacter(void *character) {
    const int owner = ownerOf(character);
    void *model = owner >= 0 ? at<void *>(character, gHd.model) : nullptr, *root = model ? at<void *>(model, gHd.root) : nullptr;
    if (!living(root)) return;
    if (gHd.hide[owner]) {
        List effects(at<void *>(model, gHd.attached));
        for (int i = 0; i < effects.size; i++)
            if (void *emitter = effects[i] ? at<void *>(effects[i], kObjFirst) : nullptr) hideEffect(at<void *>(emitter, gHd.emitterObject), owner);
    }
    void *top = nativeOf(gE.transformOf(root, nullptr)), *body = nativeOf(at<void *>(model, gHd.primary));
    std::vector<void *> company;                     // mount and pet
    auto add = [&](void *object) { if (living(object)) company.push_back(nativeOf(gE.transformOf(object, nullptr))); };
    void *mount = at<void *>(character, gHd.mount);
    if (living(mount)) { add(at<void *>(mount, gHd.mountModel)); add(at<void *>(mount, gHd.saddle)); }
    bool inactive = true;
    void *args[] = {gHd.petType, &inactive};
    eachOf(invoke(gE.childComponents, root, args), [&](void *pet) { add(at<void *>(pet, gHd.petModel)); add(at<void *>(pet, gHd.petFlying)); });
    eachOf(renderersOf(root), [&](void *r) {
        if (!isParticle(r) || isOff(r)) return;
        int group = owner;
        void *t = gE.componentTransform(r, nullptr);
        for (int i = 0; i < 64 && living(t); i++, t = gE.parentOf(t, nullptr)) {  // the rider's own things may hang below the mount
            void *n = nativeOf(t);
            if (n == body || n == top) break;
            if (cloneInfo(gHd.objectOf(t, nullptr))) return;  // a spell's
            if (std::find(company.begin(), company.end(), n) != company.end()) { group = kParticlesMounts; break; }
        }
        if (gHd.hide[group]) hidePart(r, group);
    });
}
bool leaveOut(void *tmpl) {  // CEmitterList.Append is about to copy this effect
    if (!gHd.ok || gHd.gear < 0 || !gHd.hide[gHd.gear]) return false;
    auto it = gHd.cosmetic.find(tmpl);
    if (it == gHd.cosmetic.end()) {
        void *object = at<void *>(tmpl, oTemplateObject);
        if (!living(object)) return false;
        static const char *known[] = {"Transform", "Animation", "MeshFilter", "MeshRenderer", "SkinnedMeshRenderer", "ParticleSystem",
                                      "ParticleSystemRenderer", "TrailRenderer", "VfxColorInitializer"};
        bool only = true;
        void *all = componentsOf(object);
        for (uint32_t i = 0; only && all && i < at<uint32_t>(all, kArrLength); i++) {
            void *c = at<void *>(all, kArrData + i * sizeof(void *));
            const char *name = c ? gA.class_get_name(gA.object_get_class(c)) : "missing script";
            only = std::any_of(std::begin(known), std::end(known), [&](const char *k) { return strcmp(k, name) == 0; });
        }
        eachOf(renderersOf(object), [&](void *r) { only = only && (isParticle(r) || seeThrough(r)); });
        it = gHd.cosmetic.emplace(tmpl, all && only).first;
    }
    gHd.leftOut |= it->second;
    return it->second;
}
void putEffect(void *tmpl, void *object) { setRef(tmpl, oTemplateObject, object); }
void (*orig_AttachGear)(void *, const void *) = nullptr;
void my_AttachGear(void *self, const void *method) {
    void *character = at<void *>(self, gHd.wearer), *model = at<void *>(self, gHd.worn);
    const int owner = character && model && at<void *>(character, gHd.model) == model ? ownerOf(character) : -1;  // not the ones in menus
    const int before = gHd.gear;
    gHd.gear = owner;
    gHd.leftOut = false;
    orig_AttachGear(self, method);
    gHd.gear = before;
    if (owner < 0) return;
    auto it = gHd.bare.find(self);
    if (it != gHd.bare.end()) { gE.handleFree(it->second.handle); gHd.bare.erase(it); }
    if (gHd.leftOut) gHd.bare[self] = {gE.weakHandle(self, false), owner};
    if (gHd.hide[owner] || gHd.hide[kParticlesMounts]) hideCharacter(character);
}
void attachAgain(int group) {
    std::vector<void *> all;
    for (auto it = gHd.bare.begin(); it != gHd.bare.end();) {
        if (it->second.group != group) { ++it; continue; }
        all.push_back(it->second.handle);
        it = gHd.bare.erase(it);
    }
    for (void *handle : all) {
        void *self = gE.handleTarget(handle), *character = self ? at<void *>(self, gHd.wearer) : nullptr, *model = self ? at<void *>(self, gHd.worn) : nullptr;
        if (character && model && at<void *>(character, gHd.model) == model && living(at<void *>(model, gHd.root))) invoke(gHd.attachGear, self);
        gE.handleFree(handle);
    }
}

// ---- mounts and pets: right after they were loaded ----------------------------------------------------------------
void hideCompany(void *object) {
    if (!gHd.hide[kParticlesMounts] || !living(object) || inMenu(object)) return;
    eachOf(renderersOf(object), [](void *r) { if (isParticle(r)) hidePart(r, kParticlesMounts); });
}
void (*orig_LoadMount)(void *, void *, const void *) = nullptr;
void my_LoadMount(void *self, void *name, const void *method) { orig_LoadMount(self, name, method); hideCompany(at<void *>(self, gHd.mountModel)); }
void (*orig_LoadSaddle)(void *, void *, const void *) = nullptr;
void my_LoadSaddle(void *self, void *name, const void *method) { orig_LoadSaddle(self, name, method); hideCompany(at<void *>(self, gHd.saddle)); }
void (*orig_LoadPet)(void *, const void *) = nullptr;
void my_LoadPet(void *self, const void *method) { orig_LoadPet(self, method); hideCompany(at<void *>(self, gHd.petModel)); }
void (*orig_PetFlies)(void *, const void *) = nullptr;
void my_PetFlies(void *self, const void *method) { orig_PetFlies(self, method); hideCompany(at<void *>(self, gHd.petFlying)); }

// ---- scenery and weather: once when a scene was loaded, then only objects made later -------------------------------
void hideScenery(void *r) {
    if (isOff(r)) return;
    void *t = gE.componentTransform(r, nullptr);
    if (CloneInfo *spell = spellAround(t)) {         // was there already when its spells were turned off
        if (gHd.hide[spell->group]) hidePart(r, spell->group);
        return;
    }
    if (!gHd.hide[kParticlesScenery] || inMenu(gHd.objectOf(r, nullptr))) return;
    for (int i = 0; i < 64; i++) {
        void *up = gE.parentOf(t, nullptr);
        if (!living(up)) break;
        t = up;
    }
    void *name = invoke(gHd.name, t);                // characters, things to pick up and the selection hang under this one
    if (name && monoString(name) != "GameController") hidePart(r, kParticlesScenery);
}
void hideAround() {
    bool inactive = true;                            // parts of a zone that are shown later
    for (void *type : {gHd.particleType, gHd.trailType}) {
        void *args[] = {type, &inactive};
        eachOf(invoke(gHd.find, nullptr, args), hideScenery);
    }
}
void newObject(void *from, void *made) {
    if (!living(from) || !living(made)) return;
    void *native = at<void *>(from, gE.cached), *object = gA.object_get_class(made) == gE.kGameObject ? made : nullptr;
    auto it = gHd.glittering.find(native);
    if (it != gHd.glittering.end() && !it->second) return;
    if (!object) {
        void *k = gA.object_get_class(made);         // a copied component brings its object along; other assets have none
        while (k && k != gHd.componentClass) k = gA.class_get_parent(k);
        object = k ? gHd.objectOf(made, nullptr) : nullptr;
    }
    if (it == gHd.glittering.end()) {
        bool any = false;
        eachOf(renderersOf(object), [&](void *r) { any = any || isParticle(r); });
        gHd.glittering[native] = any;
        if (!any) return;
    }
    gHd.fresh.push_back(gE.weakHandle(object, false));
}
void *(*orig_CloneUnder)(void *, void *, bool, const void *) = nullptr;
void *my_CloneUnder(void *from, void *parent, bool stays, const void *method) {
    void *made = orig_CloneUnder(from, parent, stays, method);
    if (gWatchNew) newObject(from, made);
    return made;
}
void *(*orig_CloneAt)(void *, V3, V4, const void *) = nullptr;
void *my_CloneAt(void *from, V3 where, V4 turn, const void *method) {
    void *made = orig_CloneAt(from, where, turn, method);
    if (gWatchNew) newObject(from, made);
    return made;
}
void *(*orig_CloneUnderAt)(void *, void *, V3, V4, const void *) = nullptr;
void *my_CloneUnderAt(void *from, void *parent, V3 where, V4 turn, const void *method) {
    void *made = orig_CloneUnderAt(from, parent, where, turn, method);
    if (gWatchNew) newObject(from, made);
    return made;
}
void (*orig_SceneLoaded)(uintptr_t, uintptr_t, uintptr_t, uintptr_t) = nullptr;
void my_SceneLoaded(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {  // scene, mode, method: passed through as they came
    gHd.scan = true;
    orig_SceneLoaded(a, b, c, d);
}

void tickHide() {  // game thread, every frame: only does something after a setting, a scene or a new object
    if (!gHd.ok) return;
    bool more = false, any = false;
    for (int g = 0; g < kParticleGroups; g++) {
        const bool hide = !config().showParticles[g].load(std::memory_order_relaxed), was = gHd.hide[g];
        any = any || hide;
        if (hide == was) continue;
        gHd.hide[g] = hide;
        more = more || hide;
        if (!hide) { showGroup(g); attachAgain(g); }
    }
    gWatchNew = gHd.hide[kParticlesScenery];
    if (!any) { gHd.scan = false; return; }
    if (!more && !gHd.scan && gHd.fresh.empty()) return;
    void *game = staticObj(fGInst), *me = game ? at<void *>(game, gHd.me) : nullptr;
    std::vector<void *> fresh;
    fresh.swap(gHd.fresh);
    if (!me) {                                       // not in the world yet: all at once later
        for (void *h : fresh) gE.handleFree(h);
        gHd.scan = true;
        return;
    }
    if (more) {
        hideCharacter(me);
        List others(at<void *>(game, gHd.others));
        for (int i = 0; i < others.size; i++) hideCharacter(others[i]);
    }
    if (more || gHd.scan) hideAround();
    else for (void *h : fresh) eachOf(renderersOf(gE.handleTarget(h)), [](void *r) { if (isParticle(r)) hideScenery(r); });
    for (void *h : fresh) gE.handleFree(h);
    if (gHd.scan) gHd.glittering.clear();
    if (gHd.scan || gHd.off.size() > gHd.checked) {  // forget what is gone
        for (auto it = gHd.off.begin(); it != gHd.off.end();) {
            if (living(gE.handleTarget(it->second.renderer))) { ++it; continue; }
            freePart(it->second);
            it = gHd.off.erase(it);
        }
        for (auto it = gHd.bare.begin(); it != gHd.bare.end();) {
            if (gE.handleTarget(it->second.handle)) { ++it; continue; }
            gE.handleFree(it->second.handle);
            it = gHd.bare.erase(it);
        }
        gHd.checked = gHd.off.size() * 2 + 200;
    }
    gHd.scan = false;
}

void hookHide() {
    if (!gE.ok) return;
    const char *core = "UnityEngine.CoreModule.dll", *ns = "UnityEngine", *ps = "UnityEngine.ParticleSystemModule.dll";
    void *renderer = findClassIn(core, ns, "Renderer"), *component = findClassIn(core, ns, "Component"), *object = findClassIn(core, ns, "Object");
    void *character = findClass("CCharacter"), *model = findClass("CMD5_Model"), *controller = findClass("CMD5_ModelController"), *mount = findClass("PlayerMount");
    void *pet = findClass("PlayerCompanion"), *spell = findClass("CBasicSpellEffect"), *data = findClass("CCharacterData"), *emitter = findClass("CEmitter");
    void *system = findClassIn(ps, ns, "ParticleSystem"), *destroyer = findClass("ParticleSystemAutoDestroy"), *file = findClass("ParticleFileConfig");
    gHd.particle = findClassIn(ps, ns, "ParticleSystemRenderer");
    gHd.trail = findClassIn(core, ns, "TrailRenderer");
    gHd.componentClass = component;
    gHd.otherClass = findClass("COtherPlayerCharacter");
    gHd.myClass = findClass("CPlayableCharacter");
    if (!renderer || !component || !object || !character || !model || !controller || !mount || !pet || !spell || !data || !emitter || !system || !file ||
        !gHd.particle || !gHd.trail || !gHd.otherClass || !gHd.myClass) return;
    gHd.rendererType = typeOf(renderer);
    gHd.particleType = typeOf(gHd.particle);
    gHd.trailType = typeOf(gHd.trail);
    gHd.petType = typeOf(pet);
    gHd.systemType = typeOf(system);
    gHd.destroyerType = destroyer ? typeOf(destroyer) : nullptr;
    gHd.find = methodTaking(object, "FindObjectsOfType", {"System.Type", "System.Boolean"});
    gHd.name = findMethod(object, "get_name", 0);
    gHd.layer = findMethod(gE.kGameObject, "get_layer", 0);
    gHd.component = methodTaking(gE.kGameObject, "GetComponent", {"System.Type"});
    gHd.objectCtor = findMethod(gE.kGameObject, ".ctor", 0);
    gHd.material = findMethod(renderer, "get_sharedMaterial", 0);
    gHd.queue = findMethod(gE.kMaterial, "get_renderQueue", 0);
    gHd.attachGear = findMethod(controller, "loadParticleAttachments", 0);
    auto holding = [](void *k, const char *field, const char *type) {  // 0 if it holds something else than expected
        void *f = findField(k, field);
        return f && typeName(gA.field_get_type(f)) == type ? instOff(k, field) : 0;
    };
    gHd.me = instOff(gKG, "m_thePlayer");
    gHd.others = instOff(gKG, "m_otherPlayers");
    gHd.model = holding(character, "m_modelBase", "CMD5_Model");
    gHd.mount = holding(character, "<playerMount>k__BackingField", "CelticHeroes.Mounts.PlayerMount");
    gHd.data = holding(character, "m_characterData", "CCharacterData");
    gHd.root = holding(model, "m_rootObject", "UnityEngine.GameObject");
    gHd.primary = holding(model, "m_primaryObjectTransform", "UnityEngine.Transform");
    gHd.attached = instOff(model, "m_ParticleAttachments");
    gHd.wearer = holding(controller, "m_character", "CCharacter");
    gHd.worn = holding(controller, "m_currentModel", "CMD5_Model");
    gHd.emitterObject = holding(emitter, "m_EmitterObject", "UnityEngine.GameObject");
    gHd.mountModel = holding(mount, "m_mountModel", "UnityEngine.GameObject");
    gHd.saddle = holding(mount, "m_saddleModel", "UnityEngine.GameObject");
    gHd.petModel = holding(pet, "companionModel", "UnityEngine.GameObject");
    gHd.petFlying = holding(pet, "ParticleFlying", "UnityEngine.GameObject");
    gHd.id = instOff(data, "m_ServerCharacter_id");
    gHd.creator = instOff(spell, "m_creatorID");
    gHd.creatorIsMob = instOff(spell, "m_creatorIsMob");
    const bool found = gHd.find && gHd.name && gHd.layer && gHd.component && gHd.objectCtor && gHd.material && gHd.queue && gHd.attachGear && gHd.me &&
                       gHd.others && gHd.model && gHd.mount && gHd.data && gHd.root && gHd.primary && gHd.attached && gHd.wearer && gHd.worn &&
                       gHd.emitterObject && gHd.mountModel && gHd.saddle && gHd.petModel && gHd.petFlying && gHd.id && gHd.creator && gHd.creatorIsMob &&
                       gA.object_new && take(gHd.enabled, renderer, "get_enabled", 0) && take(gHd.enable, renderer, "set_enabled", 1) &&
                       take(gHd.objectOf, component, "get_gameObject", 0) && take(gHd.pause, system, "Pause", 1) && take(gHd.clear, system, "Clear", 1) &&
                       take(gHd.play, system, "Play", 1) && take(gHd.setAwake, system, "set_playOnAwake", 1) &&
                       take(gHd.awake, system, "get_playOnAwake", 0) && take(gHd.loops, system, "get_loop", 0);
    auto hook = [](void *code, void *mine, void *orig, const char *what) { return code && hookFunction(code, mine, (void **) orig, what); };
    void *scenes = findClassIn(core, "UnityEngine.SceneManagement", "SceneManager");
    gHd.ok = found && hook(codeOf(gHd.attachGear), (void *) my_AttachGear, &orig_AttachGear, "CMD5_ModelController.loadParticleAttachments") &&
             hook(codeOf(file, "get_ParticlePrefab", 0), (void *) my_SpellParticles, &orig_SpellParticles, "ParticleFileConfig.get_ParticlePrefab") &&
             hook(codeOf(mount, "loadMount", 1), (void *) my_LoadMount, &orig_LoadMount, "PlayerMount.loadMount") &&
             hook(codeOf(mount, "loadSaddle", 1), (void *) my_LoadSaddle, &orig_LoadSaddle, "PlayerMount.loadSaddle") &&
             hook(codeOf(pet, "loadCompanion", 0), (void *) my_LoadPet, &orig_LoadPet, "PlayerCompanion.loadCompanion") &&
             hook(codeOf(pet, "CreateFlyingParticles", 0), (void *) my_PetFlies, &orig_PetFlies, "PlayerCompanion.CreateFlyingParticles") &&
             hook(codeOf(object, "Internal_CloneSingleWithParent", 3), (void *) my_CloneUnder, &orig_CloneUnder, "Object.Internal_CloneSingleWithParent") &&
             hook(codeOf(object, "Internal_InstantiateSingle", 3), (void *) my_CloneAt, &orig_CloneAt, "Object.Internal_InstantiateSingle") &&
             hook(codeOf(object, "Internal_InstantiateSingleWithParent", 4), (void *) my_CloneUnderAt, &orig_CloneUnderAt, "Object.Internal_InstantiateSingleWithParent") &&
             hook(codeOf(scenes, "Internal_SceneLoaded", 2), (void *) my_SceneLoaded, &orig_SceneLoaded, "SceneManager.Internal_SceneLoaded");
}

#else
void hookHide() {}
void tickHide() {}
#endif
