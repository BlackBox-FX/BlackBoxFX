// Celtic Heroes 6.17 (Unity 6000.3.27f2, 32-bit): the scenery's combined pieces are drawn with one call instead of many.
// The castle lies in shared buffers, and the engine already sorts out which visible pieces follow each other with the same
// look. It then calls the driver once for each piece (787 scenery draws in one view, 399 of them right after one with the
// same shader, textures and buffers). Here such a group's triangle lists are copied behind each other, in the same order,
// and drawn with one call: the same triangles, in the same order, from the same corners.
// Groups seen before are used again. Only lists the game made once and never writes to (GL_STATIC_DRAW); when one is
// written or deleted, the copy goes. Now and then a copy is compared with the real one; a difference turns this off.
// Only this exact engine build; "joined" in rewrites_off (config.txt) turns it off, also while playing.
// Included by RenderHooks.cpp inside its anonymous namespace. Drawing thread only.
#if defined(__arm__) || defined(__aarch64__)

constexpr int kJoined = INT32_MIN;  // the last bit
struct Piece { int32_t shape; uint32_t first; int32_t count, base, firstCorner, corners, copies, x; };  // the engine's
static_assert(sizeof(Piece) == 32, "Piece");
constexpr uint32_t kRing = 2u << 20, kPart = kRing / 4, kPerFrame = 256u << 10;
struct ListCopy { std::vector<uint8_t> bytes; int uses = 0, written = 0; bool never = false; };
struct JoinedGroup { uint32_t at, count, low, high, part; };
struct {
    bool ready = false, broken = false;
    const Piece *pieces = nullptr;  // the group being drawn
    int count = 0;
    bool done = false;
    GLuint buffer = 0;
    uint32_t at = 0, thisFrame = 0;
    std::unordered_map<GLuint, ListCopy> lists;
    std::unordered_map<uint64_t, JoinedGroup> groups;
    size_t copied = 0;
    int turn = 0;
    GLuint list = 0;  // the group's triangle list
} gJoin;

bool joinWanted() {
    const int off = config().rewritesOff.load(std::memory_order_relaxed);
    return gJoin.ready && !gJoin.broken && off != -1 && !(off & kJoined);
}
void forgetList(GLuint id) {
    auto it = gJoin.lists.find(id);
    if (it == gJoin.lists.end()) return;
    gJoin.copied -= it->second.bytes.size();
    std::vector<uint8_t>().swap(it->second.bytes);
    it->second.uses = 0;
    if (++it->second.written >= 3) it->second.never = true;
    gJoin.groups.clear();  // rare: only while things load
}
void noteWrite(GLenum target) {  // before the game writes to a buffer
    if (gJoin.lists.empty() || !isUnityThread()) return;
    GLenum name;
    switch (target) {
        case GL_ELEMENT_ARRAY_BUFFER: name = GL_ELEMENT_ARRAY_BUFFER_BINDING; break;
        case GL_ARRAY_BUFFER: name = GL_ARRAY_BUFFER_BINDING; break;
        case GL_COPY_WRITE_BUFFER: name = GL_COPY_WRITE_BUFFER_BINDING; break;
        case GL_COPY_READ_BUFFER: name = GL_COPY_READ_BUFFER_BINDING; break;
        case GL_PIXEL_PACK_BUFFER: name = GL_PIXEL_PACK_BUFFER_BINDING; break;
        case GL_UNIFORM_BUFFER: return;
        default: for (auto &l : gJoin.lists) if (!l.second.bytes.empty()) { gJoin.lists.clear(); gJoin.groups.clear(); gJoin.copied = 0; return; } return;
    }
    // Asking the driver can mean waiting for it (0.3 ms each time in BlueStacks): only when it isn't known here.
    const int64_t known = target == GL_ARRAY_BUFFER ? tBoundBuffers[0] : target == GL_COPY_WRITE_BUFFER ? tBoundBuffers[1] : -1;
    GLint id = (GLint) known;
    if (known < 0) glGetIntegerv(name, &id);
    if (id) forgetList((GLuint) id);
}
void (*orig_glBufferData)(GLenum, GLsizeiptr, const void *, GLenum) = nullptr;
void (*orig_glBufferSubData)(GLenum, GLintptr, GLsizeiptr, const void *) = nullptr;
void *(*orig_glMapBufferRange)(GLenum, GLintptr, GLsizeiptr, GLbitfield) = nullptr;
void (*orig_glCopyBufferSubData)(GLenum, GLenum, GLintptr, GLintptr, GLsizeiptr) = nullptr;
void my_glBufferData(GLenum t, GLsizeiptr n, const void *d, GLenum u) { noteWrite(t); orig_glBufferData(t, n, d, u); }
void my_glBufferSubData(GLenum t, GLintptr o, GLsizeiptr n, const void *d) { noteWrite(t); orig_glBufferSubData(t, o, n, d); }
void *my_glMapBufferRange(GLenum t, GLintptr o, GLsizeiptr n, GLbitfield how) {
    if (how & GL_MAP_WRITE_BIT) noteWrite(t);
    return orig_glMapBufferRange(t, o, n, how);
}
void my_glCopyBufferSubData(GLenum r, GLenum w, GLintptr ro, GLintptr wo, GLsizeiptr n) { noteWrite(w); orig_glCopyBufferSubData(r, w, ro, wo, n); }

