// Celtic Heroes 6.17, 32-bit: parts of one merged character that differ only in their textures are drawn as one part.
// Their textures are copied block by block (nothing is compressed again) next to each other into one page, with the
// eight pixels around each one that a repeating texture would show there, and the corners point to the new place.
// Decided for every piece from what it is, not from names: same shader (one of those below, which read all textures at
// the same place), same colour and all other settings, one size level, repeating, smooth, up to 512 pixels, corners
// inside the texture. Everything else stays a part of its own. Pages are shared by characters that wear the same.
// Included by MergeFx.h; "pages" in rewrites_off (config.txt) turns it off, also while playing.
// Whatever is left after that and has the very same material as another part is drawn together with it as it is: no
// texture is copied and no corner changed, so size, format, size levels and replaced textures don't matter, and it works
// without the pages. "direct" in rewrites_off turns this off.
constexpr int kGutter = 8, kMostPixels = 512;
constexpr size_t kMostPageBytes = 24u << 20;
struct PageShader { const char *name; const char *slots[3]; int n; };
constexpr PageShader kPageShaders[] = {
    {"Custom/Diffuse Decal Colour 1 Mask Detail", {"_MainTex", "_Detail", "_DetailMask"}, 3},
    {"Custom/Transparent/Cutout/Diffuse Masked", {"_MainTex", "_Mask"}, 2},
    {"Custom/Cutout With Blend", {"_MainTex"}, 1},
    {"Legacy Shaders/Diffuse", {"_MainTex"}, 1},
    {"Legacy Shaders/Transparent/Cutout/Diffuse", {"_MainTex"}, 1}};
struct {
    const void *texture = nullptr, *setTexture = nullptr, *place = nullptr, *number = nullptr, *wide = nullptr, *high = nullptr, *levels = nullptr, *format = nullptr;
    const void *wrap = nullptr, *filter = nullptr, *aniso = nullptr, *setAniso = nullptr, *make = nullptr, *apply = nullptr, *copy = nullptr, *support = nullptr;
    const void *uv = nullptr, *setUv = nullptr, *indices = nullptr, *setIndices = nullptr, *setSubs = nullptr;
    void *k2D = nullptr, *kInt = nullptr;
    int ids[5][3] = {};
    bool ok = false, asked = false;
    bool direct = false;  // the triangles can be read and written: all that drawing together needs
} gPg;
struct Look {
    const PageShader *shader = nullptr;
    void *material = nullptr, *textures[3] = {};
    int w = 0, h = 0, ratio[3] = {}, format[3] = {}, aniso = 1;
    std::string same, cell;  // same: what has to be equal; cell: which textures
};
struct Page {
    void *handle, *material;
    int users, w, h;
    size_t bytes;
    std::vector<std::pair<int, int>> at;  // where each cell's texture starts
};
std::map<std::string, Page *> gPages;
size_t gPageBytes = 0;

