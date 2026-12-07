// Video effects (CPU, RGBA8, straight alpha), video scopes and .cube LUT loading.
// See Effects.h for the contract.
//
// Conventions:
//  * Pixels are sRGB-encoded 8-bit; all maths is done in float/double. Operations that
//    are per-channel (color, color-wheels) are baked into 256-entry tables per frame so
//    the per-pixel cost is a few table lookups.
//  * Parameters are evaluated at clip-local time `t` and clamped to their spec range.
//  * Every effect leaves alpha untouched unless it is a keying/transform effect.
//  * Nothing is O(radius) per pixel: blurs are separable running-sum box filters.
//  * Pixel loops run on the shared worker pool split by rows (or columns for vertical
//    passes); each pixel gets exactly the serial arithmetic, so output is thread-count
//    independent.
#include "vela/media/Effects.h"
#include "vela/media/Stabilize.h"

#include "EffectRegistry.h"
#include "Parallel.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <locale>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <unordered_map>

namespace vela {
namespace {

namespace fs = std::filesystem;

constexpr double kLumaR = 0.2126, kLumaG = 0.7152, kLumaB = 0.0722;  // Rec.709

// ---- Small helpers ---------------------------------------------------------------

inline uint8_t toByte(double v255) {
    const double x = v255 + 0.5;
    if (!(x > 0.0)) return 0;  // also catches NaN
    if (x >= 255.0) return 255;
    return static_cast<uint8_t>(x);
}
inline uint8_t toByte(float v255) {
    const float x = v255 + 0.5f;
    if (!(x > 0.f)) return 0;
    if (x >= 255.f) return 255;
    return static_cast<uint8_t>(x);
}

inline double clampD(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

inline float smoothstep(float e0, float e1, float x) {
    if (e1 <= e0) return x < e0 ? 0.f : 1.f;
    float u = (x - e0) / (e1 - e0);
    u = u < 0.f ? 0.f : (u > 1.f ? 1.f : u);
    return u * u * (3.f - 2.f * u);
}

double srgbToLinear(double v) {
    if (v <= 0.04045) return v / 12.92;
    return std::pow((v + 0.055) / 1.055, 2.4);
}
double linearToSrgb(double v) {
    if (v <= 0.0031308) return v * 12.92;
    return 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
}

fs::path utf8ToPath(const std::string& s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

size_t pixelCount(const Image& img) { return size_t(img.width) * size_t(img.height); }

// Calls fn(firstPixel, count) for row-aligned pixel ranges covering the image, in parallel.
template <class F>
void forPixelRanges(size_t pixels, int width, F&& fn) {
    const int rows = width > 0 ? int(pixels / size_t(width)) : 0;
    detail::parallelFor(rows, 8, [&](int y0, int y1) { fn(size_t(y0) * size_t(width), size_t(y1 - y0) * size_t(width)); });
}

// ---- Registry --------------------------------------------------------------------
// Built-ins first, then plug-in effects appended at startup. Capacity is reserved once so
// appending never reallocates: findEffect() pointers and references stay valid.
constexpr size_t kMaxRegisteredEffects = 1024;

std::vector<EffectSpec>& registryStorage() {
    static std::vector<EffectSpec> specs = [] {
        std::vector<EffectSpec> s;
        s.reserve(kMaxRegisteredEffects);
        s.push_back({"color", "Color Adjust", "Color",
                     {{"exposure", "Exposure", -3, 3, 0},
                      {"contrast", "Contrast", -1, 1, 0},
                      {"saturation", "Saturation", 0, 2, 1},
                      {"temperature", "Temperature", -1, 1, 0},
                      {"tint", "Tint", -1, 1, 0},
                      {"brightness", "Brightness", -1, 1, 0}},
                     false});
        s.push_back({"color-wheels", "Color Wheels", "Color",
                     {{"lift_r", "Lift Red", -1, 1, 0},
                      {"lift_g", "Lift Green", -1, 1, 0},
                      {"lift_b", "Lift Blue", -1, 1, 0},
                      {"gamma_r", "Gamma Red", -1, 1, 0},
                      {"gamma_g", "Gamma Green", -1, 1, 0},
                      {"gamma_b", "Gamma Blue", -1, 1, 0},
                      {"gain_r", "Gain Red", -1, 1, 0},
                      {"gain_g", "Gain Green", -1, 1, 0},
                      {"gain_b", "Gain Blue", -1, 1, 0}},
                     false});
        s.push_back({"lut", "LUT", "Color", {{"intensity", "Intensity", 0, 1, 1}}, true});
        s.push_back({"blur", "Gaussian Blur", "Blur", {{"radius", "Radius", 0, 100, 10}}, false});
        s.push_back({"sharpen", "Sharpen", "Blur", {{"amount", "Amount", 0, 2, 0.5}}, false});
        s.push_back({"chroma-key", "Chroma Key", "Keying",
                     {{"key_hue", "Key Hue", 0, 360, 120},
                      {"tolerance", "Tolerance", 0, 1, 0.25},
                      {"softness", "Softness", 0, 1, 0.1},
                      {"spill", "Spill Suppression", 0, 1, 0.5}},
                     false});
        s.push_back({"crop", "Crop", "Transform",
                     {{"left", "Left", 0, 0.5, 0},
                      {"right", "Right", 0, 0.5, 0},
                      {"top", "Top", 0, 0.5, 0},
                      {"bottom", "Bottom", 0, 0.5, 0}},
                     false});
        s.push_back({"flip", "Flip", "Transform",
                     {{"horizontal", "Horizontal", 0, 1, 1}, {"vertical", "Vertical", 0, 1, 0}},
                     false});
        s.push_back({"vignette", "Vignette", "Stylize",
                     {{"amount", "Amount", 0, 1, 0.5}, {"size", "Size", 0, 1, 0.5}},
                     false});
        s.push_back({"black-white", "Black & White", "Stylize", {{"amount", "Amount", 0, 1, 1}}, false});
        // Shape masks: they only produce alpha (outside the shape becomes transparent).
        // Centre in normalised frame units (+y up), size as fractions of the frame width /
        // height, rotation counter-clockwise, feather as a fraction of the frame height.
        const std::vector<EffectParamSpec> maskParams = {{"center_x", "Center X", -1, 1, 0},
                                                         {"center_y", "Center Y", -1, 1, 0},
                                                         {"width", "Width", 0, 2, 0.5},
                                                         {"height", "Height", 0, 2, 0.5},
                                                         {"rotation", "Rotation", -180, 180, 0},
                                                         {"feather", "Feather", 0, 0.5, 0.02},
                                                         {"invert", "Invert", 0, 1, 0}};
        s.push_back({"mask-rect", "Shape Mask (Rectangle)", "Masks", maskParams, false});
        s.push_back({"mask-ellipse", "Shape Mask (Ellipse)", "Masks", maskParams, false});
        // Curves: the control points live in Effect::data (CurveSet JSON, edited with the
        // Inspector's curve editor); `mix` blends the result with the input.
        s.push_back({"curves", "Color Curves", "Color", {{"mix", "Mix", 0, 1, 1}}, false});
        // Secondary correction of one hue range (HSL): centre and half-width of the fully
        // selected range in degrees, a soft falloff beyond it, then hue shift, saturation
        // multiplier and lightness offset weighted by the selection.
        s.push_back({"hue-sat", "Hue/Saturation (Hue Range)", "Color",
                     {{"hue", "Hue", 0, 360, 0},
                      {"range", "Range", 0, 180, 30},
                      {"softness", "Softness", 0, 180, 30},
                      {"hue_shift", "Hue Shift", -180, 180, 0},
                      {"saturation", "Saturation", 0, 2, 1},
                      {"lightness", "Lightness", -1, 1, 0}},
                     false});
        // Stabilization: per-frame motion from an analysis pass in Effect::data
        // (Stabilize.h); the camera path is smoothed and the difference corrected at render.
        s.push_back({"stabilize", "Stabilization", "Transform",
                     {{"smoothness", "Smoothness", 0, 1, 0.5},
                      {"zoom", "Extra Zoom", 0, 1, 0},
                      {"auto_zoom", "Auto Zoom (hide borders)", 0, 1, 1},
                      {"rotation", "Correct Rotation", 0, 1, 1}},
                     false});
        return s;
    }();
    return specs;
}

const std::vector<EffectSpec>& registry() { return registryStorage(); }

// Plug-in (C ABI) implementations by effect type; appended together with the spec.
struct ExternalEntry {
    std::string type;
    detail::ExternalEffect fx;
};
std::vector<ExternalEntry>& externalEffects() {
    static std::vector<ExternalEntry> v = [] {
        std::vector<ExternalEntry> x;
        x.reserve(kMaxRegisteredEffects);
        return x;
    }();
    return v;
}
const detail::ExternalEffect* findExternal(const std::string& type) {
    for (const auto& e : externalEffects())
        if (e.type == type) return &e.fx;
    return nullptr;
}

// A project may use plug-in effects that are not installed here: they render as no-op;
// each missing type is reported once (stderr) so logs explain the difference.
void warnMissingEffect(const std::string& type) {
    static std::mutex m;
    static std::set<std::string> warned;
    std::lock_guard l(m);
    if (warned.size() < 256 && warned.insert(type).second)
        std::fprintf(stderr, "vela: effect '%s' is not installed; it is rendered as no effect\n", type.c_str());
}

// Evaluates parameters of one effect instance at time t, clamped to the spec range.
class Params {
public:
    Params(const Effect& e, const EffectSpec& s, Ticks t) : e_(e), s_(s), t_(t) {}
    double operator()(const char* name) const {
        for (const auto& p : s_.params) {
            if (p.name == name) {
                const double v = e_.param(p.name, t_, p.def);
                if (!std::isfinite(v)) return p.def;
                return clampD(v, p.min, p.max);
            }
        }
        return 0.0;
    }

private:
    const Effect& e_;
    const EffectSpec& s_;
    Ticks t_;
};

// Applies three per-channel byte tables to RGB (alpha untouched).
void applyTables(Image& img, const uint8_t* tr, const uint8_t* tg, const uint8_t* tb) {
    forPixelRanges(pixelCount(img), img.width, [&](size_t first, size_t n) {
        uint8_t* p = img.pixels.data() + first * 4;
        for (size_t i = 0; i < n; ++i, p += 4) {
            p[0] = tr[p[0]];
            p[1] = tg[p[1]];
            p[2] = tb[p[2]];
        }
    });
}

// ---- Color -----------------------------------------------------------------------
// Pipeline per channel: sRGB -> linear, * 2^exposure * white-balance gain, -> sRGB,
// contrast around 0.5, + brightness offset; then (cross-channel) saturation around
// Rec.709 luma. Temperature +1 = warmer (more red, less blue); tint +1 = magenta
// (less green), -1 = green, matching common NLE / grading conventions.
void applyColor(Image& img, const Params& p) {
    const double ev = p("exposure"), con = p("contrast"), sat = p("saturation");
    const double temp = p("temperature"), tint = p("tint"), bri = p("brightness");
    if (ev == 0 && con == 0 && sat == 1 && temp == 0 && tint == 0 && bri == 0) return;

    const double gains[3] = {std::exp2(ev + 0.3 * temp + 0.15 * tint), std::exp2(ev - 0.3 * tint),
                             std::exp2(ev - 0.3 * temp + 0.15 * tint)};
    std::array<std::array<float, 256>, 3> tab{};
    for (int c = 0; c < 3; ++c) {
        for (int i = 0; i < 256; ++i) {
            double v = i / 255.0;
            if (gains[c] != 1.0) v = linearToSrgb(srgbToLinear(v) * gains[c]);
            v = (v - 0.5) * (1.0 + con) + 0.5;
            v += 0.5 * bri;
            tab[size_t(c)][size_t(i)] = static_cast<float>(v * 255.0);
        }
    }
    if (sat == 1.0) {
        std::array<std::array<uint8_t, 256>, 3> bt{};
        for (size_t c = 0; c < 3; ++c)
            for (size_t i = 0; i < 256; ++i) bt[c][i] = toByte(tab[c][i]);
        applyTables(img, bt[0].data(), bt[1].data(), bt[2].data());
        return;
    }
    // out_c = y + (v_c - y) * sat = v_c * sat + y * (1 - sat), with y the Rec.709 luma of
    // the adjusted values; both terms come from per-channel tables.
    std::array<std::array<float, 256>, 3> scaled{};
    std::array<std::array<float, 256>, 3> luma{};
    const double w[3] = {kLumaR, kLumaG, kLumaB};
    for (size_t c = 0; c < 3; ++c)
        for (size_t i = 0; i < 256; ++i) {
            scaled[c][i] = static_cast<float>(tab[c][i] * sat);
            luma[c][i] = static_cast<float>(tab[c][i] * w[c] * (1.0 - sat));
        }
    forPixelRanges(pixelCount(img), img.width, [&](size_t first, size_t n) {
        uint8_t* px = img.pixels.data() + first * 4;
        for (size_t i = 0; i < n; ++i, px += 4) {
            const uint8_t r = px[0], g = px[1], b = px[2];
            const float y = luma[0][r] + luma[1][g] + luma[2][b];
            px[0] = toByte(scaled[0][r] + y);
            px[1] = toByte(scaled[1][g] + y);
            px[2] = toByte(scaled[2][b] + y);
        }
    });
}

// ---- Color wheels ------------------------------------------------------------------
// Per channel (sRGB-encoded, x in 0..1):
//   v = gain' * (x + lift' * (1 - x));   v = max(v, 0) ^ (1 / gamma')
// with lift' = 0.5 * lift, gain' = 1 + gain, gamma' = 2^gamma (gamma +1 brightens mids).
void applyColorWheels(Image& img, const Params& p) {
    const double lift[3] = {p("lift_r"), p("lift_g"), p("lift_b")};
    const double gamma[3] = {p("gamma_r"), p("gamma_g"), p("gamma_b")};
    const double gain[3] = {p("gain_r"), p("gain_g"), p("gain_b")};
    bool identity = true;
    for (int c = 0; c < 3; ++c) identity = identity && lift[c] == 0 && gamma[c] == 0 && gain[c] == 0;
    if (identity) return;

    std::array<std::array<uint8_t, 256>, 3> tab{};
    for (int c = 0; c < 3; ++c) {
        const double L = 0.5 * lift[c], G = 1.0 + gain[c], invGamma = std::exp2(-gamma[c]);
        for (int i = 0; i < 256; ++i) {
            const double x = i / 255.0;
            double v = G * (x + L * (1.0 - x));
            v = std::pow(std::max(v, 0.0), invGamma);
            tab[size_t(c)][size_t(i)] = toByte(v * 255.0);
        }
    }
    applyTables(img, tab[0].data(), tab[1].data(), tab[2].data());
}

// ---- LUT -------------------------------------------------------------------------
// Parsed LUTs are cached by path; an entry is revalidated against the file's size and
// modification time (one stat per application), so editing a LUT on disk is picked up
// but nothing is parsed per frame. Broken files are cached as failures too.
struct LutCacheEntry {
    fs::file_time_type mtime{};
    uintmax_t size = 0;
    std::shared_ptr<const Lut3D> lut;  // null = failed to load
};

std::shared_ptr<const Lut3D> cachedLut(const std::string& path) {
    if (path.empty()) return nullptr;
    std::error_code ec;
    const fs::path fp = utf8ToPath(path);
    const auto mtime = fs::last_write_time(fp, ec);
    if (ec) return nullptr;
    const auto size = fs::file_size(fp, ec);
    if (ec) return nullptr;

    static std::mutex mutex;
    static std::unordered_map<std::string, LutCacheEntry> cache;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = cache.find(path);
    if (it != cache.end() && it->second.mtime == mtime && it->second.size == size) return it->second.lut;
    LutCacheEntry entry;
    entry.mtime = mtime;
    entry.size = size;
    auto lut = std::make_shared<Lut3D>();
    if (loadCubeLut(path, *lut)) entry.lut = std::move(lut);
    cache[path] = entry;
    return entry.lut;
}

void applyLut(Image& img, const Effect& e, const Params& p) {
    const double k = p("intensity");
    if (k <= 0.0) return;
    const auto lutPtr = cachedLut(e.data);
    if (!lutPtr) return;
    const Lut3D& lut = *lutPtr;
    const int N = lut.size;
    if (N < 2 || lut.rgb.size() != size_t(N) * size_t(N) * size_t(N) * 3) return;

    // Per-channel lattice index and fraction for every 8-bit input value.
    // idx holds the channel's lattice offset into `rgb` (already multiplied by its stride).
    std::array<std::array<size_t, 256>, 3> idx{};
    std::array<std::array<float, 256>, 3> frac{};
    const size_t strides[3] = {3, size_t(N) * 3, size_t(N) * size_t(N) * 3};
    for (int c = 0; c < 3; ++c) {
        const double lo = lut.domainMin[c], hi = lut.domainMax[c];
        const double span = hi - lo;
        for (int i = 0; i < 256; ++i) {
            double u = span > 0 ? (i / 255.0 - lo) / span : 0.0;
            u = clampD(u, 0.0, 1.0) * (N - 1);
            int i0 = static_cast<int>(u);
            if (i0 > N - 2) i0 = N - 2;
            idx[size_t(c)][size_t(i)] = size_t(i0) * strides[c];
            frac[size_t(c)][size_t(i)] = static_cast<float>(u - i0);
        }
    }
    const float* L = lut.rgb.data();
    const size_t sR = strides[0], sG = strides[1], sB = strides[2];
    const float kk = static_cast<float>(k);
    forPixelRanges(pixelCount(img), img.width, [&](size_t first, size_t n) {
        uint8_t* px = img.pixels.data() + first * 4;
        for (size_t i = 0; i < n; ++i, px += 4) {
            const float fr = frac[0][px[0]], fg = frac[1][px[1]], fb = frac[2][px[2]];
            const float* b000 = L + idx[0][px[0]] + idx[1][px[1]] + idx[2][px[2]];
            const float* b100 = b000 + sR;
            const float* b010 = b000 + sG;
            const float* b110 = b010 + sR;
            const float* b001 = b000 + sB;
            const float* b101 = b001 + sR;
            const float* b011 = b001 + sG;
            const float* b111 = b011 + sR;
            for (int c = 0; c < 3; ++c) {
                const float c00 = b000[c] + (b100[c] - b000[c]) * fr;
                const float c10 = b010[c] + (b110[c] - b010[c]) * fr;
                const float c01 = b001[c] + (b101[c] - b001[c]) * fr;
                const float c11 = b011[c] + (b111[c] - b011[c]) * fr;
                const float c0 = c00 + (c10 - c00) * fg;
                const float c1 = c01 + (c11 - c01) * fg;
                const float v = (c0 + (c1 - c0) * fb) * 255.f;
                const float src = px[c];
                px[c] = toByte(src + (v - src) * kk);
            }
        }
    });
}

// ---- Blur --------------------------------------------------------------------------
// Interleaved float planes with `nc` channels. Box filters use running sums with
// clamp-to-edge, so the cost per pixel is constant regardless of radius.
void boxBlurH(const float* src, float* dst, int w, int h, int nc, int r) {
    const double inv = 1.0 / (2.0 * r + 1.0);
    detail::parallelFor(h, 4, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const float* s = src + size_t(y) * size_t(w) * size_t(nc);
            float* d = dst + size_t(y) * size_t(w) * size_t(nc);
            double acc[4] = {0, 0, 0, 0};
            for (int k = -r; k <= r; ++k) {
                const int xi = std::clamp(k, 0, w - 1);
                for (int c = 0; c < nc; ++c) acc[c] += s[size_t(xi) * size_t(nc) + size_t(c)];
            }
            for (int x = 0; x < w; ++x) {
                const size_t add = size_t(std::min(x + r + 1, w - 1)) * size_t(nc);
                const size_t sub = size_t(std::max(x - r, 0)) * size_t(nc);
                for (int c = 0; c < nc; ++c) {
                    d[size_t(x) * size_t(nc) + size_t(c)] = static_cast<float>(acc[c] * inv);
                    acc[c] += double(s[add + size_t(c)]) - double(s[sub + size_t(c)]);
                }
            }
        }
    });
}

void boxBlurV(const float* src, float* dst, int w, int h, int nc, int r) {
    const double inv = 1.0 / (2.0 * r + 1.0);
    const size_t rowLen = size_t(w) * size_t(nc);
    // Columns are independent: each range of columns runs its own accumulators.
    detail::parallelFor(int(rowLen), 64, [&](int c0, int c1) {
        const size_t n = size_t(c1 - c0);
        std::vector<double> acc(n, 0.0);
        for (int k = -r; k <= r; ++k) {
            const float* s = src + size_t(std::clamp(k, 0, h - 1)) * rowLen + size_t(c0);
            for (size_t i = 0; i < n; ++i) acc[i] += s[i];
        }
        for (int y = 0; y < h; ++y) {
            float* d = dst + size_t(y) * rowLen + size_t(c0);
            const float* add = src + size_t(std::min(y + r + 1, h - 1)) * rowLen + size_t(c0);
            const float* sub = src + size_t(std::max(y - r, 0)) * rowLen + size_t(c0);
            for (size_t i = 0; i < n; ++i) {
                d[i] = static_cast<float>(acc[i] * inv);
                acc[i] += double(add[i]) - double(sub[i]);
            }
        }
    });
}

// Radii of three successive box filters approximating a Gaussian of `sigma`
// (W. Jarosz / I. Kutskir "boxes for gauss").
std::array<int, 3> boxRadiiForSigma(double sigma) {
    constexpr int n = 3;
    const double s2 = sigma * sigma;
    const double wIdeal = std::sqrt(12.0 * s2 / n + 1.0);
    int wl = static_cast<int>(std::floor(wIdeal));
    if (wl % 2 == 0) --wl;
    const int wu = wl + 2;
    const double mIdeal = (12.0 * s2 - n * wl * wl - 4.0 * n * wl - 3.0 * n) / (-4.0 * wl - 4.0);
    const long m = std::lround(mIdeal);
    std::array<int, 3> r{};
    for (int i = 0; i < n; ++i) r[size_t(i)] = ((i < m ? wl : wu) - 1) / 2;
    return r;
}

// Float working buffers of the blurs, recycled between frames: a fresh multi-megabyte
// allocation per frame costs its zero fill and page faults (measured ~30 % of a 1080p
// blur). At most kMaxRetained bytes stay cached when no blur runs (bounded memory).
class FloatScratch {
public:
    FloatScratch() = default;
    FloatScratch(const FloatScratch&) = delete;
    FloatScratch& operator=(const FloatScratch&) = delete;
    ~FloatScratch() {
        if (v.capacity() * sizeof(float) > kMaxRetained) return;  // too large to keep
        std::lock_guard l(mutex());
        auto& f = cache();
        size_t bytes = v.capacity() * sizeof(float);
        for (const auto& c : f) bytes += c.capacity() * sizeof(float);
        if (bytes <= kMaxRetained) f.push_back(std::move(v));
    }
    // Contents are unspecified (callers overwrite every element).
    std::vector<float>& get(size_t n) {
        {
            std::lock_guard l(mutex());
            auto& f = cache();
            auto best = f.end();
            for (auto it = f.begin(); it != f.end(); ++it)
                if (it->capacity() >= n && (best == f.end() || it->capacity() < best->capacity())) best = it;
            if (best == f.end() && !f.empty()) best = f.begin();  // grow a cached one
            if (best != f.end()) {
                v = std::move(*best);
                f.erase(best);
            }
        }
        v.resize(n);
        return v;
    }

