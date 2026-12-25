// Celtic Heroes 6.17: reading the game's item / mob / skill database (107 MB of JSON text) while it starts.
// The game's reader looks every one of its 3.1 million values up and stores it through reflection: about two minutes on a
// slow tablet, and nobody can enter the world before it is done. Here the same text becomes the same objects directly.
// What goes where is asked from the game's own reader (its "contracts": names, converters, constructors), and the
// classes' own constructors still run. Anything unknown, and the whole text goes to the game's reader as before.
// Included by WorldFx.cpp after GameRewriteFx.h; "database" in rewrites_off (config.txt) turns it off.
#if defined(__arm__) || defined(__aarch64__)

constexpr int kDatabase = 1 << 25;

namespace db {

enum Kind : uint8_t { kInt, kUInt, kFloat, kDouble, kBool, kText, kEnum, kVector2, kVector3, kColour, kPair, kStruct, kList, kMap, kObject };
struct Type;
struct Member {                    // what one name in the text means for one class
    const char *name;
    int length;
    enum { Skip, Argument, Field, Setter } how;
    int argument;
    size_t offset;
    const void *setter;
    Type *type;
};
struct Type {
    Kind kind;
    uint8_t size;                  // of a value; 0 = reference
    bool ready;
    void *k;                       // the class that gets created
    Type *key, *element;
    const void *ctor, *put;        // put: Dictionary.set_Item, HashSet.Add
    bool array;                    // T[] instead of List<T>
    size_t keyAt, elementAt;       // of a key/value pair
    std::vector<size_t> references; // places inside a value that refer to objects
    std::vector<Type *> arguments; // of ctor
    void *members, *creator;       // JsonPropertyCollection
    std::vector<Member *> found;
    size_t next;                   // the text repeats the same order of names
};
struct Text { uint32_t hash; const char *at; void *string; };

struct {
    void *(*classOfType)(void *) = nullptr, *(*classFrom)(const void *) = nullptr, *(*elementClass)(void *) = nullptr;
    void *(*newText)(const uint16_t *, int32_t) = nullptr;
    void (*initClass)(void *) = nullptr;
    int (*rank)(const void *) = nullptr;
    bool (*isEnum)(const void *) = nullptr, (*isValue)(const void *) = nullptr;
    const void *parseEnum = nullptr, *parseColour = nullptr, *destroy = nullptr;
    void *balance = nullptr, *client = nullptr, *settingsField = nullptr;
    size_t to = 0, text = 0;       // in CController
    bool ok = false;
} gApi;

struct Reader {
    const char *p = nullptr, *end = nullptr;
    std::string why;               // not empty = given up
    void *resolver = nullptr;
    const void *resolve = nullptr;
    std::unordered_map<void *, Type *> types;
    std::vector<Text> texts;
    size_t textCount = 0;
    void *kept = nullptr;          // object[]: keeps the shared texts alive while reading
    std::unordered_map<std::string, int32_t> enums;
    std::unordered_map<std::string, V4> colours;
    int objects = 0, shared = 0;
    std::vector<uint16_t> wide;

    bool fail(const std::string &s) { if (why.empty()) why = s; return false; }