// A replaced texture has another size and format than the engine believes: copied by the engine's numbers it's garbage.
bool pagesWanted() { return gPg.ok && !config().pagesOff.load(std::memory_order_relaxed) && !texturesReplaced(); }
bool directWanted() { return gPg.direct && !config().directOff.load(std::memory_order_relaxed); }
int joinMode() { return (pagesWanted() ? 1 : 0) | (directWanted() ? 2 : 0); }
// Parts that are still alone and share a material, in their old order. ids: the engine's material of each part.
std::vector<std::vector<int>> sameMaterial(const std::vector<void *> &ids, const std::vector<uint8_t> &taken) {
    std::vector<std::vector<int>> groups;
    std::vector<uint8_t> done(taken);
    for (size_t i = 0; i < ids.size(); i++) {
        if (done[i] || !ids[i]) continue;
        std::vector<int> group;
        for (size_t k = i; k < ids.size(); k++) if (!done[k] && ids[k] == ids[i]) { group.push_back((int) k); done[k] = 1; }
        if (group.size() > 1) groups.push_back(group);
    }
    return groups;
}
void dropPage(Page *p) {
    if (!p || --p->users > 0) return;
    for (auto it = gPages.begin(); it != gPages.end(); ++it) if (it->second == p) { gPages.erase(it); break; }
    void *all = gE.handleTarget(p->handle);
    for (uint32_t i = 0; all && i < 4; i++) {  // the page's own textures and material come first
        void *o = at<void *>(all, kArrData + i * sizeof(void *));
        if (living(o)) gE.destroy(o, nullptr);
    }
    gE.handleFree(p->handle);
    gPageBytes -= p->bytes;
    delete p;
}
bool lookOf(void *material, Look &l, void *hold, int first) {  // hold: an array the clean-up of memory knows about
    void *shader = invoke(gRg.shader, material);
    if (!living(shader)) return false;
    const std::string name = monoString(invoke(gRg.name, shader));
    int kind = 0;
    while (kind < 5 && name != kPageShaders[kind].name) kind++;
    if (kind == 5) return false;
    l.shader = &kPageShaders[kind];
    l.material = material;
    char text[96];
    for (int s = 0; s < l.shader->n; s++) {
        int id = gPg.ids[kind][s];
        void *args[] = {&id}, *t = invoke(gPg.texture, material, args), *st = invoke(gPg.place, material, args);
        if (!living(t) || !st || gA.object_get_class(t) != gPg.k2D) return false;
        const V4 where = at<V4>(st, kObjFirst);
        const int w = valueOf<int32_t>(gPg.wide, t, 0), h = valueOf<int32_t>(gPg.high, t, 0);
        if (s == 0) { l.w = w; l.h = h; l.aniso = valueOf<int32_t>(gPg.aniso, t, 1); }
        l.textures[s] = t;
        setRef(hold, kArrData + (first + s) * sizeof(void *), t);
        l.format[s] = valueOf<int32_t>(gPg.format, t, 0);
        l.ratio[s] = w > 0 ? l.w / w : 0;
        const bool fits = where.x == 1 && where.y == 1 && where.z == 0 && where.w == 0 && valueOf<int32_t>(gPg.levels, t, 0) == 1 && valueOf<int32_t>(gPg.wrap, t, -1) == 0 &&
                          valueOf<int32_t>(gPg.filter, t, -1) == 1 && valueOf<int32_t>(gPg.aniso, t, -1) == l.aniso && (l.format[s] == 34 || l.format[s] == 47) &&  // ETC, 4x4 blocks
                          l.w >= 32 && l.h >= 32 && l.w <= kMostPixels && l.h <= kMostPixels && l.w % 16 == 0 && l.h % 16 == 0 &&
                          (l.ratio[s] == 1 || l.ratio[s] == 2) && w * l.ratio[s] == l.w && h * l.ratio[s] == l.h;
        if (!fits) return false;
        snprintf(text, sizeof text, "%d:%d,", l.ratio[s], l.format[s]);
        l.same += text;
        snprintf(text, sizeof text, "%d,", valueOf<int32_t>(gMg.id, t, 0));
        l.cell += text;
    }
    // everything else about the material: the engine's own check sum of a copy without the textures
    void *plain = gA.object_new(gE.kMaterial), *args[] = {material};
    invoke(gCopyMaterial, plain, args);
    if (!living(plain)) return false;
    for (int s = 0; s < l.shader->n; s++) {
        int id = gPg.ids[kind][s];
        void *none[] = {&id, nullptr};
        invoke(gPg.setTexture, plain, none);
    }
    snprintf(text, sizeof text, "%d|%08x|%d|%d", kind, (unsigned) gMaterialCrc(at<void *>(plain, gE.cached)), valueOf<int32_t>(gRg.queue, material, 0), l.aniso);
    gE.destroy(plain, nullptr);
    l.same += text;
    return true;
}
bool gCopyFailed = false;
void copyPart(void *from, int fx, int fy, int w, int h, void *to, int tx, int ty) {
    int zero = 0;
    void *args[] = {from, &zero, &zero, &fx, &fy, &w, &h, to, &zero, &zero, &tx, &ty};
    static void *(*run)(const void *, void *, void **, void **) = nullptr;
    if (!run) if (void *h = xdl_open("libil2cpp.so", XDL_DEFAULT)) load(h, "il2cpp_runtime_invoke", run);
    void *thrown = nullptr;
    if (run) run(gPg.copy, nullptr, args, &thrown);
    if (!run || thrown) gCopyFailed = true;
}
// The cells, biggest first, next to each other in rows; the width that needs the least room.
bool layOut(const std::vector<const Look *> &cells, int &bestW, int &bestH, std::vector<std::pair<int, int>> &best) {
    long least = LONG_MAX;
    int widest = 0;
    for (const Look *l : cells) widest = std::max(widest, l->w + 2 * kGutter);
    for (int width = widest; width <= 2048; width += 16) {
        int x = 0, y = 0, row = 0, used = 0;
        std::vector<std::pair<int, int>> at;
        for (const Look *l : cells) {
            const int w = l->w + 2 * kGutter, h = l->h + 2 * kGutter;
            if (x + w > width) { x = 0; y += row; row = 0; }
            at.push_back({x + kGutter, y + kGutter});
            x += w;
            used = std::max(used, x);
            row = std::max(row, h);
        }
        const int height = y + row;
        const long room = (long) used * height;
        if (height <= 2048 && (room < least || (room == least && std::max(used, height) < std::max(bestW, bestH)))) {
            least = room;
            bestW = used;
            bestH = height;
            best = at;
        }
        if (y == 0) break;  // all in one row
    }
    return least != LONG_MAX;
}
Page *pageOf(const std::vector<const Look *> &cells) {
    const Look &first = *cells[0];
    std::string key = first.same;
    for (const Look *l : cells) key += "/" + l->cell;
    auto it = gPages.find(key);
    if (it != gPages.end()) {
        void *all = gE.handleTarget(it->second->handle);
        if (all && living(at<void *>(all, kArrData + 3 * sizeof(void *)))) { it->second->users++; return it->second; }
        return nullptr;
    }
    auto *p = new Page{nullptr, nullptr, 1, 0, 0, 0, {}};
    size_t bytes = 0;
    const int slots = first.shader->n;
    if (layOut(cells, p->w, p->h, p->at))
        for (int s = 0; s < slots; s++) bytes += (size_t) (p->w / first.ratio[s]) * (p->h / first.ratio[s]) / (first.format[s] == 34 ? 2 : 1);
    if (!bytes || gPageBytes + bytes > kMostPageBytes) { delete p; return nullptr; }
    void *hold = gE.arrayNew(gMg.kObject, 4 + cells.size() * slots);
    p->handle = hold ? gA.gchandle_new(hold, false) : nullptr;
    if (!p->handle) { delete p; return nullptr; }
    p->bytes = bytes;
    gPageBytes += bytes;
    size_t held = 4;
    for (const Look *l : cells) for (int s = 0; s < slots; s++) setRef(hold, kArrData + held++ * sizeof(void *), l->textures[s]);
    void *material = gA.object_new(gE.kMaterial), *source[] = {first.material};
    setRef(hold, kArrData + 3 * sizeof(void *), material);
    invoke(gCopyMaterial, material, source);
    bool good = living(material);
    for (int s = 0; good && s < slots; s++) {
        const int r = first.ratio[s], g = kGutter / r;
        int w = p->w / r, h = p->h / r, format = first.format[s], aniso = first.aniso;
        uint8_t no = 0, yes = 1;
        void *t = gA.object_new(gPg.k2D), *args[] = {&w, &h, &format, &no}, *done[] = {&no, &yes};
        setRef(hold, kArrData + s * sizeof(void *), t);
        invoke(gPg.make, t, args);
        good = living(t) && valueOf<int32_t>(gPg.wide, t, 0) == w && valueOf<int32_t>(gPg.high, t, 0) == h && valueOf<int32_t>(gPg.format, t, 0) == format;
        if (!good) break;
        setOn(gPg.setAniso, t, &aniso);
        invoke(gPg.apply, t, done);  // the memory copy goes; before anything is copied in
        for (size_t i = 0; i < cells.size(); i++) {
            void *from = cells[i]->textures[s];
            const int cw = cells[i]->w / r, ch = cells[i]->h / r, x = p->at[i].first / r, y = p->at[i].second / r;
            copyPart(from, 0, 0, cw, ch, t, x, y);
            copyPart(from, cw - g, 0, g, ch, t, x - g, y);  // around it: what repeating shows there
            copyPart(from, 0, 0, g, ch, t, x + cw, y);
            copyPart(from, 0, ch - g, cw, g, t, x, y - g);
            copyPart(from, 0, 0, cw, g, t, x, y + ch);
            copyPart(from, cw - g, ch - g, g, g, t, x - g, y - g);
            copyPart(from, 0, ch - g, g, g, t, x + cw, y - g);
            copyPart(from, cw - g, 0, g, g, t, x - g, y + ch);
            copyPart(from, 0, 0, g, g, t, x + cw, y + ch);
        }
        int id = gPg.ids[first.shader - kPageShaders][s];
        void *set[] = {&id, t};
        invoke(gPg.setTexture, material, set);
        void *ask[] = {&id};
        good = !gCopyFailed && invoke(gPg.texture, material, ask) == t;
    }
    p->material = material;
    if (!good) {
        gPg.ok = false;
        dropPage(p);
        return nullptr;
    }
    gPages[key] = p;
    return p;
}

