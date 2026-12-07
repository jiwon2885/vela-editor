// Stabilization tests (T2-STAB): motion estimation on generated shaky footage with a known
// random walk, data round trip, the corrective warp, file analysis through the decoder and
// rendering through FrameRenderer by media time.
#include "vela/core/ProjectIO.h"
#include "vela/core/Timeline.h"
#include "vela/media/Effects.h"
#include "vela/media/Export.h"
#include "vela/media/Render.h"
#include "vela/media/Stabilize.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <random>
#include <string>
#include <vector>

using namespace vela;
using Catch::Approx;

namespace {

namespace fs = std::filesystem;

fs::path stabDir() {
    static fs::path d = [] {
        auto p = fs::temp_directory_path() / ("vela-stab-" + std::to_string(std::random_device{}()));
        fs::create_directories(p);
        return p;
    }();
    return d;
}

// Deterministic value-noise texture (two octaves): plenty of detail for phase correlation.
struct Texture {
    int w = 0, h = 0;
    std::vector<float> v;
    float at(double x, double y) const {
        x = std::clamp(x, 0.0, double(w - 1));
        y = std::clamp(y, 0.0, double(h - 1));
        const int x0 = std::min(int(x), w - 2), y0 = std::min(int(y), h - 2);
        const double fx = x - x0, fy = y - y0;
        auto p = [&](int xx, int yy) { return double(v[size_t(yy) * size_t(w) + size_t(xx)]); };
        return float((p(x0, y0) * (1 - fx) + p(x0 + 1, y0) * fx) * (1 - fy) + (p(x0, y0 + 1) * (1 - fx) + p(x0 + 1, y0 + 1) * fx) * fy);
    }
};

Texture makeTexture(int w, int h, uint32_t seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> U(0.f, 1.f);
    auto grid = [&](int cell) {
        const int gw = w / cell + 2, gh = h / cell + 2;
        std::vector<float> g(size_t(gw) * size_t(gh));
        for (auto& x : g) x = U(rng);
        return std::make_pair(g, gw);
    };
    const auto [g1, w1] = grid(9);
    const auto [g2, w2] = grid(3);
    Texture t;
    t.w = w;
    t.h = h;
    t.v.resize(size_t(w) * size_t(h));
    auto sample = [](const std::vector<float>& g, int gw, int cell, int x, int y) {
        const double gx = double(x) / cell, gy = double(y) / cell;
        const int x0 = int(gx), y0 = int(gy);
        const double fx = gx - x0, fy = gy - y0;
        auto p = [&](int xx, int yy) { return double(g[size_t(yy) * size_t(gw) + size_t(xx)]); };
        return (p(x0, y0) * (1 - fx) + p(x0 + 1, y0) * fx) * (1 - fy) + (p(x0, y0 + 1) * (1 - fx) + p(x0 + 1, y0 + 1) * fx) * fy;
    };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            t.v[size_t(y) * size_t(w) + size_t(x)] = float(0.65 * sample(g1, w1, 9, x, y) + 0.35 * sample(g2, w2, 3, x, y));
    return t;
}

// A W x H view of the texture: centre at (cx, cy) in texture pixels, rotated by `angle`
// (radians, clockwise on screen) — the content appears rotated by -angle.
Image view(const Texture& t, int W, int H, double cx, double cy, double angle = 0) {
    Image img(W, H);
    const double cs = std::cos(angle), sn = std::sin(angle);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const double px = x + 0.5 - W / 2.0, py = y + 0.5 - H / 2.0;
            const double sx = cx + cs * px - sn * py - 0.5, sy = cy + sn * px + cs * py - 0.5;
            const float v = t.at(sx, sy);
            uint8_t* p = img.row(y) + size_t(x) * 4;
            const uint8_t b = uint8_t(std::clamp(int(std::lround(v * 255.f)), 0, 255));
            p[0] = b;
            p[1] = uint8_t(255 - b / 2);
            p[2] = uint8_t(b / 2 + 40);
            p[3] = 255;
        }
    return img;
}

struct Shaky {
    std::vector<Image> frames;
    std::vector<int> ox, oy;  // camera offset per frame (texture pixels)
};

// Camera on a random walk: integer steps in [-4, 4] px per frame on both axes.
Shaky shakyFootage(int n, uint32_t seed, int W = 320, int H = 180) {
    constexpr int M = 60;
    static const Texture tex = makeTexture(320 + 2 * M + 8, 180 + 2 * M + 8, 1234);
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> step(-4, 4);
    Shaky s;
    int x = 0, y = 0;
    for (int i = 0; i < n; ++i) {
        if (i > 0) {
            x = std::clamp(x + step(rng), -M + 2, M - 2);
            y = std::clamp(y + step(rng), -M + 2, M - 2);
        }
        s.ox.push_back(x);
        s.oy.push_back(y);
        s.frames.push_back(view(tex, W, H, tex.w / 2.0 + x, tex.h / 2.0 + y));
    }
    return s;
}