    // ---- the text
    void space() { while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; }
    bool take(char c) { space(); if (p < end && *p == c) { p++; return true; } return false; }
    bool need(char c) { return take(c) || fail(std::string("expected ") + c); }
    bool rawText(const char *&from, int &n, bool &plain) {  // a quoted text, still escaped
        if (!need('"')) return false;
        from = p;
        plain = true;
        for (; p < end && *p != '"'; p++) if (*p == '\\') { plain = false; if (++p >= end) break; }
        if (p >= end) return fail("text without an end");
        n = (int) (p - from);
        p++;
        return true;
    }
    bool skip() {
        space();
        const char *s;
        int n;
        bool plain;
        if (p >= end) return fail("ends too early");
        if (*p == '"') return rawText(s, n, plain);
        if (*p == '{' || *p == '[') {
            int depth = 0;
            do {
                space();
                if (p >= end) return fail("ends too early");
                if (*p == '"') { if (!rawText(s, n, plain)) return false; continue; }
                if (*p == '{' || *p == '[') depth++;
                else if (*p == '}' || *p == ']') depth--;
                p++;
            } while (depth);
            return true;
        }
        while (p < end && !strchr(",]} \r\n\t", *p)) p++;
        return true;
    }
    struct Number { bool whole; int64_t i; double d; };
    bool number(Number &r) {
        space();
        const char *from = p;
        const bool minus = p < end && *p == '-';
        if (minus) p++;
        uint64_t m = 0;
        int digits = 0, after = 0;
        bool point = false;
        for (; p < end; p++) {
            if (*p >= '0' && *p <= '9') { m = m * 10 + (*p - '0'); if (m) digits++; if (point) after++; }
            else if (*p == '.' && !point) point = true;
            else break;
        }
        const char *last = p;
        int power = 0;
        if (p < end && (*p == 'E' || *p == 'e') && last > from + minus) {
            const bool down = ++p < end && *p == '-';
            if (p < end && (*p == '-' || *p == '+')) p++;
            const char *start = p;
            for (; p < end && *p >= '0' && *p <= '9' && power < 100; p++) power = power * 10 + (*p - '0');
            if (p == start) power = 100;
            if (down) power = -power;
            point = true;
        }
        power -= after;
        if (last == from + minus || digits > 15 || power < -22 || power > 22 || (p < end && !strchr(",]} \r\n\t", *p)))
            return fail("a number not known here: " + std::string(from, std::min<size_t>(end - from, 24)));
        static const double tens[] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
        r.whole = !point;
        r.i = minus ? -(int64_t) m : (int64_t) m;
        r.d = power < 0 ? (double) m / tens[-power] : (double) m * tens[power];  // both exact, so the result is the nearest there is
        if (minus) r.d = -r.d;
        return true;
    }
    bool isNull() {
        space();
        if (end - p < 4 || memcmp(p, "null", 4) != 0) return false;
        p += 4;
        return true;
    }
    void *makeText(const char *s, int n, bool plain) {
        wide.clear();
        for (int i = 0; i < n;) {
            uint32_t c = (uint8_t) s[i++];
            if (c == '\\' && !plain) {
                const char e = s[i++];
                switch (e) {
                    case 'n': c = '\n'; break; case 't': c = '\t'; break; case 'r': c = '\r'; break;
                    case 'b': c = '\b'; break; case 'f': c = '\f'; break;
                    case '\\': case '"': case '/': c = e; break;
                    default: fail("an escape not known here"); return nullptr;
                }
            } else if (c >= 0x80) {
                const int more = c >= 0xf0 && c < 0xf5 ? 3 : c >= 0xe0 ? 2 : c >= 0xc2 ? 1 : 0;
                if (!more || c >= 0xf5 || i + more > n) { fail("letters not known here"); return nullptr; }
                c &= 0x3f >> more;
                for (int k = 0; k < more; k++) {
                    if ((s[i] & 0xc0) != 0x80) { fail("letters not known here"); return nullptr; }
                    c = c << 6 | (s[i++] & 0x3f);
                }
            }
            if (c >= 0x10000) { wide.push_back(0xd7c0 + (c >> 10)); wide.push_back(0xdc00 | (c & 0x3ff)); }
            else wide.push_back((uint16_t) c);
        }
        return gApi.newText(wide.data(), (int32_t) wide.size());
    }
    void *text(const char *s, int n, bool plain) {  // equal texts are one object: the game never changes a text
        if (n > 400) return makeText(s, n, plain);
        uint32_t h = 2166136261u;
        for (int i = 0; i < n; i++) h = (h ^ (uint8_t) s[i]) * 16777619u;
        size_t i = h & (texts.size() - 1);
        for (; texts[i].string; i = (i + 1) & (texts.size() - 1))
            if (texts[i].hash == h && memcmp(texts[i].at, s, n) == 0 && texts[i].at[n] == '"') { shared++; return texts[i].string; }
        void *made = makeText(s, n, plain);
        if (!made) { fail("no room for a text"); return nullptr; }
        if (textCount >= at<uint32_t>(kept, kArrLength)) {
            void *more = gE.arrayNew(gA.object_get_class(at<void *>(kept, kArrData)), textCount * 2);
            for (size_t j = 0; j < textCount; j++) setRef(more, kArrData + j * sizeof(void *), at<void *>(kept, kArrData + j * sizeof(void *)));
            keep(more);
        }
        setRef(kept, kArrData + textCount * sizeof(void *), made);
        texts[i] = {h, s, made};
        if (++textCount * 10 > texts.size() * 7) {
            std::vector<Text> bigger(texts.size() * 2);
            for (const Text &t : texts) {
                if (!t.string) continue;
                size_t j = t.hash & (bigger.size() - 1);
                while (bigger[j].string) j = (j + 1) & (bigger.size() - 1);
                bigger[j] = t;
            }
            texts.swap(bigger);
        }
        return made;
    }
    void *keptHandle = nullptr;
    void keep(void *array) {
        void *old = keptHandle;
        kept = array;
        keptHandle = array ? gA.gchandle_new(array, false) : nullptr;
        if (old) gE.handleFree(old);
    }