    // Shared cache (leaked on purpose: safe to use from any thread during process exit).
    static std::mutex& mutex() {
        static std::mutex* m = new std::mutex;
        return *m;
    }
    static std::vector<std::vector<float>>& cache() {
        static auto* c = new std::vector<std::vector<float>>;
        return *c;
    }

private:
    static constexpr size_t kMaxRetained = size_t(128) << 20;
    std::vector<float> v;
};

// Blurs `buf` (w*h*nc floats) in place with three box passes; `tmp` is scratch.
void tripleBoxBlur(std::vector<float>& buf, std::vector<float>& tmp, int w, int h, int nc,
                   const std::array<int, 3>& radii) {
    tmp.resize(buf.size());
    for (int r : radii) {
        if (r <= 0) continue;
        boxBlurH(buf.data(), tmp.data(), w, h, nc, r);
        boxBlurV(tmp.data(), buf.data(), w, h, nc, r);
    }
}

void applyBlur(Image& img, const Params& p) {
    const double radius = p("radius") * img.height / 1080.0;
    const double sigma = radius * 0.5;
    const auto radii = boxRadiiForSigma(sigma);
    if (radii[0] <= 0 && radii[1] <= 0 && radii[2] <= 0) return;

    const int w = img.width, h = img.height;
    const size_t n = pixelCount(img);
    const bool alpha = img.hasAlpha;
    const size_t nc = alpha ? 4 : 3;  // alpha is constant 255 otherwise
    FloatScratch bufScratch, tmpScratch;
    std::vector<float>& buf = bufScratch.get(n * nc);
    std::vector<float>& tmp = tmpScratch.get(n * nc);
    const uint8_t* s = img.pixels.data();
    // Straight alpha: blur premultiplied colour so transparent pixels do not bleed in.
    forPixelRanges(n, w, [&](size_t first, size_t count) {
        for (size_t i = first; i < first + count; ++i) {
            const float a = alpha ? s[i * 4 + 3] / 255.f : 1.f;
            float* b = &buf[i * nc];
            b[0] = s[i * 4 + 0] * a;
            b[1] = s[i * 4 + 1] * a;
            b[2] = s[i * 4 + 2] * a;
            if (alpha) b[3] = s[i * 4 + 3];
        }
    });
    tripleBoxBlur(buf, tmp, w, h, static_cast<int>(nc), radii);
    uint8_t* d = img.pixels.data();
    forPixelRanges(n, w, [&](size_t first, size_t count) {
        for (size_t i = first; i < first + count; ++i) {
            const float* b = &buf[i * nc];
            float scale = 1.f;
            if (alpha) {
                scale = b[3] > 0.001f ? 255.f / b[3] : 0.f;
                d[i * 4 + 3] = toByte(b[3]);
            }
            d[i * 4 + 0] = toByte(b[0] * scale);
            d[i * 4 + 1] = toByte(b[1] * scale);
            d[i * 4 + 2] = toByte(b[2] * scale);
        }
    });
}

// Unsharp mask: out = src + amount * (src - blur(src)) on RGB, with a small Gaussian
// (sigma ~0.7 px at 1080 lines). Up to ~1600 lines this is an exact 3x3 binomial
// kernel in integer arithmetic; larger frames use the scaled triple box blur.
void applySharpen(Image& img, const Params& p) {
    const double amount = p("amount");
    if (amount <= 0.0) return;
    const int w = img.width, h = img.height;
    const size_t n = pixelCount(img);
    const float k = static_cast<float>(amount);
    const auto radii = boxRadiiForSigma(0.7071 * h / 1080.0);
    if (radii[0] <= 0 && radii[1] <= 0 && radii[2] <= 0) {
        const std::vector<uint8_t> src = img.pixels;  // unmodified neighbours
        const size_t stride = size_t(w) * 4;
        detail::parallelFor(h, 8, [&](int y0, int y1) {
            std::vector<int> col(size_t(w) * 3);
            for (int y = y0; y < y1; ++y) {
                const uint8_t* a = src.data() + size_t(std::max(y - 1, 0)) * stride;
                const uint8_t* b = src.data() + size_t(y) * stride;
                const uint8_t* c = src.data() + size_t(std::min(y + 1, h - 1)) * stride;
                for (size_t x = 0; x < size_t(w); ++x)
                    for (size_t ch = 0; ch < 3; ++ch)
                        col[x * 3 + ch] = a[x * 4 + ch] + 2 * b[x * 4 + ch] + c[x * 4 + ch];
                uint8_t* d = img.row(y);
                for (int x = 0; x < w; ++x) {
                    const size_t xl = size_t(std::max(x - 1, 0)) * 3, xc = size_t(x) * 3,
                                 xr = size_t(std::min(x + 1, w - 1)) * 3;
                    for (size_t ch = 0; ch < 3; ++ch) {
                        const float blur = float(col[xl + ch] + 2 * col[xc + ch] + col[xr + ch]) * (1.f / 16.f);
                        const float v = b[size_t(x) * 4 + ch];
                        d[size_t(x) * 4 + ch] = toByte(v + (v - blur) * k);
                    }
                }
            }
        });
        return;
    }
    FloatScratch bufScratch, tmpScratch;
    std::vector<float>& buf = bufScratch.get(n * 3);
    std::vector<float>& tmp = tmpScratch.get(n * 3);
    const uint8_t* s = img.pixels.data();
    for (size_t i = 0; i < n; ++i)
        for (size_t c = 0; c < 3; ++c) buf[i * 3 + c] = s[i * 4 + c];
    tripleBoxBlur(buf, tmp, w, h, 3, radii);
    uint8_t* d = img.pixels.data();
    for (size_t i = 0; i < n; ++i)
        for (size_t c = 0; c < 3; ++c) {
            const float v = d[i * 4 + c];
            d[i * 4 + c] = toByte(v + (v - buf[i * 3 + c]) * k);
        }
}

// ---- Chroma key --------------------------------------------------------------------
// Distance of a pixel from the key: hue distance (0..1, 1 = opposite hue) combined with
// a lack of saturation (grey/white/dark pixels are never keyed). Alpha ramps from 0 at
// `tolerance` to 1 at `tolerance + softness`. Spill suppression removes a fraction of
// the pixel's chroma component along the key direction (in the Rec.709 CbCr plane),
// preserving luma.
void applyChromaKey(Image& img, const Params& p) {
    const float keyHue = static_cast<float>(p("key_hue"));
    const float tol = static_cast<float>(p("tolerance"));
    const float soft = static_cast<float>(p("softness"));
    const double spill = p("spill");

    // Key direction in CbCr from the fully saturated key colour.
    double kr, kg, kb;
    {
        const double hh = std::fmod(keyHue, 360.0) / 60.0;
        const double x = 1.0 - std::abs(std::fmod(hh, 2.0) - 1.0);
        switch (static_cast<int>(hh)) {
            case 0: kr = 1; kg = x; kb = 0; break;
            case 1: kr = x; kg = 1; kb = 0; break;
            case 2: kr = 0; kg = 1; kb = x; break;
            case 3: kr = 0; kg = x; kb = 1; break;
            case 4: kr = x; kg = 0; kb = 1; break;
            default: kr = 1; kg = 0; kb = x; break;
        }
    }
    const double ky = kLumaR * kr + kLumaG * kg + kLumaB * kb;
    double ux = (kb - ky) / 1.8556, uy = (kr - ky) / 1.5748;
    const double ul = std::sqrt(ux * ux + uy * uy);
    ux /= ul;
    uy /= ul;

    const float fux = static_cast<float>(ux), fuy = static_cast<float>(uy);
    const float fspill = static_cast<float>(spill);
    const float wr = float(kLumaR), wg = float(kLumaG), wb = float(kLumaB);
    const float softEnd = tol + soft;
    const bool hadAlpha = img.hasAlpha;
    constexpr float inv255 = 1.f / 255.f;
    forPixelRanges(pixelCount(img), img.width, [&](size_t first, size_t n) {
        uint8_t* px = img.pixels.data() + first * 4;
        for (size_t i = 0; i < n; ++i, px += 4) {
            const float r = px[0] * inv255, g = px[1] * inv255, b = px[2] * inv255;
            const float mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b));
            const float chroma = mx - mn;
            float hueDist = 1.f;
            if (chroma > 1e-6f) {
                const float ic = 60.f / chroma;
                float hue;
                if (mx == r) {
                    hue = (g - b) * ic;
                    if (hue < 0.f) hue += 360.f;
                } else if (mx == g) {
                    hue = (b - r) * ic + 120.f;
                } else {
                    hue = (r - g) * ic + 240.f;
                }
                float d = std::abs(hue - keyHue);  // both in [0, 360]
                if (d > 180.f) d = 360.f - d;
                hueDist = d * (1.f / 180.f);
            }
            const float sat = std::min(1.f, chroma / std::max(mx, 0.2f));
            const float a1 = 2.f * hueDist, a2 = 0.5f * (1.f - sat);
            const float dist = std::sqrt(a1 * a1 + a2 * a2);
            const float alpha = smoothstep(tol, softEnd, dist);

            if (fspill > 0.f && chroma > 1e-6f) {
                const float y = wr * r + wg * g + wb * b;
                float cb = (b - y) * (1.f / 1.8556f), cr = (r - y) * (1.f / 1.5748f);
                const float proj = cb * fux + cr * fuy;
                if (proj > 0.f) {
                    cb -= fspill * proj * fux;
                    cr -= fspill * proj * fuy;
                    const float nr = y + 1.5748f * cr, nb = y + 1.8556f * cb;
                    const float ng = (y - wr * nr - wb * nb) / wg;
                    px[0] = toByte(nr * 255.f);
                    px[1] = toByte(ng * 255.f);
                    px[2] = toByte(nb * 255.f);
                }
            }
            const float oldA = hadAlpha ? px[3] : 255.f;
            px[3] = toByte(alpha * oldA);
        }
    });
    img.hasAlpha = true;
}

