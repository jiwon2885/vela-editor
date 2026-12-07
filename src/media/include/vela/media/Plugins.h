// Loading video effect plug-ins (C ABI in vela/media/PluginApi.h; docs/plugins.md).
//
// Plug-ins are loaded once at startup, on the main thread, before any renderer runs:
// registration appends to the effect registry (Effects.h), which is not synchronised for
// concurrent growth. Libraries are never unloaded (their functions stay callable for the
// whole process lifetime).
#pragma once

#include "vela/media/PluginApi.h"

#include <string>
#include <vector>

namespace vela {

struct LoadedPlugin {
    std::string file;                 // library path (UTF-8)
    std::string name;                 // VelaPluginInfo::name
    std::vector<std::string> types;   // registered effect types ("plugin:<id>")
};

struct PluginLoadReport {
    std::vector<LoadedPlugin> loaded;
    std::vector<std::string> errors;  // one human-readable line per problem (file: reason)
};

// Platform file name suffix of plug-in libraries: ".dll", ".dylib" or ".so".
const char* pluginSuffix();
// Loads one library. Effects whose id is invalid or already registered are skipped with
// an error; the rest are registered. Returns false if nothing was registered.
bool loadPlugin(const std::string& utf8Path, PluginLoadReport& report);
// Loads every library with a plug-in suffix in `utf8Dir` (not recursive, sorted by name so
// registration order is stable). A missing folder is not an error.
void loadPluginsFrom(const std::string& utf8Dir, PluginLoadReport& report);
// Folder of the running executable (UTF-8; empty if unknown). Hosts without Qt use it to
// find "<exe dir>/plugins".
std::string executableDirectory();
// Every plug-in loaded so far in this process.
std::vector<LoadedPlugin> loadedPlugins();

// Registers an effect implemented by a C function (used by loadPlugin; also usable by an
// application that links an effect statically). `desc` and its arrays must outlive the
// process. Returns the effect type, or an empty string with `error` set.
std::string registerPluginEffect(const VelaEffectDesc& desc, std::string* error = nullptr);

}  // namespace vela