// Mean inter-frame motion (pixels) of a frame sequence, measured with the estimator.
double meanMotionPx(const std::vector<Image>& frames) {
    double sum = 0;
    for (size_t i = 1; i < frames.size(); ++i) {
        const FrameMotion m = estimateMotion(toGray(frames[i - 1]), toGray(frames[i]), false);
        sum += std::hypot(m.dx, m.dy) * frames[i].height;
    }
    return sum / double(frames.size() - 1);
}

std::string pathUtf8(const fs::path& p) { return pathToUtf8(p); }

}  // namespace

TEST_CASE("stabilization data round-trips compactly and is indexed by media time", "[stabilize]") {
    StabilizeData d;
    d.assetId = 42;
    d.rate = FrameRate(30000, 1001);
    d.start = d.rate.frameToTicks(10);
    d.aspect = 16.0 / 9.0;
    for (int i = 0; i < 300; ++i) d.motion.push_back({0.001 * std::sin(i * 0.1), -0.002 * std::cos(i * 0.3), 1e-4 * (i % 7)});
    d.motion[0] = {};
    const std::string s = stabilizeDataToString(d);
    CHECK(s.size() < 300 * 9 + 200);  // ~8 characters per frame
    StabilizeData q;
    REQUIRE(parseStabilizeData(s, q));
    CHECK(q.assetId == 42);
    CHECK(q.rate == d.rate);
    CHECK(q.start == d.start);
    REQUIRE(q.motion.size() == d.motion.size());
    for (size_t i = 0; i < d.motion.size(); ++i) {
        CHECK(q.motion[i].dx == Approx(d.motion[i].dx).margin(1.0 / 8192));
        CHECK(q.motion[i].dy == Approx(d.motion[i].dy).margin(1.0 / 8192));
        CHECK(q.motion[i].da == Approx(d.motion[i].da).margin(1e-5));
    }
    CHECK(stabilizeDataToString(q) == s);  // quantisation is stable
    // Media-time indexing: frame 10 of the media is data frame 0; outside = -1.
    CHECK(q.frameAt(d.rate.frameToTicks(9)) == -1);
    CHECK(q.frameAt(d.rate.frameToTicks(10)) == 0);
    CHECK(q.frameAt(d.rate.frameToTicks(10) + 1) == 0);
    CHECK(q.frameAt(d.rate.frameToTicks(309)) == 299);
    CHECK(q.frameAt(d.rate.frameToTicks(310)) == -1);
    // Damaged data is rejected (the effect then renders as identity).
    StabilizeData bad;
    CHECK_FALSE(parseStabilizeData("", bad));
    CHECK_FALSE(parseStabilizeData("{", bad));
    CHECK_FALSE(parseStabilizeData(R"({"v":1,"rate":[30,1],"n":2,"motion":"AAAA"})", bad));
    CHECK_FALSE(parseStabilizeData(R"({"v":2,"rate":[30,1],"n":0,"motion":""})", bad));
}

TEST_CASE("phase correlation recovers known translations and a small rotation", "[stabilize]") {
    const Texture tex = makeTexture(480, 320, 99);
    const Image base = view(tex, 320, 180, 240, 160);
    for (auto [sx, sy] : {std::pair{3, -2}, std::pair{-7, 5}, std::pair{12, 9}, std::pair{0, 0}, std::pair{-25, -14}}) {
        INFO("shift " << sx << "," << sy);
        // The camera moves by (sx, sy): the content moves by (-sx, -sy).
        const Image moved = view(tex, 320, 180, 240 + sx, 160 + sy);
        double conf = 0;
        const FrameMotion m = estimateMotion(toGray(base), toGray(moved), true, &conf);
        CHECK(conf > 0.1);
        CHECK(m.dx * 180 == Approx(-sx).margin(0.3));
        CHECK(m.dy * 180 == Approx(-sy).margin(0.3));
        CHECK(std::abs(m.da) < 0.002);
    }
    // Camera rotated clockwise by 0.8 degrees: content rotates counter-clockwise on screen.
    const double angle = 0.8 * std::numbers::pi / 180.0;
    const Image rotated = view(tex, 320, 180, 240, 160, angle);
    const FrameMotion r = estimateMotion(toGray(base), toGray(rotated), true);
    CHECK(r.da == Approx(-angle).margin(0.004));
    CHECK(std::abs(r.dx * 180) < 0.6);
    CHECK(std::abs(r.dy * 180) < 0.6);
    // A flat picture has nothing to track: no motion, low confidence.
    Image flat(320, 180);
    std::fill(flat.pixels.begin(), flat.pixels.end(), uint8_t(128));
    double conf = 1;
    const FrameMotion z = estimateMotion(toGray(flat), toGray(flat), true, &conf);
    CHECK(z.dx == 0);
    CHECK(z.dy == 0);
    CHECK(conf < 0.03);
}