// ---- Crop / flip -------------------------------------------------------------------
void applyCrop(Image& img, const Params& p) {
    const double l = p("left"), r = p("right"), t = p("top"), b = p("bottom");
    if (l == 0 && r == 0 && t == 0 && b == 0) return;
    const int w = img.width, h = img.height;
    const int x0 = static_cast<int>(std::lround(l * w)), x1 = w - static_cast<int>(std::lround(r * w));
    const int y0 = static_cast<int>(std::lround(t * h)), y1 = h - static_cast<int>(std::lround(b * h));
    for (int y = 0; y < h; ++y) {
        uint8_t* row = img.row(y);
        if (y < y0 || y >= y1 || x0 >= x1) {
            std::memset(row, 0, size_t(w) * 4);
            continue;
        }
        if (x0 > 0) std::memset(row, 0, size_t(x0) * 4);
        if (x1 < w) std::memset(row + size_t(x1) * 4, 0, size_t(w - x1) * 4);
    }
    img.hasAlpha = true;
}

void applyFlip(Image& img, const Params& p) {
    const bool hz = p("horizontal") >= 0.5, vt = p("vertical") >= 0.5;
    const int w = img.width, h = img.height;
    if (hz) {
        for (int y = 0; y < h; ++y) {
            uint32_t* row = reinterpret_cast<uint32_t*>(img.row(y));
            std::reverse(row, row + w);
        }
    }
    if (vt) {
        std::vector<uint8_t> tmp(size_t(w) * 4);
        for (int y = 0; y < h / 2; ++y) {
            uint8_t* a = img.row(y);
            uint8_t* b = img.row(h - 1 - y);
            std::memcpy(tmp.data(), a, tmp.size());
            std::memcpy(a, b, tmp.size());
            std::memcpy(b, tmp.data(), tmp.size());
        }
    }
}

