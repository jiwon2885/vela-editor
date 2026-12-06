// Project persistence: versioned JSON (.vela), atomic save, media path resolution.
#pragma once

#include "vela/core/Model.h"

#include <filesystem>
#include <string>

namespace vela {

struct IOResult {
    bool ok = true;
    std::string error;
    explicit operator bool() const { return ok; }
};

std::string projectToJson(const Project& p, const std::filesystem::path& projectFile = {});
IOResult projectFromJson(const std::string& json, Project& out, const std::filesystem::path& projectFile = {});

// Writes to a temporary file in the same directory, flushes it, then atomically
// replaces the destination. A crash mid-save never corrupts the previous file.
IOResult saveProject(const Project& p, const std::filesystem::path& file);
// Loads and resolves media paths: absolute path first, then the path relative to the
// project file (supports moving a project folder together with its media).
IOResult loadProject(const std::filesystem::path& file, Project& out);

// Effect chains (user effect presets): {"format":"vela.effects","version":1,"video":[...],
// "audio":[...]} with the same effect representation as project files.
std::string effectChainToJson(const std::vector<Effect>& video, const std::vector<Effect>& audio);
IOResult effectChainFromJson(const std::string& json, std::vector<Effect>& video, std::vector<Effect>& audio);

// Atomic file write used by save/autosave.
IOResult writeFileAtomic(const std::filesystem::path& file, const std::string& data);

// UTF-8 std::string <-> filesystem::path helpers (Windows paths are UTF-16 natively).
std::filesystem::path pathFromUtf8(const std::string& s);
std::string pathToUtf8(const std::filesystem::path& p);

}  // namespace vela
