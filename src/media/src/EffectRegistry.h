// Internal (vela_media only): registration of externally implemented video effects.
#pragma once

#include "vela/media/Effects.h"
#include "vela/media/PluginApi.h"

#include <string>

namespace vela::detail {

struct ExternalEffect {
    VelaApplyFn apply = nullptr;
    void* userData = nullptr;
};

// Appends `spec` (type must be new) with its implementation. Not thread-safe: startup only.
bool registerExternalEffect(const EffectSpec& spec, ExternalEffect fx, std::string* error);

}  // namespace vela::detail