// ---- Stylize -----------------------------------------------------------------------
// Radial darkening; r is the elliptical distance from the centre normalised so the
// corners are at 1. Darkening starts at 0.9*size and is complete 0.6 further out.
void applyVignette(Image& img, const Params& p) {
    const double amount = p("amount"), size = p("size");
    if (amount <= 0.0) return;
    const int w = img.width, h = img.height;
    const float start = static_cast<float>(0.9 * size), end = start + 0.6f;
    std::vector<float> dx2(static_cast<size_t>(w));
    for (int x = 0; x < w; ++x) {
        const float d = ((x + 0.5f) - w * 0.5f) / (w * 0.5f);
        dx2[size_t(x)] = d * d * 0.5f;
    }
    const float amt = static_cast<float>(amount);
    detail::parallelFor(h, 8, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            const float dy = ((y + 0.5f) - h * 0.5f) / (h * 0.5f);
            const float dy2 = dy * dy * 0.5f;
            uint8_t* row = img.row(y);
            for (int x = 0; x < w; ++x) {
                const float r = std::sqrt(dx2[size_t(x)] + dy2);
                const float gain = 1.f - amt * smoothstep(start, end, r);
                if (gain >= 1.f) continue;
                uint8_t* q = row + size_t(x) * 4;
                q[0] = toByte(q[0] * gain);
                q[1] = toByte(q[1] * gain);
                q[2] = toByte(q[2] * gain);
            }
        }
    });
}