struct Joined { std::vector<Page *> pages; std::vector<void *> materials; std::vector<int> packed, direct; };  // materials: one for each part that is drawn; direct: parts that share their own
// mesh: the merged one, a part for each piece. In steps: every look, every page and the new triangles are one each.
struct JoinJob {
    enum Result { kMore, kJoined, kLeft };  // left: the mesh is as it was
    struct V2 { float x, y; };
    struct Move { int part; float ax, ay, bx, by; };
    void *mesh = nullptr, *textures = nullptr, *handle = nullptr, *uv = nullptr;
    std::vector<void *> materials;
    std::vector<std::pair<int, int>> corners;
    std::vector<Look> looks;
    std::vector<uint32_t> crcs;
    std::map<std::string, std::vector<int>> groups;
    std::vector<std::vector<int>> draws;
    std::vector<uint8_t> taken;
    std::vector<Move> moves;
    int n = 0, looked = 0;
    Joined out;

    int leave() {
        for (Page *p : out.pages) dropPage(p);
        out = {};
        if (handle) gE.handleFree(handle);
        handle = nullptr;
        return kLeft;
    }
    bool begin(void *itsMesh, const std::vector<void *> &itsMaterials, const std::vector<std::pair<int, int>> &itsCorners, int all) {
        if (pagesWanted() && !gPg.asked) {
            gPg.asked = true;
            void *b = invoke(gPg.support, nullptr);
            if (!b || !(at<int32_t>(b, kObjFirst) & 1)) gPg.ok = false;
        }
        const bool pages = pagesWanted();
        if (!pages && !directWanted()) return false;
        mesh = itsMesh;
        materials = itsMaterials;  // held by the caller, as the mesh
        corners = itsCorners;
        n = (int) materials.size();
        if (pages) {
            uv = invoke(gPg.uv, mesh);
            if (!uv || at<int32_t>(uv, kArrLength) != all) return false;
        } else looked = n;
        textures = gE.arrayNew(gMg.kObject, n * 3 + 1);
        handle = textures ? gA.gchandle_new(textures, false) : nullptr;
        if (!handle) return false;
        if (uv) setRef(textures, kArrData + n * 3 * sizeof(void *), uv);
        looks.resize((size_t) n);
        crcs.assign((size_t) n, 0);
        taken.assign((size_t) n, 0);
        return true;
    }
    int step() {
        return looked < n ? look(looked++) : !groups.empty() ? page() : triangles();
    }
    int look(int i) {
        if (!living(materials[i])) return leave();
        Look &l = looks[i];
        crcs[i] = (uint32_t) gMaterialCrc(at<void *>(materials[i], gE.cached));
        if (lookOf(materials[i], l, textures, i * 3)) {
            const V2 *place = &at<V2>(uv, kArrData);
            const float x = 7.0f / l.w, y = 7.0f / l.h;  // the smaller textures have half of it: 3.5 of 4 pixels
            bool inside = true;
            for (int v = corners[i].first; inside && v < corners[i].first + corners[i].second; v++)
                inside = place[v].x >= -x && place[v].x <= 1 + x && place[v].y >= -y && place[v].y <= 1 + y;
            if (inside) groups[l.same].push_back(i);
        }
        if (looked == n) for (auto it = groups.begin(); it != groups.end();) it = it->second.size() < 2 ? groups.erase(it) : std::next(it);
        return kMore;
    }
    int page() {
        const std::vector<int> parts = groups.begin()->second;
        groups.erase(groups.begin());
        std::vector<const Look *> cells;
        for (int i : parts) {
            for (int s = 0; s < looks[i].shader->n; s++) if (!living(looks[i].textures[s]) || !living(materials[i])) return leave();
            if (std::none_of(cells.begin(), cells.end(), [&](const Look *c) { return c->cell == looks[i].cell; })) cells.push_back(&looks[i]);
        }
        std::sort(cells.begin(), cells.end(), [](const Look *a, const Look *b) { return a->h != b->h ? a->h > b->h : a->w != b->w ? a->w > b->w : a->cell < b->cell; });
        Page *p = nullptr;
        if (cells.size() > 1) {  // with the same textures they only have to be drawn together
            p = pageOf(cells);
            if (!p) return kMore;
            out.pages.push_back(p);
            for (int i : parts) {
                size_t c = 0;
                while (cells[c]->cell != looks[i].cell) c++;
                moves.push_back({i, (float) looks[i].w / p->w, (float) looks[i].h / p->h, (float) p->at[c].first / p->w, (float) p->at[c].second / p->h});
            }
        }
        for (int i : parts) { taken[i] = 1; out.packed.push_back(i); }
        draws.push_back(parts);
        out.materials.push_back(p ? p->material : materials[parts[0]]);
        return kMore;
    }
    void together() {
        std::vector<void *> ids;
        for (void *m : materials) ids.push_back(living(m) ? at<void *>(m, gE.cached) : nullptr);
        for (const std::vector<int> &parts : sameMaterial(ids, taken)) {
            for (int i : parts) { taken[i] = 1; out.direct.push_back(i); }
            draws.push_back(parts);
            out.materials.push_back(materials[parts[0]]);
        }
    }
    int triangles() {
        if (directWanted()) together();
        if (draws.empty()) return leave();
        for (int i = 0; i < n; i++) if (!taken[i]) { draws.push_back({i}); out.materials.push_back(materials[i]); }
        // the triangles: read them all before the first change
        std::vector<void *> lists;
        void *hold = gE.arrayNew(gMg.kObject, n + draws.size()), *lock = hold ? gA.gchandle_new(hold, false) : nullptr;
        if (!lock) return leave();
        for (int i = 0; i < n; i++) {
            uint8_t yes = 1;
            void *args[] = {&i, &yes}, *a = invoke(gPg.indices, mesh, args);
            const int count = a ? at<int32_t>(a, kArrLength) : 0;
            bool good = count > 0 && count % 3 == 0;
            for (int k = 0; good && k < count; k++) {
                const int v = at<int32_t>(a, kArrData + k * 4);
                good = v >= corners[i].first && v < corners[i].first + corners[i].second;
            }
            if (!good) {  // nothing was changed yet: only this character stays as it is
                gE.handleFree(lock);
                return leave();
            }
            setRef(hold, kArrData + i * sizeof(void *), a);
            lists.push_back(a);
        }
        std::vector<void *> joined;
        for (size_t d = 0; d < draws.size(); d++) {
            int count = 0;
            for (int i : draws[d]) count += at<int32_t>(lists[i], kArrLength);
            void *a = gE.arrayNew(gPg.kInt, count);
            if (!a) { gE.handleFree(lock); return leave(); }
            setRef(hold, kArrData + (n + d) * sizeof(void *), a);
            int to = 0;
            for (int i : draws[d]) {
                const int some = at<int32_t>(lists[i], kArrLength);
                memcpy(&at<int32_t>(a, kArrData + to * 4), &at<int32_t>(lists[i], kArrData), some * 4);
                to += some;
            }
            joined.push_back(a);
        }
        V2 *place = uv ? &at<V2>(uv, kArrData) : nullptr;
        for (const Move &m : moves) for (int v = corners[m.part].first; v < corners[m.part].first + corners[m.part].second; v++)
            place[v] = {place[v].x * m.ax + m.bx, place[v].y * m.ay + m.by};
        if (!moves.empty()) setOn(gPg.setUv, mesh, uv);
        int count = (int) draws.size();
        setOn(gPg.setSubs, mesh, &count);
        for (int d = 0; d < count; d++) {
            int triangles = 0;
            uint8_t yes = 1;
            void *args[] = {joined[d], &triangles, &d, &yes};
            invoke(gPg.setIndices, mesh, args);
        }
        gE.handleFree(lock);
        gE.handleFree(handle);
        handle = nullptr;
        return kJoined;
    }
};