    // ---- what the game's reader knows about a class
    static void *ask(void *object, const char *getter) { return object ? invoke(findMethod(gA.object_get_class(object), getter, 0), object) : nullptr; }
    static bool yes(void *object, const char *getter) { void *b = ask(object, getter); return b && at<uint8_t>(b, kObjFirst); }
    static std::string kindOf(void *object) { return object ? gA.class_get_name(gA.object_get_class(object)) : ""; }
    static bool has(void *k, const char *getter) { return findMethod(k, getter, 0) != nullptr; }
    bool emptyList(void *object, const char *field) {
        const size_t o = instOff(gA.object_get_class(object), field);
        if (!o) return fail(std::string("reader without ") + field);
        void *list = at<void *>(object, o);
        return !list || List(list).size == 0;
    }
    void *contractOf(void *k) {
        void *args[] = {typeOf(k)};
        void *c = invoke(resolve, resolver, args);
        if (!c) { fail("no contract for " + className(k)); return nullptr; }
        for (const char *g : {"get_Converter", "get_InternalConverter"}) {
            if (!has(gA.object_get_class(c), g)) { fail(std::string("reader without ") + g); return nullptr; }
            if (ask(c, g)) { fail(className(k) + " has its own converter"); return nullptr; }
        }
        for (const char *f : {"_onDeserializedCallbacks", "_onDeserializingCallbacks"})
            if (!emptyList(c, f)) { fail(className(k) + " wants to be told"); return nullptr; }
        return c;
    }
    Type *typeFor(void *k) {
        if (!k) { fail("a type without a class"); return nullptr; }
        auto it = types.find(k);
        if (it != types.end()) return it->second;
        Type *t = new Type();
        types[k] = t;
        t->k = k;
        const std::string n = className(k);
        auto value = [&](Kind kind, int size) { t->kind = kind; t->size = (uint8_t) size; t->ready = true; return t; };
        if (n == "System.Int32") return value(kInt, 4);
        if (n == "System.UInt32") return value(kUInt, 4);
        if (n == "System.Single") return value(kFloat, 4);
        if (n == "System.Double") return value(kDouble, 8);
        if (n == "System.Boolean") return value(kBool, 1);
        if (n == "System.String") return value(kText, 0);
        if (n == "UnityEngine.Vector2") return value(kVector2, 8);
        if (n == "UnityEngine.Vector3") return value(kVector3, 12);
        if (n == "UnityEngine.Color") return value(kColour, 16);
        if (gApi.isEnum(k)) {
            uint32_t align = 0;
            const int size = gA.class_value_size(k, &align);
            if (size != 4 && size != 1 && size != 2) { fail(n + ": an enum of another size"); return nullptr; }
            return value(kEnum, size);
        }
        if (n == "System.Collections.Generic.KeyValuePair`2") {
            void *fk = findField(k, "key"), *fv = findField(k, "value");
            uint32_t align = 0;
            const int size = gA.class_value_size(k, &align);
            if (!fk || !fv || size > 16) { fail(n + " is not understood"); return nullptr; }
            t->key = typeFor(gApi.classFrom(gA.field_get_type(fk)));
            t->element = typeFor(gApi.classFrom(gA.field_get_type(fv)));
            if (!t->key || !t->element || t->key->kind == kPair || t->element->kind == kPair) { fail(n + " is not understood"); return nullptr; }
            t->keyAt = gA.field_get_offset(fk) - kObjFirst;
            t->elementAt = gA.field_get_offset(fv) - kObjFirst;
            if (!t->key->size) t->references.push_back(t->keyAt);
            if (!t->element->size) t->references.push_back(t->elementAt);
            return value(kPair, size);
        }
        const bool isStruct = gApi.isValue(k);
        if (isStruct) {
            uint32_t align = 0;
            const int size = gA.class_value_size(k, &align);
            if (size < 1 || size > 16) { fail(n + " is a value too large here"); return nullptr; }
            t->size = (uint8_t) size;
            void *i = nullptr;
            while (void *f = gA.class_get_fields(k, &i)) {
                if (gA.field_get_flags(f) & (kFieldStatic | kFieldLiteral)) continue;
                Type *inside = typeFor(gApi.classFrom(gA.field_get_type(f)));
                if (!inside || !inside->references.empty()) { fail(n + " is a value not known here"); return nullptr; }
                if (!inside->size) t->references.push_back(gA.field_get_offset(f) - kObjFirst);
            }
        }
        void *c = contractOf(k);
        if (!c) return nullptr;
        const std::string kind = kindOf(c);
        if (isStruct && kind != "JsonObjectContract") { fail(n + " is a value read as " + kind); return nullptr; }
        void *created = ask(c, "get_CreatedType"), *make = created ? gApi.classOfType(created) : nullptr;
        if (!make) { fail(n + " can't be created"); return nullptr; }
        t->k = make;
        gApi.initClass(make);
        auto inner = [&](const char *g) { void *x = ask(c, g); return x ? typeFor(gApi.classOfType(x)) : (fail(n + ": no " + g), nullptr); };
        const std::string made = className(make);
        if (kind == "JsonArrayContract") {
            t->array = gApi.rank(make) == 1;
            const bool set = made == "System.Collections.Generic.HashSet`1";
            if (!t->array && !set && made != "System.Collections.Generic.List`1") { fail(n + " is a collection not known here"); return nullptr; }
            t->kind = kList;
            t->element = inner("get_CollectionItemType");
            t->ctor = t->array ? nullptr : findMethod(make, ".ctor", 0);
            t->put = set ? findMethod(make, "Add", 1) : nullptr;
            t->ready = t->element && (t->array || t->ctor) && (!set || t->put);
        } else if (kind == "JsonDictionaryContract") {
            if (made != "System.Collections.Generic.Dictionary`2") { fail(n + " is a dictionary not known here"); return nullptr; }
            t->kind = kMap;
            t->key = inner("get_DictionaryKeyType");
            t->element = inner("get_DictionaryValueType");
            t->ctor = findMethod(make, ".ctor", 0);
            t->put = findMethod(make, "set_Item", 2);
            t->ready = t->key && t->element && t->ctor && t->put;
            if (t->key && t->key->kind != kInt && t->key->kind != kUInt && t->key->kind != kText && t->key->kind != kEnum) { fail(n + ": keys not known here"); return nullptr; }
        } else if (kind == "JsonObjectContract") {
            t->kind = isStruct ? kStruct : kObject;
            void *ck = gA.object_get_class(c);
            for (const char *g : {"get_ExtensionDataSetter", "get_OverrideCreator", "get_ParameterizedCreator", "get_DefaultCreator", "get_DefaultCreatorNonPublic", "get_CreatorParameters", "get_Properties"})
                if (!has(ck, g)) { fail(std::string("reader without ") + g); return nullptr; }
            if (ask(c, "get_ExtensionDataSetter")) { fail(n + " takes unknown names"); return nullptr; }
            t->members = ask(c, "get_Properties");
            const bool chosen = ask(c, "get_OverrideCreator") != nullptr, plain = ask(c, "get_DefaultCreator") != nullptr;
            const bool filled = ask(c, "get_ParameterizedCreator") != nullptr;
            if (!chosen && plain && (!yes(c, "get_DefaultCreatorNonPublic") || !filled)) {
                t->ctor = findMethod(make, ".ctor", 0);
            } else if (chosen || filled) {
                t->creator = ask(c, "get_CreatorParameters");
                const size_t o = t->creator ? instOff(gA.object_get_class(t->creator), "_list") : 0;
                const int count = o ? List(at<void *>(t->creator, o)).size : 0;
                int fits = 0;
                void *i = nullptr;
                while (const void *m = count ? gA.class_get_methods(make, &i) : nullptr)
                    if (!strcmp(gA.method_get_name(m), ".ctor") && (int) gA.method_get_param_count(m) == count) { t->ctor = m; fits++; }
                if (fits != 1 || count > 64) { fail(n + ": which constructor?"); return nullptr; }
                for (int a = 0; a < count; a++) {
                    Type *at_ = typeFor(gApi.classFrom(gA.method_get_param(t->ctor, a)));
                    if (!at_) return nullptr;
                    t->arguments.push_back(at_);
                }
            }
            t->ready = t->members && (t->ctor || (isStruct && !chosen));  // a value needs no constructor
        } else { fail(n + " is read as " + kind); return nullptr; }
        if (!t->ready) { fail(n + " is not complete"); return nullptr; }
        return t;
    }
    void *closest(void *collection, const char *name, int n) {
        if (!collection) return nullptr;
        void *args[] = {makeText(name, n, true)};
        static const void *find = findMethod(gA.object_get_class(collection), "GetClosestMatchProperty", 1);
        if (!find) fail("reader without GetClosestMatchProperty");
        return invoke(find, collection, args);
    }
    int argumentIndex(Type *t, void *property) {
        List all(at<void *>(t->creator, instOff(gA.object_get_class(t->creator), "_list")));
        for (int i = 0; i < all.size; i++) if (all[i] == property) return i;
        return -1;
    }
    bool ordinary(void *property, Type *t, const std::string &what) {
        void *k = gA.object_get_class(property);
        for (const char *g : {"get_ItemConverter", "get_NullValueHandling", "get_DefaultValueHandling", "get_ObjectCreationHandling", "get_ShouldDeserialize", "get_SetIsSpecified"}) {
            if (!has(k, g)) return fail(std::string("reader without ") + g);
            if (ask(property, g)) return fail(what + ": special " + (g + 4));
        }
        const std::string c = kindOf(ask(property, "get_Converter"));
        return c.empty() || (c == "StringEnumConverter" && t->kind == kEnum) || (c == "BoolToIntConverter" && t->kind == kBool) || fail(what + ": " + c);
    }
    Member *memberFor(Type *t, const char *name, int n) {
        if (t->next < t->found.size()) {
            Member *m = t->found[t->next];
            if (m->length == n && memcmp(m->name, name, n) == 0) { t->next++; return m; }
        }
        for (size_t i = 0; i < t->found.size(); i++)
            if (t->found[i]->length == n && memcmp(t->found[i]->name, name, n) == 0) { t->next = i + 1; return t->found[i]; }
        const std::string what = className(t->k) + "." + std::string(name, n);
        Member *m = new Member{name, n, Member::Skip, -1, 0, nullptr, nullptr};
        void *argument = closest(t->creator, name, n), *property = closest(t->members, name, n), *used = argument ? argument : property;
        if (used && !yes(used, "get_Ignored")) {
            void *type = ask(used, "get_PropertyType");
            m->type = type ? typeFor(gApi.classOfType(type)) : nullptr;
            if (!m->type || !ordinary(used, m->type, what)) { fail(what + ": no type"); return nullptr; }
            void *under = property ? ask(property, "get_UnderlyingName") : nullptr;
            const std::string own = under ? monoString(under) : "";
            if (!argument && t->creator && !own.empty()) argument = closest(t->creator, own.data(), (int) own.size());
            if (argument && !yes(argument, "get_Ignored")) {
                m->how = Member::Argument;
                m->argument = argumentIndex(t, argument);
                if (m->argument < 0 || t->arguments[m->argument] != m->type) { fail(what + ": another type in the constructor"); return nullptr; }
            } else if (property && !own.empty()) {
                if (!yes(property, "get_Writable")) {
                    if (m->type->kind >= kList) { fail(what + " can't be written"); return nullptr; }
                } else {
                    void *f = findField(t->k, own.c_str());
                    if (f && !(gA.field_get_flags(f) & kFieldStatic)) {
                        m->how = Member::Field;
                        m->offset = gA.field_get_offset(f);
                        if (typeFor(gApi.classFrom(gA.field_get_type(f))) != m->type) { fail(what + ": another type in the class"); return nullptr; }
                    } else {
                        m->how = Member::Setter;
                        if (t->kind == kStruct) { fail(what + " is set by a method"); return nullptr; }
                        m->setter = findMethod(t->k, ("set_" + own).c_str(), 1);
                        if (!m->setter || m->type->kind >= kList) { fail(what + " has no place"); return nullptr; }
                    }
                }
            } else { fail(what + " has no name of its own"); return nullptr; }
        }
        if (!why.empty()) return nullptr;
        t->found.push_back(m);
        t->next = t->found.size();
        return m;
    }