// ---- Shape masks ---------------------------------------------------------------------
// Coverage from the signed distance d to the shape edge (pixels, negative inside): a
// linear ramp of `feather` pixels centred on the edge (at least 1 px: anti-aliased).
// The image alpha is multiplied by the coverage (or by 1 - coverage when inverted).
void applyShapeMask(Image& img, const Params& p, bool ellipse) {
    const int w = img.width, h = img.height;
    const double cx = w / 2.0 + p("center_x") * w, cy = h / 2.0 - p("center_y") * h;  // +y up
    const double hw = p("width") * w / 2.0, hh = p("height") * h / 2.0;
    const double th = p("rotation") * 3.14159265358979323846 / 180.0;
    const double cs = std::cos(th), sn = std::sin(th);
    const double f = std::max(1.0, p("feather") * h);
    const bool invert = p("invert") >= 0.5;
    const bool hadAlpha = img.hasAlpha;
    detail::parallelFor(h, 8, [&](int y0, int y1) {
        for (int y = y0; y < y1; ++y) {
            uint8_t* px = img.row(y);
            const double py = y + 0.5 - cy;
            for (int x = 0; x < w; ++x, px += 4) {
                const double qx0 = x + 0.5 - cx;
                // Into the shape's own (unrotated) frame, as compositing does for rotation.
                const double u = cs * qx0 - sn * py, v = sn * qx0 + cs * py;
                double d;
                if (ellipse) {
                    if (hw <= 1e-9 || hh <= 1e-9) {
                        d = 1e9;
                    } else {
                        const double nx = u / hw, ny = v / hh;
                        const double r = std::sqrt(nx * nx + ny * ny);
                        if (r < 1e-12) {
                            d = -std::min(hw, hh);
                        } else {
                            const double gx = u / (hw * hw), gy = v / (hh * hh);
                            const double g = std::sqrt(gx * gx + gy * gy) / r;  // |grad r|
                            d = (r - 1.0) / g;                                   // first-order distance
                        }
                    }
                } else {
                    const double qx = std::abs(u) - hw, qy = std::abs(v) - hh;
                    d = std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0);
                }
                double cov = clampD(0.5 - d / f, 0.0, 1.0);
                if (invert) cov = 1.0 - cov;
                const double oldA = hadAlpha ? px[3] : 255.0;
                px[3] = toByte(oldA * cov);
            }
        }
    });
    img.hasAlpha = true;
}

void applyBlackWhite(Image& img, const Params& p) {
    const double amount = p("amount");
    if (amount <= 0.0) return;
    std::array<float, 256> wr{}, wg{}, wb{};
    for (size_t i = 0; i < 256; ++i) {
        wr[i] = static_cast<float>(kLumaR * double(i));
        wg[i] = static_cast<float>(kLumaG * double(i));
        wb[i] = static_cast<float>(kLumaB * double(i));
    }
    const float k = static_cast<float>(amount);
    forPixelRanges(pixelCount(img), img.width, [&](size_t first, size_t n) {
        uint8_t* px = img.pixels.data() + first * 4;
        for (size_t i = 0; i < n; ++i, px += 4) {
            const float y = wr[px[0]] + wg[px[1]] + wb[px[2]];
            if (k >= 1.f) {
                px[0] = px[1] = px[2] = toByte(y);
            } else {
                for (int c = 0; c < 3; ++c) px[c] = toByte(px[c] + (y - px[c]) * k);
            }
        }
    });
}

// ---- Curves -------------------------------------------------------------------------
// Per channel: out = C_c(M(x)) (master first, then the channel curve), baked into one
// 256-entry table per channel per frame; `mix` blends with the input value.
void applyCurves(Image& img, const Effect& e, const Params& p) {
    const double mix = p("mix");
    if (mix <= 0.0 || e.data.empty()) return;
    CurveSet set;
    if (!parseCurves(e.data, set)) return;
    const Curve* chan[3] = {&set.red, &set.green, &set.blue};
    std::array<std::array<uint8_t, 256>, 3> tab{};
    bool identity = true;
    for (size_t c = 0; c < 3; ++c) {
        for (size_t i = 0; i < 256; ++i) {
            const double x = double(i) / 255.0;
            const double v = evalCurve(*chan[c], evalCurve(set.master, x));
            tab[c][i] = toByte(double(i) + (v * 255.0 - double(i)) * mix);
            identity = identity && tab[c][i] == i;
        }
    }
    if (identity) return;
    applyTables(img, tab[0].data(), tab[1].data(), tab[2].data());
}

// ---- Hue / saturation (secondary, HSL) ----------------------------------------------
// Selection weight w = (1 - smoothstep(range, range + softness, hue distance)) times a
// chroma ramp (greys have no hue and are never selected). Then
//   h' = h + w * shift;  s' = s * (1 + w * (saturation - 1));
//   l' = l + w * lightness * (lightness > 0 ? 1 - l : l).
// Pixels with w == 0 are left bit-identical.
float hueToRgb(float p, float q, float t) {
    if (t < 0.f) t += 1.f;
    if (t > 1.f) t -= 1.f;
    if (t < 1.f / 6.f) return p + (q - p) * 6.f * t;
    if (t < 0.5f) return q;
    if (t < 2.f / 3.f) return p + (q - p) * (2.f / 3.f - t) * 6.f;
    return p;
}

