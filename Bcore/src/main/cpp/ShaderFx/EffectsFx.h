// Celtic Heroes 6.17 loads every character effect it knows (some 5,700 particle systems with their meshes and
// textures) while it starts and keeps them all. Only CEmitterList.Append, which attaches an effect to a character,
// ever uses one. On devices with little memory the bulk load is left out and an effect is loaded the first time it is
// attached, the way the game already loads its spell effects. Included by WorldFx.cpp.

const void *gLoadEffect = nullptr, *gEffectLoaded = nullptr;
bool gEffectsLater = false;      // the bulk load is left out
bool leaveOut(void *tmpl);       // HideFx.h: only particles, and those are off for this character
void *emptyObject();
void putEffect(void *tmpl, void *object);
size_t oPartEffect = 0, oEffectTemplate = 0, oTemplateObject = 0, oTemplateFile = 0;

void (*orig_LoadEffectLater)(void *, void *, const void *) = nullptr;
void my_LoadEffectLater(void *, void *, const void *) {  // only CParticleTemplate's constructor calls this one
}

void *(*orig_AppendEffect)(void *, void *, void *, double, float, float, int, const void *) = nullptr;
void *my_AppendEffect(void *self, void *parent, void *part, double time, float scale, float range, int gender, const void *method) {
    void *effect = part ? at<void *>(part, oPartEffect) : nullptr;
    void *tmpl = effect ? at<void *>(effect, oEffectTemplate) : nullptr;
    bool out = tmpl && leaveOut(tmpl);
    if (gEffectsLater && tmpl && !out && !at<void *>(tmpl, oTemplateObject) && at<void *>(tmpl, oTemplateFile)) {
        void *file[] = {at<void *>(tmpl, oTemplateFile)};
        void *loaded[] = {invoke(gLoadEffect, nullptr, file)};
        invoke(gEffectLoaded, tmpl, loaded);  // stores it; takes the game's stand-in effect if there is none
    }
    if (tmpl && !out) out = leaveOut(tmpl);      // known now
    void *was = tmpl ? at<void *>(tmpl, oTemplateObject) : nullptr, *empty = out ? emptyObject() : nullptr;
    if (empty) putEffect(tmpl, empty);
    void *made = orig_AppendEffect(self, parent, part, time, scale, range, gender, method);
    if (empty) putEffect(tmpl, was);
    return made;
}

void hookEffects() {
    auto codeOf = [](const void *m) { return m ? *reinterpret_cast<void *const *>(m) : nullptr; };
    void *locator = findClass("ResourceLocator"), *list = findClass("CEmitterList"), *tmpl = findClass("CParticleTemplate");
    void *part = findClass("CModelIDParticleComponent"), *effect = findClass("CParticleFileConfig"), *base = findClass("CBaseResource");
    if (locator && list && tmpl && part && effect && base) {
        gLoadEffect = findMethod(locator, "LoadCharacterParticlesObject", 1);
        gEffectLoaded = findMethod(tmpl, "OnParticleLoaded", 1);
        oPartEffect = instOff(part, "m_particleEffect");
        oEffectTemplate = instOff(effect, "m_particleTemplate");
        oTemplateObject = instOff(tmpl, "m_objectTemplate");
        oTemplateFile = instOff(base, "m_ResourceFilename");
    }
    void *later = locator ? codeOf(findMethod(locator, "LoadCharacterParticlesObject", 2)) : nullptr;
    void *append = list ? codeOf(findMethod(list, "Append", 6)) : nullptr;
    // The attaching side first: without it the bulk load has to stay.
    if (gLoadEffect && gEffectLoaded && oPartEffect && oEffectTemplate && oTemplateObject && oTemplateFile && later && append &&
        hookFunction(append, (void *) my_AppendEffect, (void **) &orig_AppendEffect, "CEmitterList.Append") && lowMemoryDevice())
        gEffectsLater = hookFunction(later, (void *) my_LoadEffectLater, (void **) &orig_LoadEffectLater, "LoadCharacterParticlesObject");
}
