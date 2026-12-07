// Video stabilization: motion analysis (phase correlation), path smoothing and the
// corrective warp. See Stabilize.h for the model and units.
//
// Everything here is deterministic: serial double arithmetic for the analysis, and the
// warp splits rows over the worker pool with identical per-pixel arithmetic.
#include "vela/media/Stabilize.h"

#include "Parallel.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <numbers>

namespace vela {

namespace {

using cd = std::complex<double>;

// ---- FFT (iterative radix-2, in place) ---------------------------------------------------
void fft1d(cd* a, int n, bool inverse) {
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (int len = 2; len <= n; len <<= 1) {
        const double ang = 2.0 * std::numbers::pi / len * (inverse ? 1.0 : -1.0);
        const cd wl(std::cos(ang), std::sin(ang));
        for (int i = 0; i < n; i += len) {
            cd w(1.0, 0.0);
            for (int k = 0; k < len / 2; ++k) {
                const cd u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
    if (inverse)
        for (int i = 0; i < n; ++i) a[i] /= double(n);
}

// n x n, rows then columns.
void fft2d(std::vector<cd>& a, int n, bool inverse) {
    for (int y = 0; y < n; ++y) fft1d(a.data() + size_t(y) * size_t(n), n, inverse);
    std::vector<cd> col(static_cast<size_t>(n));
    for (int x = 0; x < n; ++x) {
        for (int y = 0; y < n; ++y) col[size_t(y)] = a[size_t(y) * size_t(n) + size_t(x)];
        fft1d(col.data(), n, inverse);
        for (int y = 0; y < n; ++y) a[size_t(y) * size_t(n) + size_t(x)] = col[size_t(y)];
    }
}

// n x n patch centred at (cx, cy) (pixel units; pixel i covers [i, i+1)), clamp-to-edge,
// mean removed, periodic Hann window.
void extractPatch(const GrayImage& g, double cx, double cy, int n, std::vector<cd>& out) {
    const int x0 = int(std::lround(cx - n / 2.0)), y0 = int(std::lround(cy - n / 2.0));
    out.assign(size_t(n) * size_t(n), cd(0, 0));
    double mean = 0;
    for (int y = 0; y < n; ++y) {
        const int sy = std::clamp(y0 + y, 0, g.height - 1);
        for (int x = 0; x < n; ++x) {
            const int sx = std::clamp(x0 + x, 0, g.width - 1);
            const double v = g.px[size_t(sy) * size_t(g.width) + size_t(sx)];
            out[size_t(y) * size_t(n) + size_t(x)] = cd(v, 0);
            mean += v;
        }
    }
    mean /= double(n) * double(n);
    std::vector<double> win(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) win[size_t(i)] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / n);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            cd& v = out[size_t(y) * size_t(n) + size_t(x)];
            v = cd((v.real() - mean) * win[size_t(x)] * win[size_t(y)], 0);
        }
}

struct Shift {
    double dx = 0, dy = 0, peak = 0;
};

// Shift d with cur(x) ~ prev(x - d), from the normalised cross-power spectrum.
Shift phaseCorrelate(std::vector<cd> prev, std::vector<cd> cur, int n) {
    fft2d(prev, n, false);
    fft2d(cur, n, false);
    for (size_t i = 0; i < cur.size(); ++i) {
        const cd r = cur[i] * std::conj(prev[i]);
        const double m = std::abs(r);
        cur[i] = m > 1e-12 ? r / m : cd(0, 0);
    }
    fft2d(cur, n, true);
    size_t best = 0;
    double bv = -std::numeric_limits<double>::infinity();
    for (size_t i = 0; i < cur.size(); ++i)
        if (cur[i].real() > bv) {
            bv = cur[i].real();
            best = i;
        }
    const int px = int(best % size_t(n)), py = int(best / size_t(n));
    auto at = [&](int x, int y) {
        x = (x % n + n) % n;
        y = (y % n + n) % n;
        return cur[size_t(y) * size_t(n) + size_t(x)].real();
    };
    // Sub-pixel: parabola through the peak and its neighbours on each axis.
    auto refine = [](double l, double c, double r) {
        const double den = l - 2.0 * c + r;
        if (std::abs(den) < 1e-12) return 0.0;
        return std::clamp(0.5 * (l - r) / den, -0.5, 0.5);
    };
    Shift s;
    s.dx = (px > n / 2 ? px - n : px) + refine(at(px - 1, py), bv, at(px + 1, py));
    s.dy = (py > n / 2 ? py - n : py) + refine(at(px, py - 1), bv, at(px, py + 1));
    s.peak = bv;
    return s;
}

int floorPow2(int v) {
    int p = 1;
    while (p * 2 <= v) p *= 2;
    return p;
}

// ---- base64 ------------------------------------------------------------------------------
constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64Encode(const std::vector<uint8_t>& in) {
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    for (size_t i = 0; i < in.size(); i += 3) {
        const uint32_t b0 = in[i], b1 = i + 1 < in.size() ? in[i + 1] : 0u, b2 = i + 2 < in.size() ? in[i + 2] : 0u;
        const uint32_t v = (b0 << 16) | (b1 << 8) | b2;
        out += kB64[(v >> 18) & 63];
        out += kB64[(v >> 12) & 63];
        out += i + 1 < in.size() ? kB64[(v >> 6) & 63] : '=';
        out += i + 2 < in.size() ? kB64[v & 63] : '=';
    }
    return out;
}

bool base64Decode(const std::string& in, std::vector<uint8_t>& out) {
    out.clear();
    if (in.size() % 4) return false;
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    out.reserve(in.size() / 4 * 3);
    for (size_t i = 0; i < in.size(); i += 4) {
        int v[4];
        int pad = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = in[i + size_t(k)];
            if (c == '=' && i + 4 == in.size() && k >= 2) {
                v[k] = 0;
                ++pad;
                continue;
            }
            if (pad) return false;
            v[k] = val(c);
            if (v[k] < 0) return false;
        }
        const uint32_t x = (uint32_t(v[0]) << 18) | (uint32_t(v[1]) << 12) | (uint32_t(v[2]) << 6) | uint32_t(v[3]);
        out.push_back(uint8_t(x >> 16));
        if (pad < 2) out.push_back(uint8_t(x >> 8));
        if (pad < 1) out.push_back(uint8_t(x));
    }
    return true;
}

constexpr double kTransQ = 8192.0;   // translation steps per frame height
constexpr double kAngleQ = 100000.0;  // angle steps per radian

int16_t quant(double v, double q) {
    const double x = std::round(v * q);
    return int16_t(std::clamp(x, -32767.0, 32767.0));
}

}  // namespace

// =========================================================================================
// Data
// =========================================================================================

int64_t StabilizeData::frameAt(Ticks mediaTime) const {
    if (motion.empty() || !rate.valid() || mediaTime < start) return -1;
    const int64_t n = rate.ticksToFrame(mediaTime - start);
    return n < int64_t(motion.size()) ? n : -1;
}

std::string stabilizeDataToString(const StabilizeData& d) {
    std::vector<uint8_t> bytes;
    bytes.reserve(d.motion.size() * 6);
    for (const auto& m : d.motion)
        for (int16_t v : {quant(m.dx, kTransQ), quant(m.dy, kTransQ), quant(m.da, kAngleQ)}) {
            const uint16_t u = uint16_t(v);
            bytes.push_back(uint8_t(u & 0xFF));
            bytes.push_back(uint8_t(u >> 8));
        }
    nlohmann::json j{{"v", 1},
                     {"asset", d.assetId},
                     {"rate", {d.rate.num, d.rate.den}},
                     {"start", d.start},
                     {"aspect", std::round(d.aspect * 10000.0) / 10000.0},
                     {"n", d.motion.size()},
                     {"motion", base64Encode(bytes)}};
    return j.dump();
}

bool parseStabilizeData(const std::string& s, StabilizeData& out) {
    out = {};
    if (s.empty()) return false;
    const nlohmann::json j = nlohmann::json::parse(s, nullptr, /*allow_exceptions=*/false);
    if (!j.is_object() || j.value("v", 0) != 1) return false;
    try {
        StabilizeData d;
        d.assetId = j.value("asset", ObjectId(0));
        const auto& r = j.at("rate");
        d.rate = FrameRate(Rational{r.at(0).get<int64_t>(), r.at(1).get<int64_t>()});
        if (!d.rate.valid()) return false;
        d.start = j.value("start", Ticks(0));
        d.aspect = j.value("aspect", 16.0 / 9.0);
        if (!(d.aspect > 0.05 && d.aspect < 20)) return false;
        const size_t n = j.value("n", size_t(0));
        std::vector<uint8_t> bytes;
        if (!base64Decode(j.value("motion", std::string()), bytes) || bytes.size() != n * 6) return false;
        d.motion.resize(n);
        for (size_t i = 0; i < n; ++i) {
            auto v = [&](size_t k) { return double(int16_t(uint16_t(bytes[i * 6 + k * 2] | (bytes[i * 6 + k * 2 + 1] << 8)))); };
            d.motion[i] = {v(0) / kTransQ, v(1) / kTransQ, v(2) / kAngleQ};
        }
        out = std::move(d);
        return true;
    } catch (...) {
        return false;
    }
}

// =========================================================================================
// Analysis
// =========================================================================================

GrayImage toGray(const Image& rgba) {
    GrayImage g;
    g.width = rgba.width;
    g.height = rgba.height;
    g.px.resize(size_t(g.width) * size_t(g.height));
    for (int y = 0; y < g.height; ++y) {
        const uint8_t* p = rgba.row(y);
        for (int x = 0; x < g.width; ++x, p += 4)
            g.px[size_t(y) * size_t(g.width) + size_t(x)] = float((0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2]) / 255.0);
    }
    return g;
}