void applyHueSat(Image& img, const Params& p) {
    const float center = static_cast<float>(p("hue")), range = static_cast<float>(p("range"));
    const float soft = static_cast<float>(p("softness")), shift = static_cast<float>(p("hue_shift"));
    const float sat = static_cast<float>(p("saturation")), light = static_cast<float>(p("lightness"));
    if (shift == 0.f && sat == 1.f && light == 0.f) return;
    constexpr float inv255 = 1.f / 255.f;
    forPixelRanges(pixelCount(img), img.width, [&](size_t first, size_t n) {
        uint8_t* px = img.pixels.data() + first * 4;
        for (size_t i = 0; i < n; ++i, px += 4) {
            const float r = px[0] * inv255, g = px[1] * inv255, b = px[2] * inv255;
            const float mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b));
            const float chroma = mx - mn;
            if (chroma <= 1e-6f) continue;
            float hue;
            if (mx == r) {
                hue = (g - b) / chroma * 60.f;
                if (hue < 0.f) hue += 360.f;
            } else if (mx == g) {
                hue = (b - r) / chroma * 60.f + 120.f;
            } else {
                hue = (r - g) / chroma * 60.f + 240.f;
            }
            float d = std::abs(hue - center);
            if (d > 180.f) d = 360.f - d;
            const float w = (1.f - smoothstep(range, range + soft, d)) * smoothstep(0.f, 0.1f, chroma);
            if (w <= 0.f) continue;
            const float l = (mx + mn) * 0.5f;
            float s = l > 0.5f ? chroma / (2.f - mx - mn) : chroma / (mx + mn);
            float h = hue + w * shift;
            h = std::fmod(h, 360.f);
            if (h < 0.f) h += 360.f;
            s = std::clamp(s * (1.f + w * (sat - 1.f)), 0.f, 1.f);
            float l2 = l + w * light * (light > 0.f ? 1.f - l : l);
            l2 = std::clamp(l2, 0.f, 1.f);
            const float q = l2 < 0.5f ? l2 * (1.f + s) : l2 + s - l2 * s;
            const float pp = 2.f * l2 - q;
            const float hk = h / 360.f;
            px[0] = toByte(hueToRgb(pp, q, hk + 1.f / 3.f) * 255.f);
            px[1] = toByte(hueToRgb(pp, q, hk) * 255.f);
            px[2] = toByte(hueToRgb(pp, q, hk - 1.f / 3.f) * 255.f);
        }
    });
}

// ---- Plug-in effects ------------------------------------------------------------------
// The plug-in modifies the frame in place; on failure (non-zero return) the original is
// restored. Parameter values are passed in the spec's order, clamped to their ranges.
void applyExternal(Image& img, const detail::ExternalEffect& fx, const EffectSpec& spec, const Params& p, Ticks t) {
    if (!fx.apply) return;
    std::vector<double> values;
    values.reserve(spec.params.size());
    for (const auto& ps : spec.params) values.push_back(p(ps.name.c_str()));
    const std::vector<uint8_t> backup = img.pixels;
    VelaImage vi{img.pixels.data(), img.width, img.height, img.width * 4, img.hasAlpha ? 1 : 0};
    const int32_t rc = fx.apply(fx.userData, &vi, values.data(), uint32_t(values.size()), double(t) / double(kTicksPerSecond));
    if (rc != 0) {
        img.pixels = backup;
        return;
    }
    if (vi.has_alpha) img.hasAlpha = true;
}

// ---- Scopes helpers ----------------------------------------------------------------
constexpr uint8_t kScopeBg = 16;

Image scopeCanvas(int w, int h) {
    Image out(w, h);
    for (size_t i = 0; i < out.pixels.size(); i += 4) {
        out.pixels[i] = out.pixels[i + 1] = out.pixels[i + 2] = kScopeBg;
        out.pixels[i + 3] = 255;
    }
    return out;
}

void addPixel(Image& img, int x, int y, int r, int g, int b) {
    if (x < 0 || y < 0 || x >= img.width || y >= img.height) return;
    uint8_t* q = img.row(y) + size_t(x) * 4;
    q[0] = uint8_t(std::min(255, q[0] + r));
    q[1] = uint8_t(std::min(255, q[1] + g));
    q[2] = uint8_t(std::min(255, q[2] + b));
}

void hLine(Image& img, int y, int v) {
    for (int x = 0; x < img.width; ++x) addPixel(img, x, y, v, v, v);
}

// Sampling step so that at most ~256k source pixels are visited.
int sampleStep(const Image& src) {
    const double n = double(src.width) * double(src.height);
    return std::max(1, static_cast<int>(std::ceil(std::sqrt(n / 262144.0))));
}

// Turns accumulated counts (3 channels per output pixel) into additive colour.
void resolveAccumulation(Image& out, const std::vector<float>& acc, float k, const float tint[3]) {
    const size_t n = pixelCount(out);
    for (size_t i = 0; i < n; ++i) {
        for (size_t c = 0; c < 3; ++c) {
            const float cnt = acc[i * 3 + c];
            if (cnt <= 0.f) continue;
            const float v = (1.f - std::exp(-k * cnt)) * float(255 - kScopeBg) * tint[c];
            const int add = static_cast<int>(v + 0.5f);
            out.pixels[i * 4 + c] = uint8_t(std::min(255, out.pixels[i * 4 + c] + add));
        }
    }
}

Image histogramScope(const Image& src, int w, int h) {
    Image out = scopeCanvas(w, h);
    std::array<std::array<double, 256>, 3> bins{};
    const int step = sampleStep(src);
    for (int y = 0; y < src.height; y += step) {
        const uint8_t* row = src.row(y);
        for (int x = 0; x < src.width; x += step) {
            const uint8_t* q = row + size_t(x) * 4;
            bins[0][q[0]] += 1;
            bins[1][q[1]] += 1;
            bins[2][q[2]] += 1;
        }
    }
    // Normalise to the tallest interior bin so clipped extremes do not flatten the rest.
    double peak = 0, peakAll = 0;
    for (size_t c = 0; c < 3; ++c)
        for (size_t i = 0; i < 256; ++i) {
            peakAll = std::max(peakAll, bins[c][i]);
            if (i > 0 && i < 255) peak = std::max(peak, bins[c][i]);
        }
    if (peak <= 0) peak = peakAll;
    if (peak <= 0) return out;
    const int lit = 200;
    for (int x = 0; x < w; ++x) {
        const size_t bin = std::min<size_t>(255, size_t(x) * 256 / size_t(w));
        for (int c = 0; c < 3; ++c) {
            const double frac = std::min(1.0, bins[size_t(c)][bin] / peak);
            const int barH = static_cast<int>(std::lround(frac * h));
            for (int y = h - barH; y < h; ++y)
                addPixel(out, x, y, c == 0 ? lit : 0, c == 1 ? lit : 0, c == 2 ? lit : 0);
        }
    }
    return out;
}

// Waveform (single luma trace) or RGB parade (three channel traces side by side).
Image waveformScope(const Image& src, int w, int h, bool parade) {
    Image out = scopeCanvas(w, h);
    for (int i = 0; i <= 4; ++i) hLine(out, static_cast<int>(std::lround((h - 1) * (1.0 - i / 4.0))), 24);
    const int panels = parade ? 3 : 1;
    const int pw = std::max(1, w / panels);
    std::vector<float> acc(pixelCount(out) * 3, 0.f);
    const int step = sampleStep(src);
    double samples = 0;
    for (int y = 0; y < src.height; y += step) {
        const uint8_t* row = src.row(y);
        for (int x = 0; x < src.width; x += step) {
            const uint8_t* q = row + size_t(x) * 4;
            const int col = static_cast<int>(int64_t(x) * pw / src.width);
            samples += 1;
            if (!parade) {
                const double yv = (kLumaR * q[0] + kLumaG * q[1] + kLumaB * q[2]) / 255.0;
                const int oy = (h - 1) - static_cast<int>(std::lround(yv * (h - 1)));
                const size_t o = (size_t(oy) * size_t(w) + size_t(col)) * 3;
                acc[o] += 1;
                acc[o + 1] += 1;
                acc[o + 2] += 1;
            } else {
                for (int c = 0; c < 3; ++c) {
                    const int ox = c * pw + col;
                    if (ox >= w) continue;
                    const int oy = (h - 1) - (q[c] * (h - 1) + 127) / 255;
                    acc[(size_t(oy) * size_t(w) + size_t(ox)) * 3 + size_t(c)] += 1;
                }
            }
        }
    }
    const double perColumn = std::max(1.0, samples / pw);
    const float k = static_cast<float>(0.25 * h / perColumn);
    const float tintLuma[3] = {0.75f, 1.f, 0.75f};
    const float tintRgb[3] = {1.f, 1.f, 1.f};
    resolveAccumulation(out, acc, k, parade ? tintRgb : tintLuma);
    return out;
}

