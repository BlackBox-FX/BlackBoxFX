#include "Common.h"

#include "xdl.h"

#include <pthread.h>
#include <unistd.h>

#include <cctype>
#include <cstdint>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <mutex>
#include <string>

namespace fx {
namespace {

struct Il2Cpp {
    void *(*domain_get)() = nullptr;
    void *(*thread_attach)(void *) = nullptr;
    const void **(*domain_get_assemblies)(const void *, size_t *) = nullptr;
    const void *(*assembly_get_image)(const void *) = nullptr;
    const char *(*image_get_name)(const void *) = nullptr;
    size_t (*image_get_class_count)(const void *) = nullptr;
    void *(*image_get_class)(const void *, size_t) = nullptr;
    const char *(*class_get_name)(void *) = nullptr;
    const char *(*class_get_namespace)(void *) = nullptr;
    void *(*class_get_parent)(void *) = nullptr;
    const void *(*class_get_methods)(void *, void **) = nullptr;
    void *(*class_get_fields)(void *, void **) = nullptr;
    const char *(*method_get_name)(const void *) = nullptr;
    uint32_t (*method_get_param_count)(const void *) = nullptr;
    const void *(*method_get_param)(const void *, uint32_t) = nullptr;
    const char *(*method_get_param_name)(const void *, uint32_t) = nullptr;
    const void *(*method_get_return_type)(const void *) = nullptr;
    uint32_t (*method_get_flags)(const void *, uint32_t *) = nullptr;
    const char *(*field_get_name)(void *) = nullptr;
    const void *(*field_get_type)(void *) = nullptr;
    int (*field_get_flags)(void *) = nullptr;
    char *(*type_get_name)(const void *) = nullptr;
    void (*free)(void *) = nullptr;
    void *(*class_from_name)(const void *, const char *, const char *) = nullptr;
    void *(*field_get_from_name)(void *, const char *) = nullptr;
    void (*field_static_get_value)(void *, void *) = nullptr;
    void *(*string_new)(const char *) = nullptr;
    void *(*runtime_invoke)(const void *, void *, void **, void **) = nullptr;
};

Il2Cpp gApi;
constexpr uint32_t kMethodStatic = 0x10;
constexpr int kFieldStatic = 0x10;

template<typename T>
bool load(void *handle, const char *name, T &out) {
    void *p = xdl_sym(handle, name, nullptr);
    if (!p) p = xdl_dsym(handle, name, nullptr);
    out = reinterpret_cast<T>(p);
    return p != nullptr;
}

bool loadApi(void *h) {
    bool ok = true;
    ok &= load(h, "il2cpp_domain_get", gApi.domain_get);
    ok &= load(h, "il2cpp_thread_attach", gApi.thread_attach);
    ok &= load(h, "il2cpp_domain_get_assemblies", gApi.domain_get_assemblies);
    ok &= load(h, "il2cpp_assembly_get_image", gApi.assembly_get_image);
    ok &= load(h, "il2cpp_image_get_name", gApi.image_get_name);
    ok &= load(h, "il2cpp_image_get_class_count", gApi.image_get_class_count);
    ok &= load(h, "il2cpp_image_get_class", gApi.image_get_class);
    ok &= load(h, "il2cpp_class_get_name", gApi.class_get_name);
    ok &= load(h, "il2cpp_class_get_namespace", gApi.class_get_namespace);
    ok &= load(h, "il2cpp_class_get_parent", gApi.class_get_parent);
    ok &= load(h, "il2cpp_class_get_methods", gApi.class_get_methods);
    ok &= load(h, "il2cpp_class_get_fields", gApi.class_get_fields);
    ok &= load(h, "il2cpp_method_get_name", gApi.method_get_name);
    ok &= load(h, "il2cpp_method_get_param_count", gApi.method_get_param_count);
    ok &= load(h, "il2cpp_method_get_param", gApi.method_get_param);
    ok &= load(h, "il2cpp_method_get_param_name", gApi.method_get_param_name);
    ok &= load(h, "il2cpp_method_get_return_type", gApi.method_get_return_type);
    ok &= load(h, "il2cpp_method_get_flags", gApi.method_get_flags);
    ok &= load(h, "il2cpp_field_get_name", gApi.field_get_name);
    ok &= load(h, "il2cpp_field_get_type", gApi.field_get_type);
    ok &= load(h, "il2cpp_field_get_flags", gApi.field_get_flags);
    ok &= load(h, "il2cpp_type_get_name", gApi.type_get_name);
    load(h, "il2cpp_free", gApi.free);
    ok &= load(h, "il2cpp_class_from_name", gApi.class_from_name);
    ok &= load(h, "il2cpp_class_get_field_from_name", gApi.field_get_from_name);
    ok &= load(h, "il2cpp_field_static_get_value", gApi.field_static_get_value);
    ok &= load(h, "il2cpp_string_new", gApi.string_new);
    ok &= load(h, "il2cpp_runtime_invoke", gApi.runtime_invoke);
    return ok;
}

std::string typeName(const void *type) {
    if (!type) return "?";
    char *n = gApi.type_get_name(type);
    if (!n) return "?";
    std::string s(n);
    if (gApi.free) gApi.free(n);
    return s;
}

bool containsAny(const char *s, std::initializer_list<const char *> words) {
    if (!s) return false;
    std::string lower(s);
    for (char &c : lower) c = (char) std::tolower((unsigned char) c);
    for (const char *w : words) {
        if (lower.find(w) != std::string::npos) return true;
    }
    return false;
}

bool containsChat(const char *s) {
    return containsAny(s, {"chat"});
}

std::string signature(const void *m) {
    uint32_t iflags = 0;
    bool isStatic = gApi.method_get_flags(m, &iflags) & kMethodStatic;
    std::string out = isStatic ? "static " : "";
    out += typeName(gApi.method_get_return_type(m)) + " " + gApi.method_get_name(m) + "(";
    uint32_t n = gApi.method_get_param_count(m);
    for (uint32_t i = 0; i < n; i++) {
        if (i) out += ", ";
        const char *pn = gApi.method_get_param_name(m, i);
        out += typeName(gApi.method_get_param(m, i)) + " " + (pn ? pn : "");
    }
    return out + ")";
}

bool takesChatTypes(const void *m) {
    uint32_t n = gApi.method_get_param_count(m);
    for (uint32_t i = 0; i < n; i++) {
        std::string t = typeName(gApi.method_get_param(m, i));
        if (t.find("CChatTextWrapper") != std::string::npos || t.find("CHAT_BOX_CHANNEL") != std::string::npos ||
            t.find("ChatBoxChannel") != std::string::npos) {
            return true;
        }
    }
    return false;
}

std::string className(void *klass) {
    const char *ns = gApi.class_get_namespace(klass);
    return std::string(ns && *ns ? std::string(ns) + "." : "") + gApi.class_get_name(klass);
}

void dumpClass(void *klass, std::string &out) {
    const char *ns = gApi.class_get_namespace(klass);
    out += "class ";
    if (ns && *ns) out += std::string(ns) + ".";
    out += gApi.class_get_name(klass);
    void *parent = gApi.class_get_parent(klass);
    if (parent) out += std::string(" : ") + gApi.class_get_name(parent);
    out += "\n";
    void *iter = nullptr;
    while (void *f = gApi.class_get_fields(klass, &iter)) {
        out += (gApi.field_get_flags(f) & kFieldStatic) ? "  static field " : "  field ";
        out += typeName(gApi.field_get_type(f)) + " " + gApi.field_get_name(f) + "\n";
    }
    iter = nullptr;
    while (const void *m = gApi.class_get_methods(klass, &iter)) {
        uint32_t iflags = 0;
        bool isStatic = gApi.method_get_flags(m, &iflags) & kMethodStatic;
        out += isStatic ? "  static " : "  ";
        out += typeName(gApi.method_get_return_type(m)) + " " + gApi.method_get_name(m) + "(";
        uint32_t n = gApi.method_get_param_count(m);
        for (uint32_t i = 0; i < n; i++) {
            if (i) out += ", ";
            const char *pn = gApi.method_get_param_name(m, i);
            out += typeName(gApi.method_get_param(m, i)) + " " + (pn ? pn : "");
        }
        out += ")\n";
    }
}

void dumpChat(void *domain) {
    size_t count = 0;
    const void **assemblies = gApi.domain_get_assemblies(domain, &count);
    std::string full, mentions, takers, textMethods;
    int classes = 0;
    for (size_t a = 0; a < count; a++) {
        const void *image = gApi.assembly_get_image(assemblies[a]);
        const char *imageName = gApi.image_get_name(image);
        if (!imageName || std::string(imageName).rfind("Assembly-CSharp", 0) != 0) continue;
        size_t n = gApi.image_get_class_count(image);
        for (size_t i = 0; i < n; i++) {
            void *klass = gApi.image_get_class(image, i);
            if (!klass) continue;
            std::string cls = className(klass);
            bool core = cls == "CGame" || cls == "NetworkManager" || cls == "CController";
            void *it = nullptr;
            while (const void *m = gApi.class_get_methods(klass, &it)) {
                if (takesChatTypes(m)) takers += cls + " :: " + signature(m) + "\n";
                if (core && containsAny(gApi.method_get_name(m), {"text", "message", "msg", "log", "say", "whisper", "shout"})) {
                    textMethods += cls + " :: " + signature(m) + "\n";
                }
            }
            if (cls == "CInGameTextBox") {
                dumpClass(klass, full);
                full += "\n";
                classes++;
                continue;
            }
            if (containsChat(gApi.class_get_name(klass)) || containsChat(gApi.class_get_namespace(klass))) {
                dumpClass(klass, full);
                full += "\n";
                classes++;
                continue;
            }
            std::string hits;
            void *iter = nullptr;
            while (const void *m = gApi.class_get_methods(klass, &iter)) {
                if (containsChat(gApi.method_get_name(m))) hits += std::string("  method ") + gApi.method_get_name(m) + "\n";
            }
            iter = nullptr;
            while (void *f = gApi.class_get_fields(klass, &iter)) {
                if (containsChat(gApi.field_get_name(f))) {
                    hits += "  field " + typeName(gApi.field_get_type(f)) + " " + gApi.field_get_name(f) + "\n";
                }
            }
            if (!hits.empty()) {
                const char *ns = gApi.class_get_namespace(klass);
                mentions += std::string("in ") + (ns && *ns ? std::string(ns) + "." : "") +
                            gApi.class_get_name(klass) + "\n" + hits;
            }
        }
    }
    std::string text = "# ShaderFx chat dump (read-only listing of the game's chat code)\n\n"
                       "## Chat classes\n\n" + full +
                       "## Methods taking a chat line or channel\n\n" + takers +
                       "\n## Text/message methods in CGame, NetworkManager, CController\n\n" + textMethods +
                       "\n## Other chat mentions\n\n" + mentions;
    writeFile(path("chat_dump.txt"), text);
    LOGI("chat dump written: %d chat classes (Download/ShaderFx/chat_dump.txt)", classes);
}


void noOpInstance(void *, const void *) {
}

void *followBranch(void *p) {
    for (int i = 0; p && i < 4; i++) {
        uint32_t insn = *reinterpret_cast<const uint32_t *>(p);
        if ((insn & 0xFC000000u) != 0x14000000u) break;
        int64_t offset = (int64_t) ((int32_t) (insn << 6) >> 6) * 4;
        p = reinterpret_cast<char *>(p) + offset;
    }
    return p;
}

void disableCheatDetectors(void *domain) {
    size_t count = 0;
    const void **assemblies = gApi.domain_get_assemblies(domain, &count);
    int hooked = 0;
    for (size_t a = 0; a < count; a++) {
        const void *image = gApi.assembly_get_image(assemblies[a]);
        const char *imageName = gApi.image_get_name(image);
        if (!imageName || strcmp(imageName, "ACTk.Runtime.dll") != 0) continue;
        size_t n = gApi.image_get_class_count(image);
        for (size_t i = 0; i < n; i++) {
            void *klass = gApi.image_get_class(image, i);
            if (!klass) continue;
            const char *ns = gApi.class_get_namespace(klass);
            if (!ns || strcmp(ns, "CodeStage.AntiCheat.Detectors") != 0) continue;
            void *it = nullptr;
            while (const void *m = gApi.class_get_methods(klass, &it)) {
                uint32_t iflags = 0;
                bool isStatic = gApi.method_get_flags(m, &iflags) & kMethodStatic;
                const char *name = gApi.method_get_name(m);
                if (isStatic || gApi.method_get_param_count(m) != 0) continue;
                if (strcmp(name, "InvokeCheatingDetectedEvent") != 0 && strcmp(name, "StartDetectionAutomatically") != 0) {
                    continue;
                }
                void *code = *reinterpret_cast<void *const *>(m);
                void *orig = nullptr;
                if (code && hookFunction(followBranch(code), (void *) noOpInstance, &orig, name)) hooked++;
            }
        }
    }
    LOGI("%d methods disabled", hooked);
}


struct Line {
    std::string name, text, channel;
};

std::mutex gQueueLock;
std::deque<Line> gQueue;
std::atomic<bool> gQueued{false};
std::atomic<bool> gReady{false};
std::mutex gStatusLock;
std::string gStatus = "starting";

const void *gAddLine = nullptr;
void *gChannelClass = nullptr;
int gFailures = 0;
void (*orig_ControllerUpdate)(void *, const void *) = nullptr;

void setStatus(const std::string &s) {
    std::lock_guard<std::mutex> g(gStatusLock);
    gStatus = s;
}

void disable(const std::string &why) {
    gReady = false;
    setStatus("off: " + why);
    LOGW("chat bridge off: %s", why.c_str());
}

const void *findMethod(void *klass, const char *name, std::initializer_list<const char *> types) {
    void *iter = nullptr;
    while (const void *m = gApi.class_get_methods(klass, &iter)) {
        if (strcmp(gApi.method_get_name(m), name) != 0) continue;
        if (gApi.method_get_param_count(m) != types.size()) continue;
        uint32_t i = 0;
        bool match = true;
        for (const char *t : types) {
            if (typeName(gApi.method_get_param(m, i++)) != t) {
                match = false;
                break;
            }
        }
        if (match) return m;
    }
    return nullptr;
}

int channelValue(const std::string &name) {
    std::string field = "HW_CHAT_BOX_CHANNEL_" + name;
    void *f = gApi.field_get_from_name(gChannelClass, field.c_str());
    if (!f) return -1;
    int32_t value = -1;
    gApi.field_static_get_value(f, &value);
    return value;
}

std::string plain(std::string s, size_t max) {
    for (char &c : s) {
        if (c == '\n' || c == '\r') c = ' ';
    }
    if (s.size() > max) s = s.substr(0, max - 3) + "...";
    return s;
}

void drainQueue(void *controller) {
    for (int n = 0; n < 3; n++) {
        Line line;
        {
            std::lock_guard<std::mutex> g(gQueueLock);
            if (gQueue.empty()) {
                gQueued = false;
                return;
            }
            line = gQueue.front();
            gQueue.pop_front();
        }
        int32_t channel = channelValue(line.channel);
        if (channel < 0) channel = channelValue("SYSTEM");
        if (channel < 0) {
            disable("chat channel values not found");
            return;
        }
        int32_t textId = 0;
        void *args[4] = {gApi.string_new(plain(line.name, 40).c_str()), gApi.string_new(plain(line.text, 600).c_str()),
                         &channel, &textId};
        void *exception = nullptr;
        gApi.runtime_invoke(gAddLine, controller, args, &exception);
        if (exception) {
            if (++gFailures >= 10) disable("AddLine raised errors 10 times in a row");
            else LOGW("chat bridge: AddLine raised an error (%d)", gFailures);
        } else {
            gFailures = 0;
        }
    }
}

void my_ControllerUpdate(void *self, const void *method) {
    orig_ControllerUpdate(self, method);
    if (gQueued.load() && gReady.load() && self) drainQueue(self);
}

void setUpBridge(void *domain) {
    size_t count = 0;
    const void **assemblies = gApi.domain_get_assemblies(domain, &count);
    const void *game = nullptr;
    for (size_t a = 0; a < count && !game; a++) {
        const void *image = gApi.assembly_get_image(assemblies[a]);
        const char *name = gApi.image_get_name(image);
        if (name && strcmp(name, "Assembly-CSharp.dll") == 0) game = image;
    }
    if (!game) return disable("game assembly not found");
    void *controller = gApi.class_from_name(game, "", "CController");
    gChannelClass = gApi.class_from_name(game, "", "HW_CHAT_BOX_CHANNEL");
    if (!controller || !gChannelClass) return disable("CController or HW_CHAT_BOX_CHANNEL not found (game update?)");
    gAddLine = findMethod(controller, "AddLine", {"System.String", "System.String", "HW_CHAT_BOX_CHANNEL", "System.Int32"});
    if (!gAddLine) return disable("CController.AddLine(string, string, channel, int) not found (game update?)");
    if (channelValue("SYSTEM") < 0) return disable("HW_CHAT_BOX_CHANNEL_SYSTEM not found (game update?)");
    const void *update = findMethod(controller, "Update", {});
    void *code = update ? *reinterpret_cast<void *const *>(update) : nullptr;
    if (!code) return disable("CController.Update not found (game update?)");
    if (!hookFunction(code, (void *) my_ControllerUpdate, (void **) &orig_ControllerUpdate, "CController.Update")) {
        return disable("could not hook CController.Update");
    }
    gReady = true;
    setStatus("ready");
    LOGI("chat bridge ready (CController.AddLine)");
}

static const std::initializer_list<const char *> kAntiCheatWords = {"atak", "codestage", "anticheat", "actk", "obscured"};

void dumpAtak(void *domain) {
    size_t count = 0;
    const void **assemblies = gApi.domain_get_assemblies(domain, &count);
    std::string out = "# ShaderFx name search\n\n";
    std::string actk;
    int classes = 0;
    for (size_t a = 0; a < count; a++) {
        const void *image = gApi.assembly_get_image(assemblies[a]);
        const char *imageName = gApi.image_get_name(image);
        size_t n = gApi.image_get_class_count(image);
        for (size_t i = 0; i < n; i++) {
            void *klass = gApi.image_get_class(image, i);
            if (!klass) continue;
            std::string cls = className(klass);
            if (cls.rfind("CodeStage.AntiCheat.", 0) == 0) {
                dumpClass(klass, actk);
                actk += "\n";
            }
            bool classHit = containsAny(cls.c_str(), kAntiCheatWords);
            std::string hits;
            void *it = nullptr;
            while (const void *m = gApi.class_get_methods(klass, &it)) {
                if (containsAny(gApi.method_get_name(m), kAntiCheatWords)) hits += "  method " + signature(m) + "\n";
            }
            it = nullptr;
            while (void *f = gApi.class_get_fields(klass, &it)) {
                if (containsAny(gApi.field_get_name(f), kAntiCheatWords)) {
                    hits += "  field " + typeName(gApi.field_get_type(f)) + " " + gApi.field_get_name(f) + "\n";
                }
            }
            if (classHit || !hits.empty()) {
                out += std::string("[") + (imageName ? imageName : "?") + "] " + cls + (classHit ? " (class name matches)" : "") + "\n" + hits;
                classes++;
            }
        }
    }
    writeFile(path("atak_dump.txt"), out);
    writeFile(path("actk_dump.txt"), "# ShaderFx: every member of CodeStage\n\n" + actk);
    LOGI("atak search written: %d matching classes (Download/ShaderFx/atak_dump.txt)", classes);
}

void *chatThread(void *) {
    void *handle = nullptr;
    for (int i = 0; i < 240 && !handle; i++) {
        handle = xdl_open("libil2cpp.so", XDL_DEFAULT);
        if (!handle) usleep(250 * 1000);
    }
    if (!handle || !loadApi(handle)) {
        disable("il2cpp API not available");
        return nullptr;
    }
    if (!config().unityTweaks) {
        disable("needs Unity engine tweaks on (Graphics tab)");
        return nullptr;
    }
    for (int i = 0; i < 600 && !unityScriptsRunning(); i++) usleep(250 * 1000);
    if (!unityScriptsRunning()) {
        disable("game scripts never started");
        return nullptr;
    }
    sleep(5);
    void *domain = gApi.domain_get();
    if (!domain) {
        disable("no il2cpp domain");
        return nullptr;
    }
    gApi.thread_attach(domain);
    disableCheatDetectors(domain);
    setUpBridge(domain);
    if (mtimeOf(path("dump_chat")) >= 0) dumpChat(domain);
    if (mtimeOf(path("dump_atak")) >= 0) dumpAtak(domain);
    return nullptr;
}

}

void startChatBridge() {
    pthread_t thread;
    if (pthread_create(&thread, nullptr, chatThread, nullptr) == 0) pthread_detach(thread);
}

void queueChatLine(const std::string &name, const std::string &text, const std::string &channel) {
    if (!gReady.load()) return;
    std::lock_guard<std::mutex> g(gQueueLock);
    if (gQueue.size() >= 50) gQueue.pop_front();
    gQueue.push_back({name, text, channel});
    gQueued = true;
}

std::string chatBridgeStatus() {
    std::lock_guard<std::mutex> g(gStatusLock);
    return gStatus;
}

}