FrameMotion estimateMotion(const GrayImage& prev, const GrayImage& cur, bool rotation, double* confidence) {
    FrameMotion m;
    if (confidence) *confidence = 0;
    if (prev.width != cur.width || prev.height != cur.height || cur.width < 16 || cur.height < 16) return m;
    const int W = cur.width, H = cur.height;
    const double cx = W / 2.0, cy = H / 2.0;
    // 1. Global shift on the centre square.
    const int gn = std::min(128, floorPow2(std::min(W, H)));
    std::vector<cd> a, b;
    extractPatch(prev, cx, cy, gn, a);
    extractPatch(cur, cx, cy, gn, b);
    const Shift g = phaseCorrelate(a, b, gn);
    if (confidence) *confidence = std::max(0.0, g.peak);
    if (g.peak < 0.03) return m;  // nothing to track (flat picture, cut)
    const int gx = int(std::lround(g.dx)), gy = int(std::lround(g.dy));

    // 2. Blocks on a grid around the global shift.
    const int bn = std::min(64, std::max(16, floorPow2(std::min(W, H) / 2)));
    struct Obs {
        double qx, qy, dx, dy, w;  // previous position (centre-relative), displacement, weight
    };
    std::vector<Obs> obs;
    constexpr int nx = 4, ny = 3;
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const double bx = bn / 2.0 + (W - bn) * double(i) / (nx - 1);
            const double by = bn / 2.0 + (H - bn) * double(j) / (ny - 1);
            const double pbx = std::clamp(bx - gx, bn / 2.0, W - bn / 2.0);
            const double pby = std::clamp(by - gy, bn / 2.0, H - bn / 2.0);
            extractPatch(prev, pbx, pby, bn, a);
            extractPatch(cur, bx, by, bn, b);
            const Shift s = phaseCorrelate(a, b, bn);
            if (s.peak < 0.05 || std::abs(s.dx) > bn / 4.0 || std::abs(s.dy) > bn / 4.0) continue;
            // Patches start at rounded positions: use the rounded centres for the offset.
            const double rbx = std::lround(bx - bn / 2.0) + bn / 2.0, rby = std::lround(by - bn / 2.0) + bn / 2.0;
            const double rpx = std::lround(pbx - bn / 2.0) + bn / 2.0, rpy = std::lround(pby - bn / 2.0) + bn / 2.0;
            const double dx = rbx - rpx + s.dx, dy = rby - rpy + s.dy;
            obs.push_back({rbx - dx - cx, rby - dy - cy, dx, dy, s.peak});
        }

    double tx = g.dx, ty = g.dy, ang = 0;
    auto fit = [&](const std::vector<Obs>& o, bool withRotation) -> bool {
        double sw = 0, swx = 0, swy = 0;
        for (const auto& v : o) {
            sw += v.w;
            swx += v.w * v.dx;
            swy += v.w * v.dy;
        }
        if (sw <= 0) return false;
        if (!withRotation) {
            tx = swx / sw;
            ty = swy / sw;
            ang = 0;
            return true;
        }
        // Weighted least squares for (a, tx, ty): d = a * (-qy, qx) + t.
        double M[3][3] = {}, r[3] = {};
        for (const auto& v : o) {
            const double rowX[3] = {-v.qy, 1, 0}, rowY[3] = {v.qx, 0, 1};
            for (int p = 0; p < 3; ++p) {
                for (int q = 0; q < 3; ++q) M[p][q] += v.w * (rowX[p] * rowX[q] + rowY[p] * rowY[q]);
                r[p] += v.w * (rowX[p] * v.dx + rowY[p] * v.dy);
            }
        }
        // Gaussian elimination with partial pivoting.
        int idx[3] = {0, 1, 2};
        for (int c = 0; c < 3; ++c) {
            int piv = c;
            for (int k = c + 1; k < 3; ++k)
                if (std::abs(M[k][c]) > std::abs(M[piv][c])) piv = k;
            if (std::abs(M[piv][c]) < 1e-9) return false;
            if (piv != c) {
                for (int q = 0; q < 3; ++q) std::swap(M[c][q], M[piv][q]);
                std::swap(r[c], r[piv]);
                std::swap(idx[c], idx[piv]);
            }
            for (int k = c + 1; k < 3; ++k) {
                const double f = M[k][c] / M[c][c];
                for (int q = c; q < 3; ++q) M[k][q] -= f * M[c][q];
                r[k] -= f * r[c];
            }
        }
        double sol[3];
        for (int c = 2; c >= 0; --c) {
            double s = r[c];
            for (int q = c + 1; q < 3; ++q) s -= M[c][q] * sol[q];
            sol[c] = s / M[c][c];
        }
        if (!std::isfinite(sol[0]) || std::abs(sol[0]) > 0.3) return false;
        ang = sol[0];
        tx = sol[1];
        ty = sol[2];
        return true;
    };
    const bool useRotation = rotation && obs.size() >= 3;
    if (!obs.empty() && fit(obs, useRotation)) {
        // One outlier pass: drop blocks far from the fitted model (moving objects).
        std::vector<double> res;
        for (const auto& v : obs) res.push_back(std::hypot(v.dx - (-ang * v.qy + tx), v.dy - (ang * v.qx + ty)));
        std::vector<double> sorted = res;
        std::nth_element(sorted.begin(), sorted.begin() + std::ptrdiff_t(sorted.size() / 2), sorted.end());
        const double limit = std::max(0.75, 3.0 * sorted[sorted.size() / 2]);
        std::vector<Obs> kept;
        for (size_t i = 0; i < obs.size(); ++i)
            if (res[i] <= limit) kept.push_back(obs[i]);
        if (kept.size() != obs.size() && !kept.empty()) {
            const double ptx = tx, pty = ty, pa = ang;
            if (!fit(kept, rotation && kept.size() >= 3)) {
                tx = ptx;
                ty = pty;
                ang = pa;
            }
        }
    } else {
        tx = g.dx;
        ty = g.dy;
        ang = 0;
    }
    m.dx = tx / H;
    m.dy = ty / H;
    m.da = ang;
    return m;
}