Image vectorscope(const Image& src, int w, int h) {
    Image out = scopeCanvas(w, h);
    const double S = std::min(w, h);
    const double cx = (w - 1) * 0.5, cy = (h - 1) * 0.5;
    const double R = 0.45 * S;  // radius of the graticule circle = chroma magnitude 0.5
    // Graticule: circle, cross-hair and 75 % primary/secondary targets.
    const int circleSteps = std::max(64, static_cast<int>(R * 8));
    for (int i = 0; i < circleSteps; ++i) {
        const double a = 2.0 * 3.14159265358979323846 * i / circleSteps;
        addPixel(out, static_cast<int>(std::lround(cx + R * std::cos(a))),
                 static_cast<int>(std::lround(cy + R * std::sin(a))), 60, 60, 60);
    }
    for (int i = static_cast<int>(cx - R); i <= static_cast<int>(cx + R); ++i)
        addPixel(out, i, static_cast<int>(std::lround(cy)), 20, 20, 20);
    for (int i = static_cast<int>(cy - R); i <= static_cast<int>(cy + R); ++i)
        if (i != static_cast<int>(std::lround(cy))) addPixel(out, static_cast<int>(std::lround(cx)), i, 20, 20, 20);
    const double targets[6][3] = {{.75, 0, 0}, {.75, .75, 0}, {0, .75, 0}, {0, .75, .75}, {0, 0, .75}, {.75, 0, .75}};
    for (const auto& t : targets) {
        const double y = kLumaR * t[0] + kLumaG * t[1] + kLumaB * t[2];
        const double cb = (t[2] - y) / 1.8556, cr = (t[0] - y) / 1.5748;
        const int tx = static_cast<int>(std::lround(cx + cb * 2.0 * R));
        const int ty = static_cast<int>(std::lround(cy - cr * 2.0 * R));
        const int r8 = static_cast<int>(t[0] * 120), g8 = static_cast<int>(t[1] * 120), b8 = static_cast<int>(t[2] * 120);
        for (int d = -3; d <= 3; ++d) {
            addPixel(out, tx + d, ty - 3, r8, g8, b8);
            addPixel(out, tx + d, ty + 3, r8, g8, b8);
            if (d > -3 && d < 3) {
                addPixel(out, tx - 3, ty + d, r8, g8, b8);
                addPixel(out, tx + 3, ty + d, r8, g8, b8);
            }
        }
    }

    std::vector<float> acc(pixelCount(out) * 3, 0.f);
    const int step = sampleStep(src);
    double samples = 0;
    for (int y = 0; y < src.height; y += step) {
        const uint8_t* row = src.row(y);
        for (int x = 0; x < src.width; x += step) {
            const uint8_t* q = row + size_t(x) * 4;
            const double r = q[0] / 255.0, g = q[1] / 255.0, b = q[2] / 255.0;
            const double yy = kLumaR * r + kLumaG * g + kLumaB * b;
            const double cb = (b - yy) / 1.8556, cr = (r - yy) / 1.5748;
            const int ox = static_cast<int>(std::lround(cx + cb * 2.0 * R));
            const int oy = static_cast<int>(std::lround(cy - cr * 2.0 * R));
            samples += 1;
            if (ox < 0 || oy < 0 || ox >= w || oy >= h) continue;
            const size_t o = (size_t(oy) * size_t(w) + size_t(ox)) * 3;
            acc[o] += 1;
            acc[o + 1] += 1;
            acc[o + 2] += 1;
        }
    }
    const double discArea = std::max(1.0, 3.14159265358979323846 * R * R);
    const double avg = std::max(1e-6, samples / discArea);
    const float tint[3] = {0.75f, 1.f, 0.75f};
    resolveAccumulation(out, acc, static_cast<float>(0.5 / avg), tint);
    return out;
}

// ---- .cube parsing helpers -----------------------------------------------------------
std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::vector<std::string> splitWs(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream is(s);
    std::string tok;
    while (is >> tok) out.push_back(tok);
    return out;
}

bool parseFloat(const std::string& tok, float& v) {
    // Locale-independent ('.' decimal point regardless of the process locale, which Qt
    // sets from the environment). Floating-point std::from_chars is missing in Apple libc++.
    std::istringstream in(tok);
    in.imbue(std::locale::classic());
    double d = 0;
    if (!(in >> d)) return false;
    char extra = 0;
    if (in >> extra) return false;  // trailing garbage, e.g. "1.5x"
    v = static_cast<float>(d);
    return std::isfinite(v);
}

}  // namespace

// =====================================================================================
// Public API
// =====================================================================================

const std::vector<EffectSpec>& videoEffects() { return registry(); }

const EffectSpec* findEffect(const std::string& type) {
    for (const auto& s : registry())
        if (s.type == type) return &s;
    return nullptr;
}

Effect makeEffect(const std::string& type) {
    Effect e;
    e.type = type;
    if (const EffectSpec* s = findEffect(type)) {
        for (const auto& p : s->params) e.params[p.name].value = p.def;
    }
    return e;
}

void applyEffect(const Effect& e, Image& img, Ticks t) { applyEffect(e, img, t, t); }

void applyEffect(const Effect& e, Image& img, Ticks t, Ticks mediaTime) {
    if (!e.enabled || img.empty()) return;
    if (img.pixels.size() < pixelCount(img) * 4) return;
    const EffectSpec* spec = findEffect(e.type);
    if (!spec) {
        warnMissingEffect(e.type);
        return;
    }
    const Params p(e, *spec, t);
    if (const detail::ExternalEffect* fx = findExternal(e.type)) {
        applyExternal(img, *fx, *spec, p, t);
        return;
    }
    const std::string& ty = e.type;
    if (ty == "color") applyColor(img, p);
    else if (ty == "color-wheels") applyColorWheels(img, p);
    else if (ty == "lut") applyLut(img, e, p);
    else if (ty == "blur") applyBlur(img, p);
    else if (ty == "sharpen") applySharpen(img, p);
    else if (ty == "chroma-key") applyChromaKey(img, p);
    else if (ty == "crop") applyCrop(img, p);
    else if (ty == "flip") applyFlip(img, p);
    else if (ty == "vignette") applyVignette(img, p);
    else if (ty == "black-white") applyBlackWhite(img, p);
    else if (ty == "mask-rect") applyShapeMask(img, p, false);
    else if (ty == "mask-ellipse") applyShapeMask(img, p, true);
    else if (ty == "curves") applyCurves(img, e, p);
    else if (ty == "hue-sat") applyHueSat(img, p);
    else if (ty == "stabilize") {
        // Smoothness shapes the whole camera path, so its static value is used (keyframes
        // would make the path depend on the frame being rendered).
        StabilizeParams sp;
        const auto sm = e.params.find("smoothness");
        sp.smoothness = clampD(sm == e.params.end() || !std::isfinite(sm->second.value) ? 0.5 : sm->second.value, 0, 1);
        sp.zoom = p("zoom");
        sp.autoZoom = p("auto_zoom") >= 0.5;
        sp.rotation = p("rotation") >= 0.5;
        applyStabilization(img, e.data, sp, mediaTime);
    }
}

void applyEffects(const std::vector<Effect>& effects, Image& img, Ticks t) {
    for (const auto& e : effects) applyEffect(e, img, t, t);
}

void applyEffects(const std::vector<Effect>& effects, Image& img, Ticks t, Ticks mediaTime) {
    for (const auto& e : effects) applyEffect(e, img, t, mediaTime);
}

// ---- Curves ---------------------------------------------------------------------------

Curve normalizeCurve(Curve c) {
    c.erase(std::remove_if(c.begin(), c.end(), [](const CurvePoint& q) { return !std::isfinite(q.x) || !std::isfinite(q.y); }),
            c.end());
    for (auto& q : c) {
        q.x = clampD(q.x, 0.0, 1.0);
        q.y = clampD(q.y, 0.0, 1.0);
    }
    std::stable_sort(c.begin(), c.end(), [](const CurvePoint& a, const CurvePoint& b) { return a.x < b.x; });
    Curve out;
    for (const auto& q : c) {
        if (!out.empty() && q.x - out.back().x < 1.0 / 255.0) out.back() = q;  // the later one wins
        else out.push_back(q);
    }
    if (out.size() > size_t(kMaxCurvePoints)) out.resize(size_t(kMaxCurvePoints));
    return out;
}

double evalCurve(const Curve& c, double x) {
    const size_t n = c.size();
    if (n == 0) return x;
    if (n == 1) return c[0].y;
    if (x <= c.front().x) return c.front().y;
    if (x >= c.back().x) return c.back().y;
    // Segment k with x_k <= x < x_{k+1}.
    size_t k = 0;
    while (k + 2 < n && x >= c[k + 1].x) ++k;
    // Fritsch-Carlson tangents (PCHIP): weighted harmonic mean of the neighbouring secants,
    // zero at local extrema; one-sided secants at the ends; then the alpha/beta limit.
    auto secant = [&](size_t i) { return (c[i + 1].y - c[i].y) / (c[i + 1].x - c[i].x); };
    auto tangent = [&](size_t i) -> double {
        if (i == 0) return secant(0);
        if (i == n - 1) return secant(n - 2);
        const double d0 = secant(i - 1), d1 = secant(i);
        if (d0 * d1 <= 0.0) return 0.0;
        const double h0 = c[i].x - c[i - 1].x, h1 = c[i + 1].x - c[i].x;
        const double w1 = 2.0 * h1 + h0, w2 = h1 + 2.0 * h0;
        return (w1 + w2) / (w1 / d0 + w2 / d1);
    };
    const double d = secant(k);
    double m0 = tangent(k), m1 = tangent(k + 1);
    if (d == 0.0) {
        m0 = m1 = 0.0;
    } else {
        if (m0 * d < 0.0) m0 = 0.0;  // one-sided end tangents may point the wrong way
        if (m1 * d < 0.0) m1 = 0.0;
        const double a = m0 / d, b = m1 / d, s = a * a + b * b;
        if (s > 9.0) {
            const double tau = 3.0 / std::sqrt(s);
            m0 = tau * a * d;
            m1 = tau * b * d;
        }
    }
    const double h = c[k + 1].x - c[k].x, u = (x - c[k].x) / h;
    const double u2 = u * u, u3 = u2 * u;
    const double v = (2 * u3 - 3 * u2 + 1) * c[k].y + (u3 - 2 * u2 + u) * h * m0 + (-2 * u3 + 3 * u2) * c[k + 1].y +
                     (u3 - u2) * h * m1;
    return clampD(v, 0.0, 1.0);
}