    // ---- values
    bool enumValue(Type *t, const char *s, int n, int32_t &out) {
        std::string key = std::to_string((uintptr_t) t) + ":" + std::string(s, n);
        auto it = enums.find(key);
        if (it == enums.end()) {
            bool no = false;
            void *args[] = {typeOf(t->k), nullptr, makeText(s, n, true), &no};
            void *box = n ? invoke(gApi.parseEnum, nullptr, args) : nullptr;
            if (!box) return fail(className(t->k) + ": no value called " + std::string(s, n));
            const int32_t v = t->size == 4 ? at<int32_t>(box, kObjFirst) : t->size == 2 ? at<int16_t>(box, kObjFirst) : at<uint8_t>(box, kObjFirst);
            it = enums.emplace(std::move(key), v).first;
        }
        out = it->second;
        return true;
    }
    bool put(Type *t, int64_t v, void *out) {
        if (t->size == 4) *(int32_t *) out = (int32_t) v;
        else if (t->size == 2) *(int16_t *) out = (int16_t) v;
        else *(uint8_t *) out = (uint8_t) v;
        return true;
    }
    bool wholeNumber(Type *t, int64_t &v) {
        Number n;
        if (!number(n)) return false;
        v = n.i;
        const int64_t low = t->kind == kUInt ? 0 : INT32_MIN, high = t->kind == kUInt ? UINT32_MAX : INT32_MAX;
        return (n.whole && v >= low && v <= high) || fail(className(t->k) + " from a number that doesn't fit");
    }
    bool floats(float *to, int count) {  // the converters take the first ones and leave the rest
        if (!need('[')) return false;
        for (int i = 0; ; i++) {
            Number n;
            if (!number(n)) return false;
            if (i < count) to[i] = (float) n.d;
            if (take(',')) continue;
            return need(']') && (i + 1 >= count || fail("a place with too few numbers"));
        }
    }
    // Reads one value to out: the value itself, or the reference. existing = an object already there to be filled.
    bool value(Type *t, void *out, void *existing) {
        const char *s;
        int n;
        bool plain;
        Number d;
        int64_t v;
        switch (t->kind) {
            case kInt: case kUInt: return wholeNumber(t, v) && put(t, v, out);
            case kFloat: if (!number(d)) return false; *(float *) out = (float) d.d; return true;
            case kDouble: if (!number(d)) return false; *(double *) out = d.d; return true;
            case kBool: if (!wholeNumber(t, v)) return false; *(uint8_t *) out = v == 1; return true;
            case kText:
                if (isNull()) { *(void **) out = nullptr; return true; }
                return rawText(s, n, plain) && (*(void **) out = text(s, n, plain)) != nullptr;
            case kEnum: {
                space();
                if (p < end && *p != '"') return wholeNumber(t, v) && put(t, v, out);
                int32_t e;
                return rawText(s, n, plain) && (plain || fail("an escape in a name")) && enumValue(t, s, n, e) && put(t, e, out);
            }
            case kVector2: return floats((float *) out, 2);
            case kVector3: return floats((float *) out, 3);
            case kColour: {
                if (!rawText(s, n, plain)) return false;
                auto it = colours.find(std::string(s, n));
                if (it == colours.end()) {
                    V4 c = {};
                    void *args[] = {makeText(s, n, plain), &c};
                    if (!invoke(gApi.parseColour, nullptr, args)) return fail("a colour not known here");
                    it = colours.emplace(std::string(s, n), c).first;
                }
                memcpy(out, &it->second, 16);
                return true;
            }
            case kPair: return pair(t, (uint8_t *) out);
            case kStruct: {
                void *box = nullptr;
                if (!object(t, &box, nullptr)) return false;
                memcpy(out, &at<uint8_t>(box, kObjFirst), t->size);
                return true;
            }
            case kList: return isNull() ? (*(void **) out = nullptr, true) : list(t, (void **) out, existing);
            case kMap: return isNull() ? (*(void **) out = nullptr, true) : map(t, (void **) out, existing);
            case kObject: return isNull() ? (*(void **) out = nullptr, true) : object(t, (void **) out, existing);
        }
        return fail("a kind not known here");
    }
    static void *own(Type *t, void *o) { return t->kind == kStruct ? (void *) &at<uint8_t>(o, kObjFirst) : o; }  // what a method of it is called on
    void *create(Type *t) {
        void *o = gA.object_new(t->k), *exc = nullptr;
        if (o && t->ctor) gA.runtime_invoke(t->ctor, own(t, o), nullptr, &exc);
        if (!o || exc) { fail(className(t->k) + " could not be made"); return nullptr; }
        objects++;
        return o;
    }
    bool pair(Type *t, uint8_t *out) {
        if (!need('{')) return false;
        bool isFirst = true;
        if (take('}')) return true;
        do {
            const char *s;
            int n;
            bool plain, skipped;
            if (!rawText(s, n, plain) || !need(':') || !first(s, n, isFirst, skipped)) return false;
            isFirst = false;
            if (skipped) continue;
            const bool key = n == 3 && !memcmp(s, "Key", 3);
            if (!key && !(n == 5 && !memcmp(s, "Value", 5))) return fail("a pair with another name");
            alignas(8) uint8_t one[16] = {};
            Type *e = key ? t->key : t->element;
            if (!value(e, one, nullptr)) return false;
            memcpy(out + (key ? t->keyAt : t->elementAt), one, e->size ? e->size : sizeof(void *));
        } while (take(','));
        return need('}');
    }
    // one item to its place in an array, telling the cleanup of script memory about every reference in it
    static void place(Type *e, void *array, size_t to, const void *from) {
        if (!e->size) return setRef(array, to, *(void *const *) from);
        memcpy(&at<uint8_t>(array, to), from, e->size);
        for (size_t o : e->references) setRef(array, to + o, *(void **) ((const uint8_t *) from + o));
    }
    bool list(Type *t, void **out, void *existing) {
        Type *e = t->element;
        if (t->put) {  // a set
            void *o = existing ? existing : create(t);
            *out = o;
            if (!o || !need('[')) return false;
            if (take(']')) return true;
            do {
                alignas(8) uint8_t one[16] = {};
                if (!value(e, one, nullptr)) return false;
                void *args[] = {e->size ? (void *) one : *(void **) one}, *exc = nullptr;
                gA.runtime_invoke(t->put, o, args, &exc);
                if (exc) return fail("an entry was refused");
            } while (take(','));
            return need(']');
        }
        if (t->array && existing) return fail("an array that is there already");
        void *o = t->array ? gE.arrayNew(e->k, 0) : existing ? existing : create(t);
        *out = o;
        if (!o || !need('[')) return false;
        if (take(']')) return true;
        const size_t step = e->size ? e->size : sizeof(void *);
        int count = t->array ? 0 : List(o).size;
        const int before = count;
        int room = std::max(4, count * 2);
        void *volatile array = gE.arrayNew(e->k, room);  // stays findable for the cleanup of script memory
        auto move = [&](void *to, void *from, int n) {
            if (e->size && e->references.empty()) memcpy(&at<uint8_t>(to, kArrData), &at<uint8_t>(from, kArrData), n * step);
            else for (int i = 0; i < n; i++) place(e, to, kArrData + i * step, &at<uint8_t>(from, kArrData + i * step));
        };
        if (!array) return fail("no room for a list");
        if (before) move(array, at<void *>(o, kObjFirst), before);
        do {
            alignas(8) uint8_t one[16] = {};
            if (!value(e, one, nullptr)) return false;
            if (count == room) {
                void *more = gE.arrayNew(e->k, room * 2);
                if (!more) return fail("no room for a list");
                move(more, array, count);
                array = more;
                room *= 2;
            }
            place(e, array, kArrData + count * step, one);
            count++;
        } while (take(','));
        if (!need(']')) return false;
        if (count < room) {
            void *exact = gE.arrayNew(e->k, count);
            if (!exact) return fail("no room for a list");
            move(exact, array, count);
            array = exact;
        }
        if (t->array) { *out = array; return true; }
        setRef(o, kObjFirst, array);
        at<int32_t>(o, kListSize) = count;
        at<int32_t>(o, kListSize + 4) += count - before;
        return true;
    }
    bool first(const char *s, int n, bool isFirst, bool &skipped) {  // "$id" numbers objects for references; the text has none
        skipped = false;
        if (n == 0 || *s != '$') return true;
        if (!isFirst || n != 3 || memcmp(s, "$id", 3) != 0) return fail("a reference in the text");
        skipped = true;
        return skip();
    }
    bool map(Type *t, void **out, void *existing) {
        void *o = existing ? existing : create(t);
        *out = o;
        if (!o || !need('{')) return false;
        if (take('}')) return true;
        bool isFirst = true;
        do {
            const char *s;
            int n;
            bool plain, skipped;
            space();
            if (!rawText(s, n, plain) || !need(':') || !first(s, n, isFirst, skipped)) return false;
            isFirst = false;
            if (skipped) continue;
            alignas(8) uint8_t one[16] = {};
            int32_t number = 0;
            void *volatile word = nullptr;
            if (t->key->kind == kText) { word = text(s, n, plain); if (!word) return false; }
            else if (t->key->kind == kEnum && !(n && (*s == '-' || (*s >= '0' && *s <= '9')))) { if (!plain || !enumValue(t->key, s, n, number)) return fail("a key not known here"); }
            else {
                const bool minus = n && *s == '-';
                int64_t v = 0;
                for (int i = minus; i < n; i++) { if (s[i] < '0' || s[i] > '9' || i > 10) return fail("a key not known here"); v = v * 10 + (s[i] - '0'); }
                if (n == minus || (t->key->kind == kUInt ? minus || v > UINT32_MAX : v > INT32_MAX)) return fail("a key not known here");
                number = (int32_t) (minus ? -v : v);
            }
            if (!value(t->element, one, nullptr)) return false;
            void *args[] = {t->key->kind == kText ? (void *) word : &number, t->element->size ? (void *) one : *(void **) one}, *exc = nullptr;
            gA.runtime_invoke(t->put, o, args, &exc);
            if (exc) return fail("an entry was refused");
        } while (take(','));
        return need('}');
    }
    bool object(Type *t, void **out, void *existing) {
        const size_t count = t->arguments.size();
        const bool later = count && !existing;  // the constructor wants the values: it runs when all are read
        void *o = existing ? existing : later ? nullptr : create(t);
        *out = o;
        if ((!o && !later) || !need('{')) return false;
        alignas(8) uint8_t (*values)[16] = nullptr;
        struct Held { Member *m; alignas(8) uint8_t v[16]; };
        Held *held = nullptr;
        int heldCount = 0;
        if (later) {  // on the stack, where the cleanup of script memory sees what they refer to
            values = (uint8_t (*)[16]) (((uintptr_t) alloca(count * 16 + 8) + 7) & ~(uintptr_t) 7);
            held = (Held *) (((uintptr_t) alloca(16 * sizeof(Held) + 8) + 7) & ~(uintptr_t) 7);
            memset(values, 0, count * 16);
            memset(held, 0, 16 * sizeof(Held));
        }
        t->next = 0;
        bool isFirst = true;
        if (!take('}')) {
            do {
                const char *s;
                int n;
                bool plain, skipped;
                if (!rawText(s, n, plain) || !need(':') || !first(s, n, isFirst, skipped)) return false;
                isFirst = false;
                if (skipped) continue;
                if (!plain) return fail("an escape in a name");
                const size_t next = t->next;
                Member *m = memberFor(t, s, n);
                if (!m) return false;
                const size_t after = t->next;
                if (m->how == Member::Skip) { if (!skip()) return false; }
                else if (later && m->how == Member::Argument) { if (!value(m->type, values[m->argument], nullptr)) return false; }
                else if (later) {
                    if (heldCount == 16) return fail(className(t->k) + ": too much beside the constructor");
                    held[heldCount].m = m;
                    if (!value(m->type, held[heldCount++].v, nullptr)) return false;
                } else if (!store(t, m, o)) return false;
                t->next = after;  // the same class may have been read further in
                (void) next;
            } while (take(','));
            if (!need('}')) return false;
        }
        if (later) {
            void *args[64], *exc = nullptr;
            for (size_t i = 0; i < count; i++) args[i] = t->arguments[i]->size ? (void *) values[i] : *(void **) values[i];
            o = gA.object_new(t->k);
            if (o) gA.runtime_invoke(t->ctor, own(t, o), args, &exc);
            if (!o || exc) return fail(className(t->k) + " could not be made");
            objects++;
            *out = o;
            // after such a constructor the game's reader puts its own list in place of one that is already there
            for (int i = 0; i < heldCount; i++) if (!write(held[i].m, o, held[i].v)) return false;
        }
        return true;
    }
    bool write(Member *m, void *o, void *v) {
        if (m->how == Member::Setter) {
            void *args[] = {m->type->size ? v : *(void **) v}, *exc = nullptr;
            gA.runtime_invoke(m->setter, o, args, &exc);
            return !exc || fail("a value was refused");
        }
        place(m->type, o, m->offset, v);
        return true;
    }
    bool store(Type *t, Member *m, void *o) {
        if (m->how == Member::Argument) return fail(className(t->k) + ": a constructor's value without a constructor");
        alignas(8) uint8_t one[16] = {};
        void *there = m->how == Member::Field && m->type->kind >= kList ? at<void *>(o, m->offset) : nullptr;
        return value(m->type, one, there) && write(m, o, one);
    }