StabilizeData analyzeFrames(const std::vector<Image>& frames, FrameRate rate, Ticks start, ObjectId assetId) {
    StabilizeData d;
    d.assetId = assetId;
    d.rate = rate;
    d.start = start;
    if (frames.empty()) return d;
    d.aspect = double(frames[0].width) / std::max(1, frames[0].height);
    d.motion.resize(frames.size());
    GrayImage prev = toGray(frames[0]);
    for (size_t i = 1; i < frames.size(); ++i) {
        GrayImage cur = toGray(frames[i]);
        d.motion[i] = estimateMotion(prev, cur, true);
        prev = std::move(cur);
    }
    // Store-and-parse so the result renders exactly like data read from a project.
    StabilizeData q;
    if (parseStabilizeData(stabilizeDataToString(d), q)) return q;
    return d;
}

StabilizeAnalysisResult analyzeStabilization(const std::string& utf8Path, ObjectId assetId, TimeRange range,
                                             const std::function<bool(double)>& progress) {
    StabilizeAnalysisResult res;
    VideoDecoder dec;
    std::string err;
    if (!dec.open(utf8Path, &err, /*hardware=*/false)) {
        res.error = err.empty() ? "cannot open the media file" : err;
        return res;
    }
    const MediaInfo& info = dec.info();
    if (!info.hasVideo || info.isStill) {
        res.error = "stabilization needs a video (not a still image or audio)";
        return res;
    }
    const FrameRate rate = info.frameRate.valid() ? info.frameRate : FrameRate(30, 1);
    const Ticks start = std::max<Ticks>(0, rate.floorToFrame(range.start));
    const Ticks end = info.duration > 0 ? std::min(range.end(), info.duration) : range.end();
    if (end <= start) {
        res.error = "the clip's media range is empty";
        return res;
    }
    const int64_t n = rate.ticksToFrame(end - start - 1) + 1;
    if (n > (int64_t(1) << 20)) {
        res.error = "the clip is too long to analyse in one pass";
        return res;
    }
    StabilizeData d;
    d.assetId = assetId;
    d.rate = rate;
    d.start = start;
    d.motion.assign(size_t(n), FrameMotion{});
    GrayImage prev;
    for (int64_t i = 0; i < n; ++i) {
        ImagePtr img = dec.frameAt(start + rate.frameToTicks(i), kStabilizeAnalysisSize, kStabilizeAnalysisSize);
        if (!img) {
            if (i == 0) {
                res.error = "cannot decode the first frame";
                return res;
            }
            continue;  // unreadable frame: no motion recorded (it repeats the previous one)
        }
        GrayImage cur = toGray(*img);
        if (i == 0) d.aspect = double(img->width) / std::max(1, img->height);
        if (!prev.px.empty()) d.motion[size_t(i)] = estimateMotion(prev, cur, true);
        prev = std::move(cur);
        if (progress && !progress(double(i + 1) / double(n))) {
            res.cancelled = true;
            return res;
        }
    }
    res.encoded = stabilizeDataToString(d);
    if (!parseStabilizeData(res.encoded, res.data)) {
        res.error = "internal error: analysis data does not round-trip";
        return res;
    }
    res.ok = true;
    return res;
}