bool isIdentityCurve(const Curve& c) {
    if (c.empty()) return true;
    for (int i = 0; i < 256; ++i)
        if (toByte(evalCurve(c, i / 255.0) * 255.0) != i) return false;
    return true;
}

bool parseCurves(const std::string& data, CurveSet& out) {
    out = {};
    if (data.empty()) return true;
    const nlohmann::json j = nlohmann::json::parse(data, nullptr, /*allow_exceptions=*/false);
    if (!j.is_object()) return false;
    auto read = [&](const char* key, Curve& dst) -> bool {
        auto it = j.find(key);
        if (it == j.end()) return true;
        if (!it->is_array()) return false;
        Curve c;
        for (const auto& pt : *it) {
            if (!pt.is_array() || pt.size() != 2 || !pt[0].is_number() || !pt[1].is_number()) return false;
            c.push_back({pt[0].get<double>(), pt[1].get<double>()});
        }
        dst = normalizeCurve(std::move(c));
        return true;
    };
    CurveSet s;
    if (!read("m", s.master) || !read("r", s.red) || !read("g", s.green) || !read("b", s.blue)) return false;
    out = std::move(s);
    return true;
}

std::string curvesToJson(const CurveSet& set) {
    nlohmann::json j = nlohmann::json::object();
    auto put = [&](const char* key, const Curve& c) {
        if (c.empty()) return;
        nlohmann::json a = nlohmann::json::array();
        for (const auto& q : normalizeCurve(c))
            a.push_back({std::round(q.x * 10000.0) / 10000.0, std::round(q.y * 10000.0) / 10000.0});
        j[key] = std::move(a);
    };
    put("m", set.master);
    put("r", set.red);
    put("g", set.green);
    put("b", set.blue);
    return j.empty() ? std::string() : j.dump();
}

namespace detail {

bool registerExternalEffect(const EffectSpec& spec, ExternalEffect fx, std::string* error) {
    auto fail = [&](const std::string& m) {
        if (error) *error = m;
        return false;
    };
    auto& reg = registryStorage();
    if (findEffect(spec.type)) return fail("effect type '" + spec.type + "' is already registered");
    if (reg.size() >= reg.capacity() || reg.size() >= kMaxRegisteredEffects) return fail("too many effects registered");
    if (!fx.apply) return fail("no apply function");
    reg.push_back(spec);  // capacity reserved: existing entries do not move
    externalEffects().push_back({spec.type, fx});
    return true;
}

}  // namespace detail

Image renderScope(const Image& src, ScopeType type, int w, int h) {
    if (w <= 0 || h <= 0) return Image();
    if (src.empty() || src.pixels.size() < pixelCount(src) * 4) return scopeCanvas(w, h);
    switch (type) {
        case ScopeType::Histogram: return histogramScope(src, w, h);
        case ScopeType::Waveform: return waveformScope(src, w, h, false);
        case ScopeType::RGBParade: return waveformScope(src, w, h, true);
        case ScopeType::Vectorscope: return vectorscope(src, w, h);
    }
    return scopeCanvas(w, h);
}

bool loadCubeLut(const std::string& utf8Path, Lut3D& out, std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = utf8Path + ": " + msg;
        return false;
    };
    std::ifstream in(utf8ToPath(utf8Path), std::ios::binary);
    if (!in) return fail("cannot open LUT file");

    Lut3D lut;
    std::vector<float> data;
    std::string line;
    int lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        if (lineNo == 1 && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF)
            line.erase(0, 3);  // UTF-8 BOM
        if (const size_t hash = line.find('#'); hash != std::string::npos) line.erase(hash);
        line = trim(line);
        if (line.empty()) continue;
        const std::string where = "line " + std::to_string(lineNo) + ": ";
        const unsigned char first = static_cast<unsigned char>(line[0]);
        if (std::isalpha(first) || first == '_') {
            const auto toks = splitWs(line);
            const std::string& kw = toks[0];
            if (kw == "TITLE") continue;
            if (kw == "LUT_1D_SIZE") return fail(where + "1D LUTs (LUT_1D_SIZE) are not supported");
            if (kw == "LUT_3D_SIZE") {
                if (!data.empty()) return fail(where + "LUT_3D_SIZE after table data");
                if (toks.size() != 2) return fail(where + "LUT_3D_SIZE expects one integer");
                int n = 0;
                auto res = std::from_chars(toks[1].data(), toks[1].data() + toks[1].size(), n);
                if (res.ec != std::errc() || res.ptr != toks[1].data() + toks[1].size())
                    return fail(where + "invalid LUT_3D_SIZE '" + toks[1] + "'");
                if (n < 2 || n > 256) return fail(where + "LUT_3D_SIZE must be between 2 and 256");
                lut.size = n;
                continue;
            }
            if (kw == "DOMAIN_MIN" || kw == "DOMAIN_MAX") {
                if (toks.size() != 4) return fail(where + kw + " expects three numbers");
                float* dst = kw == "DOMAIN_MIN" ? lut.domainMin : lut.domainMax;
                for (size_t i = 0; i < 3; ++i)
                    if (!parseFloat(toks[i + 1], dst[i])) return fail(where + "invalid number '" + toks[i + 1] + "'");
                continue;
            }
            if (kw == "LUT_3D_INPUT_RANGE") {  // Resolve extension: min max for all channels
                float lo = 0, hi = 1;
                if (toks.size() != 3 || !parseFloat(toks[1], lo) || !parseFloat(toks[2], hi))
                    return fail(where + "LUT_3D_INPUT_RANGE expects two numbers");
                for (int i = 0; i < 3; ++i) {
                    lut.domainMin[i] = lo;
                    lut.domainMax[i] = hi;
                }
                continue;
            }
            continue;  // other keywords (e.g. LUT_IN_VIDEO_RANGE) are ignored
        }
        // Data line: exactly three numbers.
        if (lut.size == 0) return fail(where + "table data before LUT_3D_SIZE");
        const auto toks = splitWs(line);
        if (toks.size() != 3) return fail(where + "expected 3 numbers, found " + std::to_string(toks.size()));
        for (const auto& tok : toks) {
            float v = 0;
            if (!parseFloat(tok, v)) return fail(where + "invalid number '" + tok + "'");
            data.push_back(v);
        }
    }
    if (lut.size == 0) return fail("missing LUT_3D_SIZE");
    const size_t expected = size_t(lut.size) * size_t(lut.size) * size_t(lut.size);
    if (data.size() / 3 != expected)
        return fail("expected " + std::to_string(expected) + " table entries for LUT_3D_SIZE " +
                    std::to_string(lut.size) + ", found " + std::to_string(data.size() / 3));
    for (int i = 0; i < 3; ++i)
        if (!(lut.domainMax[i] > lut.domainMin[i])) return fail("DOMAIN_MAX must be greater than DOMAIN_MIN");
    lut.rgb = std::move(data);
    out = std::move(lut);
    if (error) error->clear();
    return true;
}

std::vector<std::string> unknownVideoEffectTypes(const Project& project) {
    std::set<std::string> out;
    std::function<void(const std::vector<Clip>&)> walk = [&](const std::vector<Clip>& clips) {
        for (const auto& c : clips) {
            for (const auto& e : c.effects)
                if (!findEffect(e.type)) out.insert(e.type);
            walk(c.anchored);
            walk(c.spine);
        }
    };
    for (const auto& s : project.sequences) walk(s.primary);
    for (const auto& [id, s] : project.compounds) walk(s.primary);
    return {out.begin(), out.end()};
}

void releaseEffectCaches() {
    std::lock_guard l(FloatScratch::mutex());
    FloatScratch::cache().clear();
    FloatScratch::cache().shrink_to_fit();
}

}  // namespace vela
