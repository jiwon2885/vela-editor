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

// All registered video effects, in UI order: the built-ins, then plug-in effects
// (types "plugin:<id>", see vela/media/Plugins.h) in registration order. The list only
// grows, and only at startup (plug-ins are loaded before any rendering starts); entries
// never move, so references and findEffect() pointers stay valid.
const std::vector<EffectSpec>& videoEffects();
const EffectSpec* findEffect(const std::string& type);
// A new effect instance with default parameter values (type must be registered).
Effect makeEffect(const std::string& type);
// Applies `e` to `img` in place. `t` is the clip-local time used for keyframed params;
// `mediaTime` is the source-media time shown at `t` (differs from t for retimed clips;
// stabilization data is indexed by it). Unknown or disabled effects leave the image
// unchanged (a missing plug-in is reported once on stderr). May set img.hasAlpha.
void applyEffect(const Effect& e, Image& img, Ticks t);
void applyEffect(const Effect& e, Image& img, Ticks t, Ticks mediaTime);
void applyEffects(const std::vector<Effect>& effects, Image& img, Ticks t);
void applyEffects(const std::vector<Effect>& effects, Image& img, Ticks t, Ticks mediaTime);

// ---- Curves ("curves" effect) -------------------------------------------------------
// Control points of one curve, x and y in 0..1. The curve is a monotone cubic through the
// points (Fritsch-Carlson / PCHIP: no overshoot between points, so a monotone set of
// points gives a monotone curve); outside the first/last point it is constant.
struct CurvePoint {
    double x = 0, y = 0;
    bool operator==(const CurvePoint&) const = default;
};
using Curve = std::vector<CurvePoint>;
// Master curve (applied to R, G and B first) and per-channel curves (applied after it).
// An empty curve is the identity. Stored in Effect::data as compact JSON:
//   {"m":[[0,0],[0.5,0.6],[1,1]],"r":[[0,0],[1,1]]}   (absent channel = identity)
struct CurveSet {
    Curve master, red, green, blue;
    bool operator==(const CurveSet&) const = default;
};
inline constexpr int kMaxCurvePoints = 16;
// Parses Effect::data. Empty data is the identity set (true). Malformed data returns
// false (the effect then renders as the identity). Points are sorted by x, clamped to
// 0..1, deduplicated (points closer than 1/255 in x keep the later one), at most
// kMaxCurvePoints per curve.
bool parseCurves(const std::string& data, CurveSet& out);
// Compact JSON for Effect::data (values rounded to 4 decimals; identity curves omitted).
std::string curvesToJson(const CurveSet& set);
// Normalises one curve like parseCurves does.
Curve normalizeCurve(Curve c);
// Evaluates a (normalised) curve at x in 0..1; identity for fewer than one point.
double evalCurve(const Curve& c, double x);
// True when the curve maps every 8-bit value to itself.
bool isIdentityCurve(const Curve& c);
// Video effect types used anywhere in the project (sequences and compound definitions)
// that are not registered here, e.g. plug-ins that are not installed. Sorted, unique.
std::vector<std::string> unknownVideoEffectTypes(const Project& project);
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