// =========================================================================================
// Rendering
// =========================================================================================

namespace {

// Smallest zoom >= 1 (up to kMaxAutoZoom) for which the corrected picture covers the frame:
// every output corner maps inside the source, q = R(-a)(corner / z - t).
constexpr double kMaxAutoZoom = 3.0;
double requiredZoom(const StabilizeCorrection& c, double aspect) {
    const double hw = aspect / 2.0, hh = 0.5;
    const double cs = std::cos(c.da), sn = std::sin(c.da);
    auto inside = [&](double s) {
        for (int k = 0; k < 4; ++k) {
            const double px = (k & 1 ? hw : -hw) * s - c.dx, py = (k & 2 ? hh : -hh) * s - c.dy;
            const double qx = cs * px + sn * py, qy = -sn * px + cs * py;  // R(-a)
            if (std::abs(qx) > hw + 1e-9 || std::abs(qy) > hh + 1e-9) return false;
        }
        return true;
    };
    if (inside(1.0)) return 1.0;
    double lo = 1.0 / kMaxAutoZoom, hi = 1.0;  // inside(lo) assumed; hi fails
    if (!inside(lo)) return kMaxAutoZoom;
    for (int i = 0; i < 40; ++i) {
        const double mid = 0.5 * (lo + hi);
        (inside(mid) ? lo : hi) = mid;
    }
    return 1.0 / lo;
}

struct CorrectionTable {
    std::string data;
    double smoothness = 0;
    bool rotation = true;
    double aspect = 0;
    StabilizeData parsed;
    bool ok = false;
    std::vector<StabilizeCorrection> corr;  // zoom field = 1 (auto zoom kept separately)
    double autoZoom = 1;
};

std::shared_ptr<const CorrectionTable> buildTable(const std::string& data, double smoothness, bool rotation,
                                                  double aspect) {
    auto t = std::make_shared<CorrectionTable>();
    t->data = data;
    t->smoothness = smoothness;
    t->rotation = rotation;
    t->aspect = aspect;
    if (!parseStabilizeData(data, t->parsed)) return t;
    t->ok = true;
    const auto& mo = t->parsed.motion;
    const size_t n = mo.size();
    std::vector<std::array<double, 3>> path(n);
    std::array<double, 3> acc{0, 0, 0};
    for (size_t i = 0; i < n; ++i) {
        acc[0] += mo[i].dx;
        acc[1] += mo[i].dy;
        acc[2] += mo[i].da;
        path[i] = acc;
    }
    const double sigma = smoothness * 2.0 * t->parsed.rate.toDouble();
    t->corr.assign(n, StabilizeCorrection{});
    if (sigma >= 0.5 && n > 1) {
        const int radius = int(std::ceil(3.0 * sigma));
        std::vector<double> w(size_t(radius) + 1);
        for (int k = 0; k <= radius; ++k) w[size_t(k)] = std::exp(-double(k) * k / (2.0 * sigma * sigma));
        for (size_t i = 0; i < n; ++i) {
            std::array<double, 3> s{0, 0, 0};
            double sw = 0;
            const int64_t lo = std::max<int64_t>(0, int64_t(i) - radius), hi = std::min<int64_t>(int64_t(n) - 1, int64_t(i) + radius);
            for (int64_t k = lo; k <= hi; ++k) {
                const double wk = w[size_t(std::llabs(k - int64_t(i)))];
                for (int c = 0; c < 3; ++c) s[size_t(c)] += wk * path[size_t(k)][size_t(c)];
                sw += wk;
            }
            StabilizeCorrection& c = t->corr[i];
            c.dx = s[0] / sw - path[i][0];
            c.dy = s[1] / sw - path[i][1];
            c.da = rotation ? s[2] / sw - path[i][2] : 0.0;
        }
    }
    for (const auto& c : t->corr) t->autoZoom = std::max(t->autoZoom, requiredZoom(c, aspect));
    return t;
}

std::shared_ptr<const CorrectionTable> correctionTable(const std::string& data, double smoothness, bool rotation,
                                                       double aspect) {
    aspect = std::round(aspect * 1000.0) / 1000.0;
    static std::mutex m;
    static std::vector<std::shared_ptr<const CorrectionTable>> cache;  // most recent last, at most 4
    {
        std::lock_guard l(m);
        for (auto it = cache.begin(); it != cache.end(); ++it) {
            const auto& e = *it;
            if (e->smoothness == smoothness && e->rotation == rotation && e->aspect == aspect && e->data == data) {
                auto hit = e;
                cache.erase(it);
                cache.push_back(hit);
                return hit;
            }
        }
    }
    auto t = buildTable(data, smoothness, rotation, aspect);  // outside the lock (may take a few ms)
    std::lock_guard l(m);
    cache.push_back(t);
    if (cache.size() > 4) cache.erase(cache.begin());
    return t;
}

}  // namespace

