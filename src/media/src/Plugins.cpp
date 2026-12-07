// Plug-in loading (LoadLibraryW / dlopen) and registration into the effect registry.
#include "vela/media/Plugins.h"

#include "EffectRegistry.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <mutex>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <limits.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace vela {

namespace {

namespace fs = std::filesystem;

fs::path utf8Path(const std::string& s) { return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size())); }
std::string pathUtf8(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

std::mutex& pluginsMutex() {
    static std::mutex m;
    return m;
}
std::vector<LoadedPlugin>& pluginList() {
    static std::vector<LoadedPlugin> v;
    return v;
}

bool validId(const char* s, size_t maxLen, bool allowDotDash) {
    if (!s) return false;
    const size_t n = std::strlen(s);
    if (n == 0 || n > maxLen) return false;
    for (size_t i = 0; i < n; ++i) {
        const char c = s[i];
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
                        (allowDotDash && (c == '.' || c == '-')) || (!allowDotDash && c >= 'A' && c <= 'Z');
        if (!ok) return false;
    }
    return true;
}

// Opens a library and returns its entry point, or null with `error` set. The handle is
// intentionally never closed: registered effects call into it until the process exits.
VelaPluginEntryFn openLibrary(const std::string& path, std::string& error) {
#ifdef _WIN32
    const std::wstring w = utf8Path(path).wstring();
    // LOAD_WITH_ALTERED_SEARCH_PATH: the plug-in's own folder is searched for its dependencies.
    // A damaged or foreign file must fail quietly: without SEM_FAILCRITICALERRORS Windows
    // shows a modal "Bad Image" message box (which would block a headless process).
    DWORD oldMode = 0;
    SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &oldMode);
    HMODULE h = LoadLibraryExW(w.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    const DWORD loadError = h ? 0 : GetLastError();
    SetThreadErrorMode(oldMode, nullptr);
    if (!h) {
        error = "cannot load the library (Windows error " + std::to_string(loadError) + ")";
        return nullptr;
    }
    auto fn = reinterpret_cast<VelaPluginEntryFn>(reinterpret_cast<void*>(GetProcAddress(h, VELA_PLUGIN_ENTRY_NAME)));
    if (!fn) {
        error = std::string("the library does not export ") + VELA_PLUGIN_ENTRY_NAME;
        FreeLibrary(h);  // not a plug-in: nothing references it
    }
    return fn;
#else
    void* h = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        const char* e = dlerror();
        error = std::string("cannot load the library: ") + (e ? e : "unknown error");
        return nullptr;
    }
    auto fn = reinterpret_cast<VelaPluginEntryFn>(dlsym(h, VELA_PLUGIN_ENTRY_NAME));
    if (!fn) {
        error = std::string("the library does not export ") + VELA_PLUGIN_ENTRY_NAME;
        dlclose(h);
    }
    return fn;
#endif
}

}  // namespace

const char* pluginSuffix() {
#if defined(_WIN32)
    return ".dll";
#elif defined(__APPLE__)
    return ".dylib";
#else
    return ".so";
#endif
}