    void *read(void *data) {
        p = &at<char>(data, kArrData);
        end = p + at<uint32_t>(data, kArrLength);
        if (end - p > 3 && memcmp(p, "\xef\xbb\xbf", 3) == 0) p += 3;
        gApi.initClass(gApi.balance);
        void *settings = nullptr;
        gA.field_static_get_value(gApi.settingsField, &settings);
        void *serializer = nullptr, *k = findClassIn("Newtonsoft.Json.dll", "Newtonsoft.Json", "JsonSerializer");
        void *args[] = {settings};
        if (settings) serializer = invoke(methodTaking(k, "Create", {"Newtonsoft.Json.JsonSerializerSettings"}), nullptr, args);
        resolver = ask(serializer, "get_ContractResolver");
        resolve = resolver ? findMethod(gA.object_get_class(resolver), "ResolveContract", 1) : nullptr;
        if (!resolve) { fail("the game's reader was not found"); return nullptr; }
        std::string converters;
        List all(ask(settings, "get_Converters"));
        for (int i = 0; i < all.size; i++) converters += kindOf(all[i]) + " ";
        if (converters != "StringEnumConverter Vector2Converter Vector3Converter ColorConverter BoolToIntConverter ") { fail("other converters: " + converters); return nullptr; }
        texts.resize(1 << 16);
        void *some = makeText("-", 1, true), *array = some ? gE.arrayNew(gA.object_get_class(some), 1 << 15) : nullptr;
        if (!array) { fail("no room"); return nullptr; }
        setRef(array, kArrData, some);
        textCount = 1;
        keep(array);
        void *root = nullptr;
        Type *t = typeFor(gApi.client);
        const bool ok = t && t->kind == kObject && value(t, &root, nullptr) && (space(), p == end || fail("more text after the end"));
        keep(nullptr);
        return ok && why.empty() ? root : nullptr;
    }
    ~Reader() {
        for (auto &t : types) if (t.second) { for (Member *m : t.second->found) delete m; delete t.second; }
    }
};

void (*orig_InitBalance)(void *, void *, const void *) = nullptr;
bool readNew(void *controller, void *data) {
    if (!controller || !data || at<uint32_t>(data, kArrLength) < 1024) return false;
    Reader r;
    void *volatile made = r.read(data);
    if (!made) return false;
    __sync_synchronize();
    setRef(controller, gApi.to, made);
    void *args[] = {at<void *>(controller, gApi.text)};  // the game asks for this too
    invoke(gApi.destroy, nullptr, args);
    return true;
}
std::atomic<int> gState{0};        // 0 = the rest of our part isn't ready yet, 1 = ready, -1 = leave it to the game
void my_InitBalance(void *self, void *data, const void *method) {  // on a thread of its own; nothing else waits for that thread
    for (int i = 0; i < 9000 && gState.load() == 0; i++) usleep(20 * 1000);  // three minutes: a slow start is no reason for the slow reader
    if (gState.load() == 1 && readNew(self, data)) return;
    __attribute__((musttail)) return orig_InitBalance(self, data, method);
}
// The game starts reading some three seconds before its classes can be looked up here, so this one function is found by its
// place in the library, and only taken when the code there is exactly the code that was read.
void early(void *h) {
    void *known = nullptr;
    if (config().rewritesOff.load() == -1 || !wanted(kDatabase) || !load(h, "il2cpp_array_new", known)) return;
    uint8_t *code = (uint8_t *) known - AT(0x102ae90, 0x2254084) + AT(0x119e038, 0x23c4da0), copy[AT(0xd8, 0xbc)];
    if (readOwn((uintptr_t) code, copy, sizeof copy) && sameCode(copy, 0xd8, 0xead653c8, 0xbc, 0x50373a2e))
        hookFunction(code, (void *) my_InitBalance, (void **) &orig_InitBalance, "CController.InitBalance");
}
void hook() {
    struct Told { ~Told() { gState = gApi.ok ? 1 : -1; } } told;
    if (config().rewritesOff.load() == -1 || !wanted(kDatabase) || !gE.ok) return;
    void *h = xdl_open("libil2cpp.so", XDL_DEFAULT);
    void *controller = findClass("CController");
    void *code = codeOf(controller, "InitBalance", 1);
    bool ok = h && code && orig_InitBalance && gA.gchandle_new && gA.class_value_size && gE.arrayNew;
    ok = ok && load(h, "il2cpp_class_from_system_type", gApi.classOfType) && load(h, "il2cpp_class_from_type", gApi.classFrom) &&
         load(h, "il2cpp_class_get_element_class", gApi.elementClass) && load(h, "il2cpp_string_new_utf16", gApi.newText) &&
         load(h, "il2cpp_runtime_class_init", gApi.initClass) && load(h, "il2cpp_class_get_rank", gApi.rank) && load(h, "il2cpp_class_is_enum", gApi.isEnum) && load(h, "il2cpp_class_is_valuetype", gApi.isValue);
    if (ok) {
        gApi.balance = findClassIn("Assembly-CSharp.dll", "Balance.Model", "Balance");
        gApi.client = findClassIn("Assembly-CSharp.dll", "Balance.Model", "BalanceClient");
        void *i = nullptr;
        while (void *f = gApi.balance ? gA.class_get_fields(gApi.balance, &i) : nullptr)
            if ((gA.field_get_flags(f) & kFieldStatic) && gA.field_get_offset(f) == (int) sizeof(void *) && typeName(gA.field_get_type(f)) == "Newtonsoft.Json.JsonSerializerSettings") gApi.settingsField = f;
        void *colour = findClassIn("UnityEngine.CoreModule.dll", "UnityEngine", "ColorUtility");
        gApi.parseEnum = findMethod(findClassIn("Newtonsoft.Json.dll", "Newtonsoft.Json.Utilities", "EnumUtils"), "ParseEnum", 4);
        gApi.parseColour = findMethod(colour, "TryParseHtmlString", 2);
        gApi.destroy = methodTaking(findClassIn("UnityEngine.CoreModule.dll", "UnityEngine", "Object"), "Destroy", {"UnityEngine.Object"});
        gApi.to = instOff(controller, "<Balance>k__BackingField");
        gApi.text = instOff(controller, "balanceClientJson");
        ok = gApi.balance && gApi.client && gApi.settingsField && gApi.parseEnum && gApi.parseColour && gApi.destroy && gApi.to == AT(0x2c0, 0x4b8) && gApi.text == AT(0x14c, 0x220);
    }
    gApi.ok = ok;
}
}  // namespace db