// The list that is bound now: its copy, or null when it isn't one for this.
const std::vector<uint8_t> *listCopy(GLuint id) {
    ListCopy &l = gJoin.lists[id];
    if (l.never) return nullptr;
    if (!l.bytes.empty()) return &l.bytes;
    if (++l.uses < 20) return nullptr;  // still new
    GLint size = 0, usage = 0, mapped = 0;
    glGetBufferParameteriv(GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_SIZE, &size);
    glGetBufferParameteriv(GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_USAGE, &usage);
    glGetBufferParameteriv(GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_MAPPED, &mapped);
    if (usage != GL_STATIC_DRAW || mapped || size <= 0 || size > 1 << 20 || gJoin.copied + size > 8u << 20) {
        l.never = true;
        return nullptr;
    }
    const void *p = orig_glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER, 0, size, GL_MAP_READ_BIT);
    if (!p) { l.never = true; return nullptr; }
    l.bytes.assign((const uint8_t *) p, (const uint8_t *) p + size);
    if (!glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER)) { std::vector<uint8_t>().swap(l.bytes); return nullptr; }
    gJoin.copied += size;
    return &l.bytes;
}
bool copyIsRight(const std::vector<uint8_t> &bytes) {
    const void *p = orig_glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER, 0, (GLsizeiptr) bytes.size(), GL_MAP_READ_BIT);
    if (!p) return true;
    const bool same = memcmp(p, bytes.data(), bytes.size()) == 0;
    glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER);
    return same;
}
// Would the particle effect change what is drawn now? The same questions as in drawParticle: only see-through things
// with a shader it knows. Solid scenery never is.
bool particleNow() {
    if (!gFollowState.load(std::memory_order_relaxed) || !linkedCurrent || !tFogPrograms || linkedCurrent >= tFogPrograms->size()) return false;
    const LinkedParticle &p = (*tFogPrograms)[linkedCurrent].particle;
    if (!p.program || p.failed) return false;
    if (tState.known != DrawState::kAll || tAskDriver) tState.query();
    return tState.blend && tState.depth && !tState.writes;
}
typedef void (*DrawFrom)(GLenum, GLsizei, GLenum, const void *, GLint);
// Called for the first piece of a group: draws all of them. False: nothing was drawn.
// With drawFrom the corners are counted from a place further along in the buffer, the same for the whole group.
bool drawJoined(GLenum type, DrawFrom drawFrom = nullptr, GLint base = 0) {
    if (type != GL_UNSIGNED_SHORT || !orig_glDrawRangeElements || !orig_glMapBufferRange) return false;
    const GLint list = (GLint) gJoin.list;
    if (!list || (GLuint) list == gJoin.buffer) return false;
    if (particleNow()) return false;
    const std::vector<uint8_t> *copy = listCopy((GLuint) list);
    if (!copy) return false;
    if (++gJoin.turn % 4001 == 0) {
        if (!copyIsRight(*copy)) {
            gJoin.broken = true;
            return false;
        }
    }
    uint64_t key = 1469598103934665603ull ^ (uint32_t) list;
    uint32_t total = 0;
    for (int i = 0; i < gJoin.count; i++) {
        const Piece &p = gJoin.pieces[i];
        key = (key ^ p.first) * 1099511628211ull;
        key = (key ^ (uint32_t) p.count) * 1099511628211ull;
        if ((p.first & 1) || (uint64_t) p.first + (uint64_t) p.count * 2 > copy->size()) return false;
        total += (uint32_t) p.count;
    }
    auto found = gJoin.groups.find(key);
    if (found == gJoin.groups.end()) {
        const uint32_t bytes = (total * 2 + 63) & ~63u;
        if (bytes > kPart || gJoin.thisFrame + bytes > kPerFrame) return false;
        if (gJoin.at % kPart + bytes > kPart) gJoin.at = (gJoin.at / kPart + 1) * kPart % kRing;
        if (gJoin.at % kPart == 0) {  // a new quarter: what was in it is several frames old
            const uint32_t part = gJoin.at / kPart;
            for (auto it = gJoin.groups.begin(); it != gJoin.groups.end();) it = it->second.part == part ? gJoin.groups.erase(it) : std::next(it);
        }
        if (!gJoin.buffer) {
            glGenBuffers(1, &gJoin.buffer);
            orig_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gJoin.buffer);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, kRing, nullptr, GL_DYNAMIC_DRAW);
        } else orig_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gJoin.buffer);
        auto *to = (uint16_t *) orig_glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER, gJoin.at, bytes, GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT);
        if (!to) { orig_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, (GLuint) list); return false; }
        uint32_t low = 0xffff, high = 0;
        for (int i = 0; i < gJoin.count; i++) {
            const Piece &p = gJoin.pieces[i];
            const auto *from = (const uint16_t *) (copy->data() + p.first);
            uint16_t lo = 0xffff, hi = 0;
            for (int k = 0; k < p.count; k++) { lo = std::min(lo, from[k]); hi = std::max(hi, from[k]); }
            memcpy(to, from, (size_t) p.count * 2);
            to += p.count;
            low = std::min<uint32_t>(low, lo);
            high = std::max<uint32_t>(high, hi);
        }
        const bool kept = glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER);
        if (!kept) { orig_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, (GLuint) list); return false; }
        found = gJoin.groups.emplace(key, JoinedGroup{gJoin.at, total, low, high, gJoin.at / kPart}).first;
        gJoin.at = (gJoin.at + bytes) % kRing;
        gJoin.thisFrame += bytes;
    } else orig_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gJoin.buffer);
    const JoinedGroup &g = found->second;
    if (drawFrom) { drawFrom(GL_TRIANGLES, (GLsizei) g.count, GL_UNSIGNED_SHORT, (const void *) (uintptr_t) g.at, base); }
    else orig_glDrawRangeElements(GL_TRIANGLES, g.low, g.high, (GLsizei) g.count, GL_UNSIGNED_SHORT, (const void *) (uintptr_t) g.at);
    orig_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, (GLuint) list);  // the engine believes this one is bound
    return true;
}

