// Video effects (CPU, RGBA8) applied per clip before compositing, and video scopes.
//
// Effects are pure functions of (image, parameters at clip-local time) so preview and
// export produce identical results. Each registered effect declares its parameters so
// the Inspector can build controls generically.
#pragma once

#include "vela/core/Model.h"
#include "vela/media/Media.h"

#include <string>
#include <vector>

namespace vela {

struct EffectParamSpec {
    std::string name;   // key in Effect::params
    std::string label;  // UI label
    double min = 0, max = 1, def = 0;
};

struct EffectSpec {
    std::string type;      // stable id stored in projects, e.g. "color"
    std::string name;      // UI name
    std::string category;  // "Color", "Blur", "Keying", "Stylize", "Transform"
    std::vector<EffectParamSpec> params;
    bool needsData = false;  // e.g. LUT needs a file path in Effect::data
};

// All registered video effects, in UI order.
const std::vector<EffectSpec>& videoEffects();
const EffectSpec* findEffect(const std::string& type);
// A new effect instance with default parameter values (type must be registered).
Effect makeEffect(const std::string& type);
// Applies `e` to `img` in place. `t` is the clip-local time used for keyframed params.
// Unknown or disabled effects leave the image unchanged. May set img.hasAlpha.
void applyEffect(const Effect& e, Image& img, Ticks t);
void applyEffects(const std::vector<Effect>& effects, Image& img, Ticks t);
// Frees cached working buffers (blur scratch, up to 128 MB) e.g. when a project closes.
void releaseEffectCaches();

// ---- Scopes -------------------------------------------------------------------------
enum class ScopeType { Histogram, Waveform, Vectorscope, RGBParade };
// Renders the scope of `src` into an RGBA image of size w x h (dark background).
Image renderScope(const Image& src, ScopeType type, int w, int h);

// ---- LUT ------------------------------------------------------------------------------
// Parses an Adobe/Resolve .cube 3D LUT. Returns false with a message on error.
struct Lut3D {
    int size = 0;
    std::vector<float> rgb;  // size^3 * 3, red fastest
    float domainMin[3] = {0, 0, 0};
    float domainMax[3] = {1, 1, 1};
};
bool loadCubeLut(const std::string& utf8Path, Lut3D& out, std::string* error = nullptr);

}  // namespace vela