// ---- files loaded in the background: the game keeps three on the way and waits for those before the next. Here up to
// eight are on the way, oldest first, as long as looking after them takes less than 4 ms of a frame.
constexpr int kTasks = 1 << 26;
struct { bool (*one)(void *, const void *); } gTk = {};
void (*orig_Tasks)(void *, const void *) = nullptr;
void my_Tasks(void *self, const void *method) {
    void *list = self ? at<void *>(self, gLo.tasks) : nullptr;
    if (!list) return orig_Tasks(self, method);
    static const void *remove = findMethod(gA.object_get_class(list), "Remove", 1);
    if (!remove) return orig_Tasks(self, method);
    int busy = 0;
    const double from = nowSec();
    for (int i = List(list).size - 1; i >= 0; i--) {
        List now(list);
        if (i >= now.size) continue;
        void *task = now[i], *args[] = {task};
        if (!task) continue;
        const int stage = at<int32_t>(task, kObjFirst);
        if (stage == 3 || stage == 4) { invoke(remove, list, args); continue; }
        if (gTk.one(task, nullptr)) invoke(remove, list, args);
        if (++busy >= 8 || (busy >= 3 && nowSec() - from > 0.004)) break;
    }
}

// ---- a shader looked up by name: the game compares the name with every shader's name, for every piece of scenery
void *(*orig_FindShader)(void *, void *, const void *) = nullptr;
struct { void *self, *list; int size; std::unordered_map<std::string, void *> found; } gSh = {};
void *my_FindShader(void *self, void *name, const void *method) {
    void *list = self ? at<void *>(self, kObjFirst) : nullptr;
    if (!list || !name) return orig_FindShader(self, name, method);
    const int size = List(list).size;
    if (gSh.self != self || gSh.list != list || gSh.size != size) { gSh.found.clear(); gSh.self = self; gSh.list = list; gSh.size = size; }
    const std::string key = monoString(name);
    auto it = gSh.found.find(key);
    if (it != gSh.found.end()) return it->second;
    void *r = orig_FindShader(self, name, method);
    if (r) gSh.found[key] = r;  // the list keeps it
    return r;
}

void hookLoading() {
    db::hook();
    if (config().rewritesOff.load() == -1 || !wanted(kTasks) || !gE.ok) return;
    void *m = findClass("CBGLoadingTaskManager"), *one = codeOf(findClass("CBGLoadingTask"), "update", 0), *all = codeOf(m, "update", 0);
    if (!gLo.tasks) gLo.tasks = instOff(m, "m_BGLoadingTasks");
    gTk.one = reinterpret_cast<decltype(gTk.one)>(one);
    if (gLo.tasks && sameCode(all, 0x140, 0xcd3679b2, 0x108, 0x0505d41d) && sameCode(one, 0xb8, 0xb127753a, 0xa4, 0xf5da6db2)) hookFunction(all, (void *) my_Tasks, (void **) &orig_Tasks, "CBGLoadingTaskManager.update");
    void *find = codeOf(findClass("ShaderManager"), "FindShader", 1);
    if (sameCode(find, 0x1e0, 0xe6f27bd6, 0x190, 0x62882709)) hookFunction(find, (void *) my_FindShader, (void **) &orig_FindShader, "ShaderManager.FindShader");
}

#else
namespace db { void early(void *) {} }
void hookLoading() {}
#endif