void hookPages() {
    const char *core = "UnityEngine.CoreModule.dll", *ns = "UnityEngine";
    void *material = gE.kMaterial, *shader = findClassIn(core, ns, "Shader"), *texture = findClassIn(core, ns, "Texture"), *graphics = findClassIn(core, ns, "Graphics");
    void *system = findClassIn(core, ns, "SystemInfo");
    gPg.kInt = findClassIn("mscorlib.dll", "System", "Int32");
    gPg.indices = methodTaking(gMg.kMesh, "GetIndices", {"System.Int32", "System.Boolean"});
    gPg.setIndices = methodTaking(gMg.kMesh, "SetIndices", {"System.Int32[]", "UnityEngine.MeshTopology", "System.Int32", "System.Boolean"});
    gPg.setSubs = findMethod(gMg.kMesh, "set_subMeshCount", 1);
    gPg.direct = gPg.kInt && gPg.indices && gPg.setIndices && gPg.setSubs;
    gPg.k2D = findClassIn(core, ns, "Texture2D");
    bool ok = gPg.direct && material && shader && texture && graphics && system && gPg.k2D && gMaterialCrc && gCopyMaterial;
    auto need = [&](const void *&m, const void *found, const char *name) {
        m = found;
        if (ok && !m) { ok = false; }
    };
    auto plain = [&](const void *&m, void *k, const char *name, int params) { need(m, ok ? findMethod(k, name, params) : nullptr, name); };
    plain(gPg.texture, material, "GetTextureImpl", 1); plain(gPg.setTexture, material, "SetTextureImpl", 2); plain(gPg.place, material, "GetTextureScaleAndOffsetImpl", 1);
    plain(gPg.number, shader, "PropertyToID", 1); plain(gPg.wide, texture, "get_width", 0); plain(gPg.high, texture, "get_height", 0); plain(gPg.levels, texture, "get_mipmapCount", 0);
    plain(gPg.format, gPg.k2D, "get_format", 0); plain(gPg.wrap, texture, "get_wrapMode", 0); plain(gPg.filter, texture, "get_filterMode", 0);
    plain(gPg.aniso, texture, "get_anisoLevel", 0); plain(gPg.setAniso, texture, "set_anisoLevel", 1); plain(gPg.support, system, "get_copyTextureSupport", 0);
    plain(gPg.uv, gMg.kMesh, "get_uv", 0); plain(gPg.setUv, gMg.kMesh, "set_uv", 1);
    plain(gPg.apply, gPg.k2D, "Apply", 2);
    const char *i = "System.Int32", *b = "System.Boolean";
    need(gPg.make, ok ? methodTaking(gPg.k2D, ".ctor", {i, i, "UnityEngine.TextureFormat", b}) : nullptr, "Texture2D");
    need(gPg.copy, ok ? methodTaking(graphics, "CopyTexture", {"UnityEngine.Texture", i, i, i, i, i, i, "UnityEngine.Texture", i, i, i, i}) : nullptr, "CopyTexture");
    void *(*text)(const char *) = nullptr;
    if (void *h = xdl_open("libil2cpp.so", XDL_DEFAULT)) load(h, "il2cpp_string_new", text);
    ok = ok && text;
    for (int k = 0; ok && k < 5; k++) for (int s = 0; ok && s < kPageShaders[k].n; s++) {
        void *args[] = {text(kPageShaders[k].slots[s])}, *id = invoke(gPg.number, nullptr, args);
        gPg.ids[k][s] = id ? at<int32_t>(id, kObjFirst) : 0;
        ok = gPg.ids[k][s] != 0;
    }
    gPg.ok = ok;
}