TEST_CASE("stabilization of generated shaky footage removes most inter-frame motion", "[stabilize]") {
    const Shaky s = shakyFootage(60, 7);
    const FrameRate rate(30, 1);
    const StabilizeData d = analyzeFrames(s.frames, rate, 0, 5);
    REQUIRE(d.motion.size() == 60);
    // The estimated per-frame motion follows the known random walk (content moves opposite
    // to the camera).
    double maxErr = 0;
    for (size_t i = 1; i < 60; ++i) {
        maxErr = std::max(maxErr, std::abs(d.motion[i].dx * 180 + (s.ox[i] - s.ox[i - 1])));
        maxErr = std::max(maxErr, std::abs(d.motion[i].dy * 180 + (s.oy[i] - s.oy[i - 1])));
    }
    CHECK(maxErr < 0.5);

    const std::string data = stabilizeDataToString(d);
    StabilizeParams p;
    p.smoothness = 1.0;
    std::vector<Image> out;
    for (size_t i = 0; i < s.frames.size(); ++i) {
        Image f = s.frames[i];
        applyStabilization(f, data, p, rate.frameToTicks(int64_t(i)));
        CHECK_FALSE(f.hasAlpha);  // auto zoom: no uncovered border
        out.push_back(std::move(f));
    }
    const double before = meanMotionPx(s.frames), after = meanMotionPx(out);
    INFO("mean motion before " << before << " px, after " << after << " px");
    CHECK(before > 2.5);
    CHECK(after < 0.25 * before);

    // Correction values: the auto zoom covers the largest correction; a stronger smoothness
    // never needs less zoom; without auto zoom there is a border somewhere.
    const StabilizeCorrection c = stabilizeCorrectionAt(data, p, rate.frameToTicks(30), 320.0 / 180.0);
    CHECK(c.zoom > 1.0);
    CHECK(c.zoom < 2.0);
    StabilizeParams noZoom = p;
    noZoom.autoZoom = false;
    bool border = false;
    for (int i = 0; i < 60 && !border; ++i) {
        Image f = s.frames[size_t(i)];
        applyStabilization(f, data, noZoom, rate.frameToTicks(i));
        border = f.hasAlpha;
    }
    CHECK(border);
    // Smoothness 0 = no correction (identity); outside the analysed range = identity.
    StabilizeParams none = p;
    none.smoothness = 0;
    CHECK(stabilizeCorrectionAt(data, none, rate.frameToTicks(30), 16.0 / 9.0).identity());
    CHECK(stabilizeCorrectionAt(data, p, rate.frameToTicks(60), 16.0 / 9.0).identity());
    CHECK(stabilizeCorrectionAt(data, p, -1, 16.0 / 9.0).identity());
    Image same = s.frames[3];
    applyStabilization(same, data, none, rate.frameToTicks(3));
    CHECK(same.pixels == s.frames[3].pixels);
    // Deterministic: the same frame renders bit-identically every time.
    Image a = s.frames[17], b = s.frames[17];
    applyStabilization(a, data, p, rate.frameToTicks(17));
    applyStabilization(b, data, p, rate.frameToTicks(17));
    CHECK(a.pixels == b.pixels);
}