// numbers and addresses alike, passed on as they come (each takes a whole place on the stack)
typedef uintptr_t U;
typedef void (*DrawPieces)(U, U, U, U, U, U, const Piece *, int32_t, U, U, U, U, U, U);
DrawPieces orig_DrawPieces = nullptr;
void my_DrawPieces(U a, U lists, U c, U d, U e, U f, const Piece *pieces, int32_t count, U i, U j, U k, U l, U m, U n) {
    // l: drawn as the graphics chip decides
    bool fits = count > 1 && count <= 4096 && lists && pieces && !l && !gJoin.pieces && joinWanted();
    for (int32_t p = 0; fits && p < count; p++)
        fits = pieces[p].shape == 0 && pieces[p].copies <= 1 && pieces[p].base == pieces[0].base && pieces[p].count > 0;
    if (!fits) return orig_DrawPieces(a, lists, c, d, e, f, pieces, count, i, j, k, l, m, n);
    gJoin.pieces = pieces;
    gJoin.count = count;
    gJoin.done = false;
    // the number the engine binds for this group (32-bit 0x91bebc, 64-bit 0xdc6160)
    constexpr bool k64 = sizeof(void *) == 8;
    const char *buffer = *(const char *const *) (lists + (k64 ? 0x40 : 0x28));
    gJoin.list = buffer ? *(const uint32_t *) (buffer + (k64 ? 8 : 4)) : 0;
    orig_DrawPieces(a, lists, c, d, e, f, pieces, 1, i, j, k, l, m, n);  // my_glDrawElements draws the whole group here
    gJoin.pieces = nullptr;
    if (!gJoin.done) orig_DrawPieces(a, lists, c, d, e, f, pieces + 1, count - 1, i, j, k, l, m, n);
}
void joinEndFrame() {
    if (!gJoin.ready) return;
    static EGLContext context = EGL_NO_CONTEXT;
    if (eglGetCurrentContext() != context) {  // all buffer numbers are other ones now
        context = eglGetCurrentContext();
        gJoin.lists.clear();
        gJoin.groups.clear();
        gJoin.buffer = 0;
        gJoin.at = 0;
        gJoin.copied = 0;
    }
    gJoin.thisFrame = 0;
}
#else
void joinEndFrame() {}
#endif