StabilizeCorrection stabilizeCorrectionAt(const std::string& data, const StabilizeParams& p, Ticks mediaTime,
                                          double aspect) {
    if (data.empty() || !(aspect > 0)) return {};
    const auto t = correctionTable(data, std::clamp(p.smoothness, 0.0, 1.0), p.rotation, aspect);
    if (!t->ok) return {};
    const int64_t i = t->parsed.frameAt(mediaTime);
    if (i < 0) return {};
    StabilizeCorrection c = t->corr[size_t(i)];
    c.zoom = (p.autoZoom ? t->autoZoom : 1.0) * (1.0 + std::clamp(p.zoom, 0.0, 1.0));
    return c;
}

void applyStabilization(Image& img, const std::string& data, const StabilizeParams& p, Ticks mediaTime) {
    if (img.empty() || data.empty()) return;
    const StabilizeCorrection c = stabilizeCorrectionAt(data, p, mediaTime, double(img.width) / img.height);
    if (c.identity()) return;
    const int W = img.width, H = img.height;
    const std::vector<uint8_t> src = img.pixels;
    const double cx = W / 2.0, cy = H / 2.0;
    const double cs = std::cos(c.da), sn = std::sin(c.da);
    const double tx = c.dx * H, ty = c.dy * H, iz = 1.0 / c.zoom;
    std::atomic<bool> uncovered{false};
    detail::parallelFor(H, 8, [&](int y0, int y1) {
        bool any = false;
        for (int y = y0; y < y1; ++y) {
            uint8_t* dp = img.row(y);
            const double vy0 = (y + 0.5 - cy) * iz - ty;
            for (int x = 0; x < W; ++x, dp += 4) {
                const double vx = (x + 0.5 - cx) * iz - tx;
                // q = c + R(-a) v, then pixel-centre convention for bilinear sampling.
                const double u = cs * vx + sn * vy0 + cx - 0.5;
                const double v = -sn * vx + cs * vy0 + cy - 0.5;
                if (u < -0.5 || v < -0.5 || u > W - 0.5 || v > H - 0.5) {
                    dp[0] = dp[1] = dp[2] = dp[3] = 0;
                    any = true;
                    continue;
                }
                const int ix = std::clamp(int(std::floor(u)), 0, W - 1), iy = std::clamp(int(std::floor(v)), 0, H - 1);
                const int ix1 = std::min(ix + 1, W - 1), iy1 = std::min(iy + 1, H - 1);
                const double fx = std::clamp(u - ix, 0.0, 1.0), fy = std::clamp(v - iy, 0.0, 1.0);
                const uint8_t* r0 = src.data() + (size_t(iy) * size_t(W)) * 4;
                const uint8_t* r1 = src.data() + (size_t(iy1) * size_t(W)) * 4;
                for (int ch = 0; ch < 4; ++ch) {
                    const double top = r0[ix * 4 + ch] * (1 - fx) + r0[ix1 * 4 + ch] * fx;
                    const double bot = r1[ix * 4 + ch] * (1 - fx) + r1[ix1 * 4 + ch] * fx;
                    const double o = top * (1 - fy) + bot * fy + 0.5;
                    dp[ch] = uint8_t(o >= 255.0 ? 255 : o <= 0.0 ? 0 : int(o));
                }
            }
        }
        if (any) uncovered = true;
    });
    if (uncovered) img.hasAlpha = true;
}

}  // namespace vela