TEST_CASE("stabilize effect: file analysis, renderer applies it by media time, identity outside the range", "[stabilize]") {
    initMediaLibrary();
    const Shaky s = shakyFootage(60, 21);
    const std::string file = pathUtf8(stabDir() / "shaky.mp4");
    {
        MediaWriter w;
        WriterParams wp;
        wp.width = 320;
        wp.height = 180;
        wp.frameRate = FrameRate(30, 1);
        wp.codec = VideoCodec::MPEG4;
        wp.videoBitrate = 6'000'000;
        wp.audioCodec = AudioCodec::None;
        std::string err;
        REQUIRE(w.open(file, wp, &err));
        for (const auto& f : s.frames) REQUIRE(w.writeVideo(f));
        REQUIRE(w.finish(&err));
    }
    const ProbeResult pr = probeMedia(file);
    REQUIRE(pr.ok);
    Project proj;
    Asset a;
    a.id = proj.allocateId();
    a.path = file;
    a.name = "shaky.mp4";
    a.info = pr.info;
    proj.assets[a.id] = a;

    // Cancel: nothing is produced.
    const StabilizeAnalysisResult cancelled = analyzeStabilization(file, a.id, {0, a.info.duration}, [](double f) { return f < 0.3; });
    CHECK(cancelled.cancelled);
    CHECK_FALSE(cancelled.ok);

    double lastProgress = 0;
    const StabilizeAnalysisResult res = analyzeStabilization(file, a.id, {0, a.info.duration}, [&](double f) {
        lastProgress = f;
        return true;
    });
    REQUIRE(res.ok);
    CHECK(lastProgress == Approx(1.0));
    REQUIRE(res.data.motion.size() == 60);
    CHECK(res.data.assetId == a.id);
    CHECK(res.data.aspect == Approx(320.0 / 180.0).margin(0.01));
    double maxErr = 0;
    for (size_t i = 1; i < 60; ++i) {
        maxErr = std::max(maxErr, std::abs(res.data.motion[i].dx * 180 + (s.ox[i] - s.ox[i - 1])));
        maxErr = std::max(maxErr, std::abs(res.data.motion[i].dy * 180 + (s.oy[i] - s.oy[i - 1])));
    }
    // Through MPEG-4 compression and the decoder's scaling: ~1 px at 180 lines (measured
    // 0.9-1.02 px across platforms' decoders); the random walk itself moves several px.
    CHECK(maxErr < 1.5);

    Sequence seq;
    seq.id = proj.allocateId();
    seq.format = {320, 180, FrameRate(30, 1)};
    Timeline tl(seq, proj.nextId);
    Clip c = tl.makeMediaClip(a, 0, a.info.duration);
    Effect e = makeEffect("stabilize");
    e.params["smoothness"].value = 1.0;
    e.data = res.encoded;
    c.effects = {e};
    const ObjectId id = c.id;
    REQUIRE(tl.append(c));
    FrameRenderer fr;
    auto renderAll = [&] {
        std::vector<Image> v;
        for (int i = 0; i < 60; ++i) v.push_back(*fr.render(proj, seq, seq.format.frameRate.frameToTicks(i), 320, 180));
        return v;
    };
    const std::vector<Image> stabilized = renderAll();
    std::vector<Effect> off = tl.find(id)->clip->effects;
    off[0].enabled = false;
    REQUIRE(tl.setEffects(id, off));
    const std::vector<Image> plain = renderAll();
    const double before = meanMotionPx(plain), after = meanMotionPx(stabilized);
    INFO("rendered mean motion before " << before << " px, after " << after << " px");
    CHECK(after < 0.3 * before);

    // Analysis of the first second only: later frames are not corrected (identity).
    const StabilizeAnalysisResult part = analyzeStabilization(file, a.id, {0, kTicksPerSecond});
    REQUIRE(part.ok);
    CHECK(part.data.motion.size() == 30);
    std::vector<Effect> partial = off;
    partial[0].enabled = true;
    partial[0].data = part.encoded;
    REQUIRE(tl.setEffects(id, partial));
    const ImagePtr late = fr.render(proj, seq, seq.format.frameRate.frameToTicks(45), 320, 180);
    CHECK(late->pixels == plain[45].pixels);
    const ImagePtr early = fr.render(proj, seq, seq.format.frameRate.frameToTicks(10), 320, 180);
    CHECK(early->pixels != plain[10].pixels);

    // A retimed clip looks frames up by media time: at 50 % the timeline frame 20 shows
    // media frame 10, corrected exactly like media frame 10 at 100 %.
    std::vector<Effect> full = partial;
    full[0].data = res.encoded;
    REQUIRE(tl.setEffects(id, full));
    REQUIRE(tl.setSpeed(id, Rational{1, 2}));
    const ImagePtr slow = fr.render(proj, seq, seq.format.frameRate.frameToTicks(20), 320, 180);
    CHECK(slow->pixels == stabilized[10].pixels);

    // Unknown asset or damaged data render as identity (never crash).
    std::vector<Effect> damaged = full;
    damaged[0].data = "{not json";
    REQUIRE(tl.setEffects(id, damaged));
    REQUIRE(tl.setSpeed(id, Rational{1, 1}));
    CHECK(fr.render(proj, seq, seq.format.frameRate.frameToTicks(12), 320, 180)->pixels == plain[12].pixels);
}