std::string registerPluginEffect(const VelaEffectDesc& d, std::string* error) {
    auto fail = [&](const std::string& m) {
        if (error) *error = m;
        return std::string();
    };
    // Fields up to and including user_data are required (API version 1).
    if (d.struct_size < sizeof(VelaEffectDesc)) return fail("effect description is too small (struct_size)");
    if (!validId(d.id, 64, true)) return fail("invalid effect id (use 1-64 characters a-z 0-9 . _ -)");
    const std::string id = d.id;
    if (!d.name || !*d.name) return fail("effect '" + id + "' has no name");
    if (!d.apply) return fail("effect '" + id + "' has no apply function");
    if (d.param_count > 64) return fail("effect '" + id + "' has too many parameters");
    if (d.param_count && !d.params) return fail("effect '" + id + "' has no parameter array");
    EffectSpec spec;
    spec.type = "plugin:" + id;
    spec.name = d.name;
    spec.category = d.category && *d.category ? d.category : "Plug-ins";
    for (uint32_t i = 0; i < d.param_count; ++i) {
        const VelaParamSpec& p = d.params[i];
        if (!validId(p.name, 64, false)) return fail("effect '" + id + "': invalid parameter name");
        if (!(std::isfinite(p.min) && std::isfinite(p.max) && std::isfinite(p.def)) || !(p.min < p.max) || p.def < p.min ||
            p.def > p.max)
            return fail("effect '" + id + "': parameter '" + p.name + "' needs min < max and min <= default <= max");
        for (const auto& q : spec.params)
            if (q.name == p.name) return fail("effect '" + id + "': duplicate parameter '" + q.name + "'");
        spec.params.push_back({p.name, p.label && *p.label ? p.label : p.name, p.min, p.max, p.def});
    }
    std::string err;
    if (!detail::registerExternalEffect(spec, {d.apply, d.user_data}, &err)) return fail("effect '" + id + "': " + err);
    return spec.type;
}

bool loadPlugin(const std::string& path, PluginLoadReport& report) {
    std::lock_guard l(pluginsMutex());
    for (const auto& p : pluginList())
        if (p.file == path) {
            report.errors.push_back(path + ": already loaded");
            return false;
        }
    std::string err;
    VelaPluginEntryFn entry = openLibrary(path, err);
    if (!entry) {
        report.errors.push_back(path + ": " + err);
        return false;
    }
    const VelaPluginInfo* info = entry(VELA_PLUGIN_API_VERSION);
    if (!info) {
        report.errors.push_back(path + ": the plug-in does not support this version of Vela (API " +
                                std::to_string(VELA_PLUGIN_API_VERSION) + ")");
        return false;
    }
    if (info->api_version != VELA_PLUGIN_API_VERSION || info->struct_size < sizeof(VelaPluginInfo)) {
        report.errors.push_back(path + ": plug-in API version " + std::to_string(info->api_version) + " is not supported (host " +
                                std::to_string(VELA_PLUGIN_API_VERSION) + ")");
        return false;
    }
    LoadedPlugin lp;
    lp.file = path;
    lp.name = info->name && *info->name ? info->name : pathUtf8(utf8Path(path).stem());
    for (uint32_t i = 0; i < info->effect_count && info->effects; ++i) {
        std::string e;
        const std::string type = registerPluginEffect(info->effects[i], &e);
        if (type.empty()) report.errors.push_back(path + ": " + e);
        else lp.types.push_back(type);
    }
    if (lp.types.empty()) {
        report.errors.push_back(path + ": no effect was registered");
        return false;  // the library stays loaded (it may have run code); nothing refers to it
    }
    pluginList().push_back(lp);
    report.loaded.push_back(std::move(lp));
    return true;
}

void loadPluginsFrom(const std::string& dir, PluginLoadReport& report) {
    std::error_code ec;
    const fs::path d = utf8Path(dir);
    if (!fs::is_directory(d, ec)) return;
    std::vector<fs::path> files;
    for (fs::directory_iterator it(d, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string ext = pathUtf8(it->path().extension());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) { return char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); });
        if (ext == pluginSuffix()) files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    for (const auto& f : files) loadPlugin(pathUtf8(f), report);
}

std::string executableDirectory() {
#if defined(_WIN32)
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), DWORD(buf.size()));
    if (n == 0 || n >= buf.size()) return {};
    buf.resize(n);
    return pathUtf8(fs::path(buf).parent_path());
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return {};
    buf.resize(std::strlen(buf.c_str()));
    std::error_code ec;
    const fs::path p = fs::weakly_canonical(fs::path(buf), ec);
    return pathUtf8((ec ? fs::path(buf) : p).parent_path());
#else
    char buf[PATH_MAX];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return {};
    return pathUtf8(fs::path(std::string(buf, size_t(n))).parent_path());
#endif
}

std::vector<LoadedPlugin> loadedPlugins() {
    std::lock_guard l(pluginsMutex());
    return pluginList();
}

}  // namespace vela
