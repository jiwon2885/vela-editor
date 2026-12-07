// Effect, LUT and scope tests. Test images are built locally (no FFmpeg needed).
#include "vela/media/Effects.h"
#include "vela/media/Render.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace vela;
using Catch::Approx;

namespace {

namespace fs = std::filesystem;

Image solid(int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    Image img(w, h);
    for (size_t i = 0; i < img.pixels.size(); i += 4) {
        img.pixels[i] = r;
        img.pixels[i + 1] = g;
        img.pixels[i + 2] = b;
        img.pixels[i + 3] = a;
    }
    return img;
}

// Colourful deterministic pattern: gradients plus a few saturated blocks.
Image pattern(int w, int h) {
    Image img(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t* p = img.row(y) + size_t(x) * 4;
            p[0] = uint8_t(x * 255 / std::max(1, w - 1));
            p[1] = uint8_t(y * 255 / std::max(1, h - 1));
            p[2] = uint8_t(((x / 8) + (y / 8)) % 2 ? 220 : 30);
            p[3] = 255;
        }
    return img;
}

Image checker(int w, int h, int cell, uint8_t lo, uint8_t hi) {
    Image img(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const uint8_t v = ((x / cell) + (y / cell)) % 2 ? hi : lo;
            uint8_t* p = img.row(y) + size_t(x) * 4;
            p[0] = p[1] = p[2] = v;
            p[3] = 255;
        }
    return img;
}

const uint8_t* px(const Image& img, int x, int y) { return img.row(y) + size_t(x) * 4; }

double meanChannel(const Image& img, int c) {
    double s = 0;
    for (size_t i = 0; i < img.pixels.size(); i += 4) s += img.pixels[i + size_t(c)];
    return s / double(size_t(img.width) * size_t(img.height));
}

double variance(const Image& img) {
    const double m = meanChannel(img, 0);
    double s = 0;
    for (size_t i = 0; i < img.pixels.size(); i += 4) s += (img.pixels[i] - m) * (img.pixels[i] - m);
    return s / double(size_t(img.width) * size_t(img.height));
}

double srgbToLinear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }

Effect withParams(const std::string& type, std::initializer_list<std::pair<const char*, double>> values) {
    Effect e = makeEffect(type);
    for (const auto& [k, v] : values) e.params[k].value = v;
    return e;
}

Image applied(const Effect& e, Image img, Ticks t = 0) {
    applyEffect(e, img, t);
    return img;
}

bool samePixels(const Image& a, const Image& b) {
    return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

struct TempDir {
    fs::path path;
    TempDir() {
        std::mt19937_64 rng(uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()));
        path = fs::temp_directory_path() / ("vela_effects_test_" + std::to_string(rng()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string write(const std::string& name, const std::string& content) const {
        const fs::path p = path / name;
        std::ofstream(p, std::ios::binary) << content;
        const auto u8 = p.u8string();
        return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
    }
};

// .cube writer: f(r,g,b) -> output, red fastest.
template <class F>
std::string cubeText(int n, F f, const std::string& header = "") {
    std::string s = "# test LUT\nTITLE \"test\"\n" + header + "LUT_3D_SIZE " + std::to_string(n) + "\n";
    for (int b = 0; b < n; ++b)
        for (int g = 0; g < n; ++g)
            for (int r = 0; r < n; ++r) {
                double in[3] = {r / double(n - 1), g / double(n - 1), b / double(n - 1)};
                double o[3];
                f(in, o);
                s += std::to_string(o[0]) + " " + std::to_string(o[1]) + " " + std::to_string(o[2]) + "\n";
            }
    return s;
}

}  // namespace

// ---------------------------------------------------------------------------------
TEST_CASE("effect registry lists the expected effects with valid specs", "[effects]") {
    const std::vector<std::string> expected = {"color",      "color-wheels", "lut",      "blur",        "sharpen",
                                               "chroma-key", "crop",         "flip",     "vignette",    "black-white",
                                               "mask-rect",  "mask-ellipse", "curves",   "hue-sat",     "stabilize"};
    const auto& list = videoEffects();
    // Built-ins first; plug-in effects (if any were loaded in this process) follow them.
    REQUIRE(list.size() >= expected.size());
    for (size_t i = expected.size(); i < list.size(); ++i) CHECK(list[i].type.rfind("plugin:", 0) == 0);
    std::set<std::string> types;
    for (size_t i = 0; i < list.size(); ++i) {
        if (i < expected.size()) CHECK(list[i].type == expected[i]);
        CHECK_FALSE(list[i].name.empty());
        CHECK_FALSE(list[i].category.empty());
        types.insert(list[i].type);
        for (const auto& p : list[i].params) {
            CHECK_FALSE(p.label.empty());
            CHECK(p.min < p.max);
            CHECK(p.def >= p.min);
            CHECK(p.def <= p.max);
        }
        REQUIRE(findEffect(list[i].type) == &list[i]);
    }
    CHECK(types.size() == list.size());
    CHECK(findEffect("does-not-exist") == nullptr);
    CHECK(findEffect("lut")->needsData);
    CHECK_FALSE(findEffect("color")->needsData);
}

TEST_CASE("makeEffect creates instances with the specified defaults", "[effects]") {
    struct Def {
        const char* type;
        std::vector<std::pair<const char*, double>> params;
    };
    const std::vector<Def> defs = {
        {"color", {{"exposure", 0}, {"contrast", 0}, {"saturation", 1}, {"temperature", 0}, {"tint", 0}, {"brightness", 0}}},
        {"color-wheels", {{"lift_r", 0}, {"lift_g", 0}, {"lift_b", 0}, {"gamma_r", 0}, {"gamma_g", 0}, {"gamma_b", 0},
                          {"gain_r", 0}, {"gain_g", 0}, {"gain_b", 0}}},
        {"lut", {{"intensity", 1}}},
        {"blur", {{"radius", 10}}},
        {"sharpen", {{"amount", 0.5}}},
        {"chroma-key", {{"key_hue", 120}, {"tolerance", 0.25}, {"softness", 0.1}, {"spill", 0.5}}},
        {"crop", {{"left", 0}, {"right", 0}, {"top", 0}, {"bottom", 0}}},
        {"flip", {{"horizontal", 1}, {"vertical", 0}}},
        {"vignette", {{"amount", 0.5}, {"size", 0.5}}},
        {"black-white", {{"amount", 1}}},
        {"curves", {{"mix", 1}}},
        {"hue-sat", {{"hue", 0}, {"range", 30}, {"softness", 30}, {"hue_shift", 0}, {"saturation", 1}, {"lightness", 0}}},
        {"stabilize", {{"smoothness", 0.5}, {"zoom", 0}, {"auto_zoom", 1}, {"rotation", 1}}},
    };
    for (const auto& d : defs) {
        INFO(d.type);
        const Effect e = makeEffect(d.type);
        CHECK(e.type == d.type);
        CHECK(e.enabled);
        CHECK(e.data.empty());
        REQUIRE(e.params.size() == d.params.size());
        for (const auto& [name, value] : d.params) {
            INFO(name);
            REQUIRE(e.params.count(name) == 1);
            CHECK(e.params.at(name).value == Approx(value));
            CHECK(e.params.at(name).keys.empty());
        }
    }
}

TEST_CASE("identity parameters leave the image unchanged", "[effects]") {
    const Image src = pattern(64, 48);
    CHECK(samePixels(applied(makeEffect("color"), src), src));
    CHECK(samePixels(applied(makeEffect("color-wheels"), src), src));
    CHECK(samePixels(applied(withParams("sharpen", {{"amount", 0}}), src), src));
    CHECK(samePixels(applied(withParams("blur", {{"radius", 0}}), src), src));
    CHECK(samePixels(applied(withParams("vignette", {{"amount", 0}}), src), src));
    CHECK(samePixels(applied(withParams("black-white", {{"amount", 0}}), src), src));
    {
        const Image out = applied(makeEffect("crop"), src);
        CHECK(samePixels(out, src));
        CHECK_FALSE(out.hasAlpha);
    }
    {
        Effect e = withParams("flip", {{"horizontal", 0}, {"vertical", 0}});
        CHECK(samePixels(applied(e, src), src));
    }
    // LUT with intensity 0, and LUT with a missing file, are no-ops.
    TempDir dir;
    Effect lut = withParams("lut", {{"intensity", 0}});
    lut.data = dir.write("swap0.cube", cubeText(2, [](const double* i, double* o) {
                             o[0] = i[2]; o[1] = i[1]; o[2] = i[0];
                         }));
    CHECK(samePixels(applied(lut, src), src));
    Effect missing = makeEffect("lut");
    missing.data = (dir.path / "missing.cube").string();
    CHECK(samePixels(applied(missing, src), src));
    Effect noPath = makeEffect("lut");
    CHECK(samePixels(applied(noPath, src), src));
}

TEST_CASE("disabled and unknown effects leave the image unchanged", "[effects]") {
    const Image src = pattern(32, 32);
    Effect e = makeEffect("black-white");
    e.enabled = false;
    CHECK(samePixels(applied(e, src), src));
    Effect unknown;
    unknown.type = "no-such-effect";
    CHECK(samePixels(applied(unknown, src), src));
    Image empty;
    applyEffect(makeEffect("blur"), empty, 0);  // must not crash
    CHECK(empty.empty());
}

TEST_CASE("color: exposure +1 doubles linear light of mid grey", "[effects][color]") {
    const Image src = solid(16, 16, 128, 128, 128);
    const Image out = applied(withParams("color", {{"exposure", 1}}), src);
    const double ratio = srgbToLinear(px(out, 5, 5)[0] / 255.0) / srgbToLinear(128 / 255.0);
    CHECK(ratio == Approx(2.0).epsilon(0.05));
    CHECK(px(out, 5, 5)[0] == px(out, 5, 5)[1]);
    CHECK(px(out, 5, 5)[3] == 255);
    const Image darker = applied(withParams("color", {{"exposure", -1}}), src);
    CHECK(px(darker, 0, 0)[0] < 128);
}

TEST_CASE("color: saturation, contrast, temperature, tint, brightness", "[effects][color]") {
    const Image src = pattern(64, 32);
    const Image grey = applied(withParams("color", {{"saturation", 0}}), src);
    for (size_t i = 0; i < grey.pixels.size(); i += 4) {
        REQUIRE(std::abs(int(grey.pixels[i]) - int(grey.pixels[i + 1])) <= 1);
        REQUIRE(std::abs(int(grey.pixels[i + 1]) - int(grey.pixels[i + 2])) <= 1);
    }
    const Image mid = solid(4, 4, 128, 128, 128);
    const Image warm = applied(withParams("color", {{"temperature", 1}}), mid);
    CHECK(px(warm, 0, 0)[0] > 128);
    CHECK(px(warm, 0, 0)[2] < 128);
    const Image magenta = applied(withParams("color", {{"tint", 1}}), mid);
    CHECK(px(magenta, 0, 0)[1] < px(magenta, 0, 0)[0]);
    const Image brighter = applied(withParams("color", {{"brightness", 0.5}}), mid);
    CHECK(px(brighter, 0, 0)[0] > 128);
    const Image twoTone = checker(16, 16, 4, 64, 192);
    const Image contrasty = applied(withParams("color", {{"contrast", 0.5}}), twoTone);
    CHECK(variance(contrasty) > variance(twoTone));
    const Image flat = applied(withParams("color", {{"contrast", -1}}), twoTone);
    CHECK(variance(flat) < 1.0);
}

TEST_CASE("color: keyframed exposure differs over time", "[effects][color][keyframes]") {
    const FrameRate fps{30, 1};
    Effect e = makeEffect("color");
    e.params["exposure"].keys = {{0, 0.0, Interp::Linear}, {fps.frameToTicks(10), 2.0, Interp::Linear}};
    const Image src = solid(8, 8, 100, 100, 100);
    const Image at0 = applied(e, src, 0);
    const Image at5 = applied(e, src, fps.frameToTicks(5));
    const Image at10 = applied(e, src, fps.frameToTicks(10));
    CHECK(samePixels(at0, src));  // exposure 0 at t=0
    CHECK(px(at5, 0, 0)[0] > px(at0, 0, 0)[0]);
    CHECK(px(at10, 0, 0)[0] > px(at5, 0, 0)[0]);
    const double ratio = srgbToLinear(px(at10, 0, 0)[0] / 255.0) / srgbToLinear(100 / 255.0);
    CHECK(ratio == Approx(4.0).epsilon(0.05));
}

TEST_CASE("color-wheels: lift, gamma and gain behave per channel", "[effects][color]") {
    const Image mid = solid(4, 4, 128, 128, 128);
    const Image gainR = applied(withParams("color-wheels", {{"gain_r", 0.5}}), mid);
    CHECK(px(gainR, 0, 0)[0] == 192);
    CHECK(px(gainR, 0, 0)[1] == 128);
    CHECK(px(gainR, 0, 0)[2] == 128);
    const Image black = solid(4, 4, 0, 0, 0);
    const Image liftB = applied(withParams("color-wheels", {{"lift_b", 0.5}}), black);
    CHECK(px(liftB, 0, 0)[2] > 40);
    CHECK(px(liftB, 0, 0)[0] == 0);
    const Image white = solid(4, 4, 255, 255, 255);
    CHECK(px(applied(withParams("color-wheels", {{"lift_g", 0.5}}), white), 0, 0)[1] == 255);  // lift keeps white
    const Image gammaG = applied(withParams("color-wheels", {{"gamma_g", 1}}), mid);
    CHECK(px(gammaG, 0, 0)[1] > 170);  // sqrt(0.5) ~ 0.707
    CHECK(px(gammaG, 0, 0)[0] == 128);
}

TEST_CASE("lut: parse and apply identity and channel-swap cubes", "[effects][lut]") {
    TempDir dir;
    const std::string idPath = dir.write("identity.cube", cubeText(2, [](const double* i, double* o) {
                                             o[0] = i[0]; o[1] = i[1]; o[2] = i[2];
                                         }));
    const std::string swapPath = dir.write("swap.cube", cubeText(2, [](const double* i, double* o) {
                                               o[0] = i[2]; o[1] = i[1]; o[2] = i[0];
                                           }));
    Lut3D lut;
    std::string err;
    REQUIRE(loadCubeLut(swapPath, lut, &err));
    CHECK(err.empty());
    CHECK(lut.size == 2);
    REQUIRE(lut.rgb.size() == 8 * 3);
    // Entry 1 is input (r=1,g=0,b=0) (red fastest) -> swapped output (0,0,1).
    CHECK(lut.rgb[3] == Approx(0.0));
    CHECK(lut.rgb[5] == Approx(1.0));
    // Entry 4 is input (0,0,1) -> (1,0,0).
    CHECK(lut.rgb[12] == Approx(1.0));
    CHECK(lut.domainMin[0] == 0.0f);
    CHECK(lut.domainMax[2] == 1.0f);

    const Image src = solid(8, 8, 200, 100, 50);
    Effect id = makeEffect("lut");
    id.data = idPath;
    const Image idOut = applied(id, src);
    for (int c = 0; c < 3; ++c) CHECK(std::abs(int(px(idOut, 3, 3)[c]) - int(px(src, 3, 3)[c])) <= 1);

    Effect sw = makeEffect("lut");
    sw.data = swapPath;
    const Image swOut = applied(sw, src);
    CHECK(std::abs(int(px(swOut, 0, 0)[0]) - 50) <= 1);
    CHECK(std::abs(int(px(swOut, 0, 0)[1]) - 100) <= 1);
    CHECK(std::abs(int(px(swOut, 0, 0)[2]) - 200) <= 1);
    CHECK(px(swOut, 0, 0)[3] == 255);
    // Applying again uses the cache and gives identical results.
    CHECK(samePixels(applied(sw, src), swOut));

    sw.params["intensity"].value = 0.5;
    const Image half = applied(sw, src);
    CHECK(std::abs(int(px(half, 0, 0)[0]) - 125) <= 1);
    CHECK(std::abs(int(px(half, 0, 0)[2]) - 125) <= 1);

    // Larger LUT with trilinear interpolation: identity of size 17 stays identity.
    const std::string id17 = dir.write("id17.cube", cubeText(17, [](const double* i, double* o) {
                                           o[0] = i[0]; o[1] = i[1]; o[2] = i[2];
                                       }));
    Effect e17 = makeEffect("lut");
    e17.data = id17;
    const Image pat = pattern(32, 32);
    const Image pat17 = applied(e17, pat);
    for (size_t i = 0; i < pat.pixels.size(); ++i) REQUIRE(std::abs(int(pat17.pixels[i]) - int(pat.pixels[i])) <= 1);
}

TEST_CASE("lut: domain keywords and comments", "[effects][lut]") {
    TempDir dir;
    // Domain 0..2: an input of 1.0 (255) sits at the lattice midpoint.
    const std::string p = dir.write("domain.cube",
                                    "TITLE \"domain\"\n# comment line\nDOMAIN_MIN 0 0 0\nDOMAIN_MAX 2 2 2\n"
                                    "LUT_3D_SIZE 2   # trailing comment\n"
                                    "0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n");
    Lut3D lut;
    std::string err;
    REQUIRE(loadCubeLut(p, lut, &err));
    CHECK(lut.domainMax[0] == 2.0f);
    Effect e = makeEffect("lut");
    e.data = p;
    const Image out = applied(e, solid(2, 2, 255, 255, 255));
    CHECK(std::abs(int(px(out, 0, 0)[0]) - 128) <= 1);
}

TEST_CASE("lut: malformed files report errors and are no-ops when applied", "[effects][lut]") {
    TempDir dir;
    Lut3D lut;
    std::string err;

    const std::string shortData = dir.write("short.cube", "LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n");
    CHECK_FALSE(loadCubeLut(shortData, lut, &err));
    CHECK(err.find("expected 8") != std::string::npos);

    const std::string badNum = dir.write("badnum.cube", "LUT_3D_SIZE 2\n0 0 0\n1 x 0\n");
    CHECK_FALSE(loadCubeLut(badNum, lut, &err));
    CHECK(err.find("line 3") != std::string::npos);

    const std::string twoNums = dir.write("two.cube", "LUT_3D_SIZE 2\n0 0\n");
    CHECK_FALSE(loadCubeLut(twoNums, lut, &err));
    CHECK(err.find("expected 3 numbers") != std::string::npos);

    const std::string noSize = dir.write("nosize.cube", "TITLE \"x\"\n");
    CHECK_FALSE(loadCubeLut(noSize, lut, &err));
    CHECK(err.find("LUT_3D_SIZE") != std::string::npos);

    const std::string oneD = dir.write("oned.cube", "LUT_1D_SIZE 2\n0 0 0\n1 1 1\n");
    CHECK_FALSE(loadCubeLut(oneD, lut, &err));
    CHECK(err.find("1D") != std::string::npos);

    const std::string badDomain = dir.write("baddomain.cube", "DOMAIN_MIN 1 1 1\nDOMAIN_MAX 0 0 0\nLUT_3D_SIZE 2\n" +
                                                                  std::string("0 0 0\n") + "1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n");
    CHECK_FALSE(loadCubeLut(badDomain, lut, &err));
    CHECK(err.find("DOMAIN") != std::string::npos);

    CHECK_FALSE(loadCubeLut((dir.path / "nope.cube").string(), lut, &err));
    CHECK(err.find("cannot open") != std::string::npos);

    const Image src = pattern(16, 16);
    Effect e = makeEffect("lut");
    e.data = shortData;
    CHECK(samePixels(applied(e, src), src));
    e.data = badNum;
    CHECK(samePixels(applied(e, src), src));
}

TEST_CASE("blur: reduces checkerboard variance, preserves flat areas", "[effects][blur]") {
    const Image src = checker(128, 128, 8, 0, 255);
    const Image out = applied(withParams("blur", {{"radius", 100}}), src);
    CHECK(variance(out) < variance(src) * 0.25);
    CHECK(meanChannel(out, 0) == Approx(meanChannel(src, 0)).margin(3.0));
    const Image flat = solid(40, 30, 90, 140, 200);
    CHECK(samePixels(applied(withParams("blur", {{"radius", 50}}), flat), flat));
    // Large radius on a small image must not misbehave (radius exceeds the image).
    const Image big = applied(withParams("blur", {{"radius", 100}}), checker(16, 1080, 4, 0, 255));
    CHECK(variance(big) < 5.0);
}

TEST_CASE("blur: transparent pixels do not darken edges", "[effects][blur]") {
    Image img = solid(32, 32, 255, 255, 255, 255);
    img.hasAlpha = true;
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 16; ++x) {
            uint8_t* p = img.row(y) + size_t(x) * 4;
            p[0] = p[1] = p[2] = 0;
            p[3] = 0;
        }
    const Image out = applied(withParams("blur", {{"radius", 40}}), img);
    const uint8_t* edge = px(out, 16, 16);
    CHECK(edge[3] > 0);
    CHECK(edge[3] < 255);
    CHECK(edge[0] >= 250);  // colour stays white where partially transparent
}

TEST_CASE("sharpen: increases local contrast", "[effects][blur]") {
    const Image src = checker(32, 32, 4, 64, 192);
    const Image out = applied(withParams("sharpen", {{"amount", 1}}), src);
    CHECK(variance(out) > variance(src));
    int minV = 255;
    for (size_t i = 0; i < out.pixels.size(); i += 4) minV = std::min<int>(minV, out.pixels[i]);
    CHECK(minV < 64);
}

TEST_CASE("chroma-key: green becomes transparent, other colours stay opaque", "[effects][keying]") {
    const Effect key = makeEffect("chroma-key");
    const Image green = applied(key, solid(8, 8, 0, 255, 0));
    CHECK(green.hasAlpha);
    CHECK(px(green, 2, 2)[3] <= 2);

    const Image red = applied(key, solid(8, 8, 255, 0, 0));
    CHECK(red.hasAlpha);
    CHECK(px(red, 2, 2)[3] == 255);
    CHECK(px(red, 2, 2)[0] == 255);
    CHECK(px(red, 2, 2)[1] == 0);

    CHECK(px(applied(key, solid(4, 4, 255, 255, 255)), 0, 0)[3] == 255);
    CHECK(px(applied(key, solid(4, 4, 128, 128, 128)), 0, 0)[3] == 255);
    CHECK(px(applied(key, solid(4, 4, 5, 10, 5)), 0, 0)[3] == 255);  // dark noise is not keyed
    CHECK(px(applied(key, solid(4, 4, 60, 170, 70)), 0, 0)[3] <= 2);  // typical green screen

    // Blue key.
    Effect blue = withParams("chroma-key", {{"key_hue", 240}});
    CHECK(px(applied(blue, solid(4, 4, 0, 0, 255)), 0, 0)[3] <= 2);
    CHECK(px(applied(blue, solid(4, 4, 0, 255, 0)), 0, 0)[3] == 255);

    // Spill suppression reduces green in a greenish foreground colour while keeping it opaque.
    const Image spillSrc = solid(4, 4, 180, 200, 170);
    const Image spill = applied(withParams("chroma-key", {{"spill", 1}}), spillSrc);
    CHECK(px(spill, 0, 0)[3] == 255);
    CHECK(px(spill, 0, 0)[1] < 200);

    // Existing alpha is multiplied, not replaced.
    Image half = solid(4, 4, 255, 0, 0, 128);
    half.hasAlpha = true;
    CHECK(px(applied(key, half), 0, 0)[3] == 128);
}

TEST_CASE("crop: cropped area becomes transparent", "[effects][transform]") {
    const Image src = solid(100, 40, 10, 20, 30);
    const Image out = applied(withParams("crop", {{"left", 0.25}}), src);
    CHECK(out.hasAlpha);
    for (int y = 0; y < 40; ++y) {
        for (int x = 0; x < 25; ++x) REQUIRE(px(out, x, y)[3] == 0);
        for (int x = 25; x < 100; ++x) REQUIRE(px(out, x, y)[3] == 255);
    }
    const Image tb = applied(withParams("crop", {{"top", 0.5}, {"bottom", 0.5}}), src);
    for (size_t i = 3; i < tb.pixels.size(); i += 4) REQUIRE(tb.pixels[i] == 0);
    const Image rb = applied(withParams("crop", {{"right", 0.1}, {"bottom", 0.25}}), src);
    CHECK(px(rb, 89, 29)[3] == 255);
    CHECK(px(rb, 90, 0)[3] == 0);
    CHECK(px(rb, 0, 30)[3] == 0);
}

TEST_CASE("flip: mirrors pixels", "[effects][transform]") {
    Image src = solid(10, 6, 0, 0, 0);
    uint8_t* p = src.row(1) + 2 * 4;
    p[0] = 255;
    p[1] = 1;
    const Image h = applied(makeEffect("flip"), src);  // default: horizontal
    CHECK(px(h, 7, 1)[0] == 255);
    CHECK(px(h, 7, 1)[1] == 1);
    CHECK(px(h, 2, 1)[0] == 0);
    const Image v = applied(withParams("flip", {{"horizontal", 0}, {"vertical", 1}}), src);
    CHECK(px(v, 2, 4)[0] == 255);
    const Image both = applied(withParams("flip", {{"horizontal", 1}, {"vertical", 1}}), src);
    CHECK(px(both, 7, 4)[0] == 255);
    CHECK(samePixels(applied(makeEffect("flip"), h), src));
}

TEST_CASE("vignette: darkens corners, keeps centre", "[effects][stylize]") {
    const Image src = solid(200, 100, 200, 200, 200);
    const Image out = applied(makeEffect("vignette"), src);
    CHECK(px(out, 100, 50)[0] == 200);
    CHECK(px(out, 0, 0)[0] < 150);
    CHECK(px(out, 199, 99)[0] < 150);
    CHECK(px(out, 0, 0)[3] == 255);
}

TEST_CASE("black-white: luminance desaturation", "[effects][stylize]") {
    const Image src = pattern(48, 32);
    const Image out = applied(makeEffect("black-white"), src);
    for (size_t i = 0; i < out.pixels.size(); i += 4) {
        REQUIRE(out.pixels[i] == out.pixels[i + 1]);
        REQUIRE(out.pixels[i + 1] == out.pixels[i + 2]);
    }
    const Image g = applied(makeEffect("black-white"), solid(2, 2, 0, 255, 0));
    CHECK(px(g, 0, 0)[0] == 182);  // 0.7152 * 255
    const Image halfway = applied(withParams("black-white", {{"amount", 0.5}}), solid(2, 2, 0, 255, 0));
    CHECK(std::abs(int(px(halfway, 0, 0)[1]) - 219) <= 1);
}

TEST_CASE("applyEffects applies a stack in order", "[effects]") {
    std::vector<Effect> stack = {withParams("crop", {{"left", 0.5}}), makeEffect("flip")};
    Image img = solid(20, 4, 50, 50, 50);
    applyEffects(stack, img, 0);
    CHECK(px(img, 0, 0)[3] == 255);   // the cropped half was mirrored to the right
    CHECK(px(img, 19, 0)[3] == 0);
}

// ---------------------------------------------------------------------------------
TEST_CASE("scopes: output size and dark background", "[scopes]") {
    const Image src = pattern(320, 180);
    for (ScopeType t : {ScopeType::Histogram, ScopeType::Waveform, ScopeType::Vectorscope, ScopeType::RGBParade}) {
        const Image s = renderScope(src, t, 256, 128);
        REQUIRE(s.width == 256);
        REQUIRE(s.height == 128);
        REQUIRE(s.pixels.size() == size_t(256) * 128 * 4);
        CHECK_FALSE(s.hasAlpha);
        CHECK(s.pixels[3] == 255);
        // Something was drawn.
        double sum = 0;
        for (size_t i = 0; i < s.pixels.size(); i += 4) sum += s.pixels[i] + s.pixels[i + 1] + s.pixels[i + 2];
        CHECK(sum > 3.0 * 16 * 256 * 128);
    }
    const Image empty = renderScope(Image(), ScopeType::Waveform, 64, 32);
    CHECK(empty.width == 64);
    CHECK(empty.height == 32);
}

TEST_CASE("scopes: histogram of pure red has red energy only", "[scopes]") {
    const Image red = solid(64, 64, 255, 0, 0);
    const Image s = renderScope(red, ScopeType::Histogram, 256, 100);
    const uint8_t bg = px(s, 128, 0)[1];
    // Green and blue are all at value 0 (bin 0 = column 0); every other column has no
    // green/blue energy, while the red value-255 column is lit.
    long redEnergy = 0;
    for (int y = 0; y < s.height; ++y)
        for (int x = 1; x < s.width; ++x) {
            REQUIRE(px(s, x, y)[1] == bg);
            REQUIRE(px(s, x, y)[2] == bg);
            redEnergy += px(s, x, y)[0] - bg;
        }
    CHECK(redEnergy > 0);
    CHECK(px(s, 255, 50)[0] > bg + 100);
}

TEST_CASE("scopes: waveform, parade and vectorscope place energy correctly", "[scopes]") {
    const Image white = solid(100, 100, 255, 255, 255);
    const Image wf = renderScope(white, ScopeType::Waveform, 100, 101);
    CHECK(px(wf, 50, 0)[1] > 150);    // luma 100 % at the top
    CHECK(px(wf, 50, 100)[1] < 60);   // nothing at the bottom besides graticule

    const Image red = solid(90, 90, 255, 0, 0);
    const Image parade = renderScope(red, ScopeType::RGBParade, 300, 101);
    CHECK(px(parade, 50, 0)[0] > 150);   // red panel: top
    CHECK(px(parade, 150, 100)[1] > 150); // green panel: bottom
    CHECK(px(parade, 250, 100)[2] > 150); // blue panel: bottom

    const Image grey = solid(64, 64, 128, 128, 128);
    const Image vs = renderScope(grey, ScopeType::Vectorscope, 101, 101);
    CHECK(px(vs, 50, 50)[1] > 150);      // neutral colours at the centre
    const Image vsRed = renderScope(red, ScopeType::Vectorscope, 101, 101);
    CHECK(px(vsRed, 50, 50)[1] < 100);   // red is off-centre
}

TEST_CASE("effects are reasonably fast on 1080p", "[effects][perf]") {
    Image src = pattern(1920, 1080);
    for (const char* type : {"color", "blur", "chroma-key"}) {
        Effect e = makeEffect(type);
        if (std::string(type) == "color") e.params["saturation"].value = 1.2;
        Image img = src;
        const auto t0 = std::chrono::steady_clock::now();
        applyEffect(e, img, 0);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        INFO(type << " took " << ms << " ms");
        CHECK(ms < 2000.0);  // generous: guards against accidental O(radius) per pixel
    }
}

// ---------------------------------------------------------------------------------
// Blend modes (compositeTransformed) and shape masks
// ---------------------------------------------------------------------------------
namespace {

// Expected 8-bit result of blending source s over an opaque backdrop b with mode m.
int expectBlend(BlendMode m, int b, int s) {
    const double B = b / 255.0, S = s / 255.0;
    double r = S;
    switch (m) {
        case BlendMode::Normal: r = S; break;
        case BlendMode::Multiply: r = B * S; break;
        case BlendMode::Screen: r = B + S - B * S; break;
        case BlendMode::Overlay: r = B <= 0.5 ? 2 * B * S : 1 - 2 * (1 - B) * (1 - S); break;
        case BlendMode::Add: r = std::min(1.0, B + S); break;
        case BlendMode::Darken: r = std::min(B, S); break;
        case BlendMode::Lighten: r = std::max(B, S); break;
        case BlendMode::Difference: r = std::abs(B - S); break;
        case BlendMode::SoftLight:
            r = S <= 0.5 ? B - (1 - 2 * S) * B * (1 - B)
                         : B + (2 * S - 1) * ((B <= 0.25 ? ((16 * B - 12) * B + 4) * B : std::sqrt(B)) - B);
            break;
    }
    return int(std::lround(r * 255));
}

}  // namespace

TEST_CASE("blend modes give the W3C results on known pixels", "[effects][blend]") {
    // Backdrop (100, 150, 200), source (200, 100, 50): every mode, full opacity.
    const int bd[3] = {100, 150, 200}, sc[3] = {200, 100, 50};
    for (BlendMode m : kBlendModes) {
        INFO(blendModeName(m));
        Image dst = solid(4, 4, uint8_t(bd[0]), uint8_t(bd[1]), uint8_t(bd[2]));
        Image src = solid(4, 4, uint8_t(sc[0]), uint8_t(sc[1]), uint8_t(sc[2]));
        Transform2D tr;
        tr.blend = m;
        compositeTransformed(dst, src, tr);
        for (int ch = 0; ch < 3; ++ch) CHECK(std::abs(int(dst.pixels[size_t(ch)]) - expectBlend(m, bd[ch], sc[ch])) <= 1);
        CHECK(dst.pixels[3] == 255);
    }
    // Hand-checked values: multiply 100*200/255 = 78.4, screen 100+200-78.4 = 221.6.
    Image dst = solid(2, 2, 100, 150, 200), src = solid(2, 2, 200, 100, 50);
    Transform2D mul;
    mul.blend = BlendMode::Multiply;
    compositeTransformed(dst, src, mul);
    CHECK(int(dst.pixels[0]) == 78);
    CHECK(int(dst.pixels[1]) == 59);
    CHECK(int(dst.pixels[2]) == 39);
    // 50 % opacity: halfway between the backdrop and the blend result.
    Image d2 = solid(2, 2, 100, 150, 200);
    Transform2D scr;
    scr.blend = BlendMode::Screen;
    scr.opacity = 0.5;
    compositeTransformed(d2, src, scr);
    CHECK(std::abs(int(d2.pixels[0]) - int(std::lround((100 + expectBlend(BlendMode::Screen, 100, 200)) / 2.0))) <= 1);
    // The magnified / rotated path applies the same blend.
    Image d3 = solid(8, 8, 100, 150, 200);
    Image small = solid(4, 4, 200, 100, 50);
    compositeTransformed(d3, small, mul, 2.0);
    CHECK(std::abs(int(d3.row(4)[4 * 4]) - 78) <= 1);
}

TEST_CASE("compositing onto a transparent canvas is straight-alpha correct", "[effects][blend]") {
    // Half-transparent red over nothing stays full red at alpha 128 (premultiplying and
    // forgetting to un-premultiply would give 128,0,0).
    Image dst(2, 2);  // transparent black
    dst.hasAlpha = true;
    Image src = solid(2, 2, 255, 0, 0, 128);
    src.hasAlpha = true;
    compositeTransformed(dst, src, Transform2D{});
    CHECK(int(dst.pixels[0]) == 255);
    CHECK(int(dst.pixels[1]) == 0);
    CHECK(int(dst.pixels[3]) == 128);
    // That canvas over black equals drawing the source directly over black.
    Image direct = solid(2, 2, 0, 0, 0);
    compositeTransformed(direct, src, Transform2D{});
    Image viaCanvas = solid(2, 2, 0, 0, 0);
    compositeTransformed(viaCanvas, dst, Transform2D{});
    for (int ch = 0; ch < 4; ++ch) CHECK(std::abs(int(viaCanvas.pixels[size_t(ch)]) - int(direct.pixels[size_t(ch)])) <= 1);
    // Two layers: 50 % green over 50 % red -> alpha 0.75, colour (1/3 red, 2/3 green).
    Image two(1, 1);
    two.hasAlpha = true;
    compositeTransformed(two, src, Transform2D{});
    Image green = solid(1, 1, 0, 255, 0, 128);
    green.hasAlpha = true;
    compositeTransformed(two, green, Transform2D{});
    CHECK(std::abs(int(two.pixels[3]) - 192) <= 1);
    CHECK(std::abs(int(two.pixels[0]) - 85) <= 2);
    CHECK(std::abs(int(two.pixels[1]) - 170) <= 2);
    // Multiply over a transparent backdrop is the source itself (nothing to multiply with).
    Image t2(1, 1);
    t2.hasAlpha = true;
    Image opaque = solid(1, 1, 200, 100, 50);
    Transform2D mul;
    mul.blend = BlendMode::Multiply;
    compositeTransformed(t2, opaque, mul);
    CHECK(int(t2.pixels[0]) == 200);
    CHECK(int(t2.pixels[3]) == 255);
}

TEST_CASE("blend mode names are stable file ids", "[effects][blend]") {
    for (BlendMode m : kBlendModes) CHECK(blendModeFromName(blendModeName(m)) == m);
    CHECK(blendModeFromName("nonsense") == BlendMode::Normal);
    CHECK(std::string(blendModeName(BlendMode::SoftLight)) == "soft-light");
}

TEST_CASE("rectangle mask: alpha inside, outside, feathered edge, invert, rotation", "[effects][mask]") {
    auto alphaAt = [](const Image& img, int x, int y) { return int(img.row(y)[x * 4 + 3]); };
    Effect e = makeEffect("mask-rect");
    e.params["feather"].value = 0;  // hard edge (1 px anti-aliasing)
    Image img = solid(100, 100, 200, 200, 200);
    applyEffect(e, img, 0);
    CHECK(img.hasAlpha);
    // Default: centred, half the width and height -> [25, 75) x [25, 75).
    CHECK(alphaAt(img, 50, 50) == 255);
    CHECK(alphaAt(img, 26, 50) == 255);
    CHECK(alphaAt(img, 23, 50) == 0);
    CHECK(alphaAt(img, 5, 5) == 0);
    CHECK(alphaAt(img, 76, 76) == 0);
    CHECK(int(img.row(50)[50 * 4]) == 200);  // colour untouched
    // Feather of 0.1 x height = 10 px centred on the edge: a ramp around x = 25.
    e.params["feather"].value = 0.1;
    Image f = solid(100, 100, 200, 200, 200);
    applyEffect(e, f, 0);
    CHECK(std::abs(alphaAt(f, 25, 50) - 140) <= 3);  // 0.5 px inside: 0.5 + 0.5/10
    CHECK(std::abs(alphaAt(f, 24, 50) - 115) <= 3);
    CHECK(alphaAt(f, 31, 50) == 255);                // 5.5 px inside: fully opaque
    CHECK(alphaAt(f, 19, 50) == 0);                  // 5.5 px outside
    CHECK(alphaAt(f, 22, 50) > 0);
    CHECK(alphaAt(f, 22, 50) < alphaAt(f, 28, 50));
    // Invert keeps the outside instead.
    e.params["feather"].value = 0;
    e.params["invert"].value = 1;
    Image inv = solid(100, 100, 200, 200, 200);
    applyEffect(e, inv, 0);
    CHECK(alphaAt(inv, 50, 50) == 0);
    CHECK(alphaAt(inv, 5, 5) == 255);
    // Moved and rotated 90 degrees: a 0.6 x 0.2 bar centred at (+0.2, 0) becomes vertical.
    Effect r = makeEffect("mask-rect");
    r.params["feather"].value = 0;
    r.params["center_x"].value = 0.2;
    r.params["width"].value = 0.6;
    r.params["height"].value = 0.2;
    r.params["rotation"].value = 90;
    Image rot = solid(100, 100, 10, 10, 10);
    applyEffect(r, rot, 0);
    CHECK(alphaAt(rot, 70, 50) == 255);  // centre at x = 50 + 20
    CHECK(alphaAt(rot, 70, 25) == 255);  // vertical extent +-30 px
    CHECK(alphaAt(rot, 70, 15) == 0);
    CHECK(alphaAt(rot, 85, 50) == 0);    // horizontal extent +-10 px
    // Existing alpha is multiplied, not replaced.
    Image half = solid(100, 100, 10, 10, 10, 128);
    half.hasAlpha = true;
    applyEffect(makeEffect("mask-rect"), half, 0);
    CHECK(alphaAt(half, 50, 50) == 128);
}

TEST_CASE("ellipse mask: alpha inside, outside and on the feathered edge; animatable", "[effects][mask]") {
    auto alphaAt = [](const Image& img, int x, int y) { return int(img.row(y)[x * 4 + 3]); };
    Effect e = makeEffect("mask-ellipse");
    e.params["feather"].value = 0;
    e.params["width"].value = 0.6;   // radius 30 px on a 100 px frame
    e.params["height"].value = 0.6;
    Image img = solid(100, 100, 50, 60, 70);
    applyEffect(e, img, 0);
    CHECK(alphaAt(img, 50, 50) == 255);
    CHECK(alphaAt(img, 50 + 28, 50) == 255);
    CHECK(alphaAt(img, 50 + 32, 50) == 0);
    CHECK(alphaAt(img, 50 + 20, 50 + 20) == 255);  // r = 28.3 + 0.5
    CHECK(alphaAt(img, 50 + 23, 50 + 23) == 0);    // r = 33.2
    CHECK(alphaAt(img, 5, 5) == 0);
    // Feathered: alpha falls off smoothly through the edge at r = 30.
    e.params["feather"].value = 0.2;  // 20 px
    Image f = solid(100, 100, 50, 60, 70);
    applyEffect(e, f, 0);
    const int in = alphaAt(f, 50 + 25, 50), edge = alphaAt(f, 50 + 30, 50), out = alphaAt(f, 50 + 35, 50);
    CHECK(in > edge);
    CHECK(edge > out);
    CHECK(std::abs(edge - 121) <= 6);  // 0.5 px outside the edge: 0.5 - 0.5/20
    CHECK(alphaAt(f, 50, 50) == 255);
    CHECK(alphaAt(f, 50 + 45, 50) == 0);
    // Keyframed width: the mask grows over time (clip-local time).
    Effect k = makeEffect("mask-ellipse");
    k.params["feather"].value = 0;
    k.params["width"].keys = {{0, 0.2}, {kTicksPerSecond, 1.0}};
    k.params["height"].keys = {{0, 0.2}, {kTicksPerSecond, 1.0}};
    Image a0 = solid(100, 100, 1, 2, 3), a1 = solid(100, 100, 1, 2, 3);
    applyEffect(k, a0, 0);
    applyEffect(k, a1, kTicksPerSecond);
    CHECK(alphaAt(a0, 50 + 30, 50) == 0);
    CHECK(alphaAt(a1, 50 + 30, 50) == 255);
}

// ---- Curves and hue/saturation (T2-CURVES) ---------------------------------------------

TEST_CASE("curves: monotone cubic through the control points without overshoot", "[effects][curves]") {
    const Curve identity;
    for (double x : {0.0, 0.25, 0.5, 1.0}) CHECK(evalCurve(identity, x) == x);
    const Curve c = normalizeCurve({{1, 1}, {0, 0}, {0.5, 0.75}, {0.25, 0.3}});
    REQUIRE(c.size() == 4);
    CHECK(c[0].x == 0.0);
    CHECK(c[3].x == 1.0);
    // Interpolating: passes through every point.
    for (const auto& p : c) CHECK(evalCurve(c, p.x) == Approx(p.y).margin(1e-12));
    // Monotone points give a monotone curve.
    double prev = -1;
    for (int i = 0; i <= 1000; ++i) {
        const double x = i / 1000.0, y = evalCurve(c, x);
        CHECK(y >= prev - 1e-12);
        prev = y;
    }
    // A flat section stays flat (no overshoot, unlike a natural spline).
    const Curve step = normalizeCurve({{0, 0}, {0.4, 0.5}, {0.6, 0.5}, {1, 1}});
    for (int i = 0; i <= 100; ++i) {
        const double x = 0.4 + 0.2 * i / 100.0;
        CHECK(evalCurve(step, x) == Approx(0.5).margin(1e-12));
    }
    // Outside the first/last point: constant (black/white point).
    const Curve lifted = normalizeCurve({{0.2, 0.1}, {0.8, 0.9}});
    CHECK(evalCurve(lifted, 0.0) == Approx(0.1));
    CHECK(evalCurve(lifted, 1.0) == Approx(0.9));
    CHECK(evalCurve(lifted, 0.5) == Approx(0.5));
    // Normalisation: clamped, sorted, close duplicates merged (later wins), at most 16 points.
    const Curve n = normalizeCurve({{-0.5, 2}, {0.5, 0.5}, {0.501, 0.7}, {1.5, 1}});
    REQUIRE(n.size() == 3);
    CHECK(n[0].x == 0.0);
    CHECK(n[0].y == 1.0);
    CHECK(n[1].y == 0.7);
    Curve many;
    for (int i = 0; i < 40; ++i) many.push_back({i / 39.0, i / 39.0});
    CHECK(normalizeCurve(many).size() == size_t(kMaxCurvePoints));
    CHECK(isIdentityCurve({}));
    CHECK(isIdentityCurve({{0, 0}, {1, 1}}));
    CHECK(isIdentityCurve({{0, 0}, {0.5, 0.5}, {1, 1}}));
    CHECK_FALSE(isIdentityCurve(c));
}

TEST_CASE("curves data: compact JSON round trip; malformed data is the identity", "[effects][curves]") {
    CurveSet set;
    set.master = {{0, 0}, {0.5, 0.6}, {1, 1}};
    set.red = {{0, 0.1}, {1, 0.9}};
    const std::string json = curvesToJson(set);
    CHECK(json.size() < 80);
    CurveSet back;
    REQUIRE(parseCurves(json, back));
    CHECK(back == set);
    CHECK(curvesToJson(back) == json);
    CHECK(curvesToJson(CurveSet{}).empty());
    CurveSet e;
    CHECK(parseCurves("", e));
    CHECK(e == CurveSet{});
    CHECK_FALSE(parseCurves("{not json", e));
    CHECK_FALSE(parseCurves(R"({"m":"x"})", e));
    CHECK_FALSE(parseCurves(R"({"m":[[0,0,0]]})", e));
    // Rendering with malformed or identity data leaves the picture unchanged.
    const Image src = pattern(32, 24);
    Effect fx = makeEffect("curves");
    fx.data = "{broken";
    CHECK(samePixels(applied(fx, src), src));
    fx.data.clear();
    CHECK(samePixels(applied(fx, src), src));
    CurveSet straight;
    straight.master = {{0, 0}, {1, 1}};
    fx.data = curvesToJson(straight);
    CHECK(samePixels(applied(fx, src), src));
}

TEST_CASE("curves effect: master then channel curves through 256-entry tables; mix", "[effects][curves]") {
    Image src(256, 1);
    for (int i = 0; i < 256; ++i) {
        uint8_t* p = src.row(0) + size_t(i) * 4;
        p[0] = p[1] = p[2] = uint8_t(i);
        p[3] = 255;
    }
    CurveSet set;
    set.master = {{0, 0}, {0.5, 0.7}, {1, 1}};  // brighten mids
    set.blue = {{0, 0}, {1, 0.5}};              // halve blue after the master curve
    Effect fx = makeEffect("curves");
    fx.data = curvesToJson(set);
    const Image out = applied(fx, src);
    for (int i = 0; i < 256; ++i) {
        const uint8_t* p = out.row(0) + size_t(i) * 4;
        const double m = evalCurve(set.master, i / 255.0);
        CHECK(int(p[0]) == int(std::lround(m * 255.0)));
        CHECK(int(p[1]) == int(p[0]));
        CHECK(int(p[2]) == int(std::lround(evalCurve(set.blue, m) * 255.0)));
        CHECK(p[3] == 255);
    }
    CHECK(px(out, 128, 0)[0] > 170);  // mids brighter
    // Mix 0 = unchanged; mix 0.5 = half way.
    fx.params["mix"].value = 0;
    CHECK(samePixels(applied(fx, src), src));
    fx.params["mix"].value = 0.5;
    const Image half = applied(fx, src);
    for (int i : {64, 128, 192}) {
        const double full = px(out, i, 0)[0];
        CHECK(px(half, i, 0)[0] == Approx((i + full) / 2.0).margin(1.0));
    }
    // Alpha is preserved for transparent pictures.
    Image tr = src;
    tr.hasAlpha = true;
    for (int i = 0; i < 256; ++i) tr.row(0)[size_t(i) * 4 + 3] = uint8_t(i);
    fx.params["mix"].value = 1;
    const Image ta = applied(fx, tr);
    for (int i = 0; i < 256; ++i) CHECK(int(px(ta, i, 0)[3]) == i);
}

TEST_CASE("hue/saturation changes only the selected hue range", "[effects][huesat]") {
    // Red, green, blue and grey patches.
    Image src(4, 1);
    const uint8_t cols[4][3] = {{220, 40, 40}, {40, 200, 60}, {50, 60, 210}, {128, 128, 128}};
    for (int i = 0; i < 4; ++i) {
        uint8_t* p = src.row(0) + size_t(i) * 4;
        p[0] = cols[i][0];
        p[1] = cols[i][1];
        p[2] = cols[i][2];
        p[3] = 255;
    }
    CHECK(samePixels(applied(makeEffect("hue-sat"), src), src));  // identity defaults
    // Desaturate reds only.
    Effect fx = withParams("hue-sat", {{"hue", 0}, {"range", 30}, {"softness", 20}, {"saturation", 0}});
    Image out = applied(fx, src);
    const uint8_t* r = px(out, 0, 0);
    CHECK(std::abs(int(r[0]) - int(r[1])) <= 2);  // red became grey
    CHECK(std::abs(int(r[1]) - int(r[2])) <= 2);
    for (int i = 1; i < 4; ++i)
        for (int c = 0; c < 4; ++c) CHECK(px(out, i, 0)[c] == px(src, i, 0)[c]);  // others bit-identical
    // Shift greens towards blue.
    fx = withParams("hue-sat", {{"hue", 125}, {"range", 20}, {"softness", 20}, {"hue_shift", 100}});
    out = applied(fx, src);
    const uint8_t* g = px(out, 1, 0);
    CHECK(g[2] > g[1]);  // now bluish
    for (int c = 0; c < 4; ++c) CHECK(px(out, 0, 0)[c] == px(src, 0, 0)[c]);
    // Lightness on blues; greys are never selected.
    fx = withParams("hue-sat", {{"hue", 230}, {"range", 30}, {"softness", 10}, {"lightness", 0.5}});
    out = applied(fx, src);
    CHECK(int(px(out, 2, 0)[0]) + px(out, 2, 0)[1] + px(out, 2, 0)[2] > int(cols[2][0]) + cols[2][1] + cols[2][2] + 60);
    for (int c = 0; c < 4; ++c) CHECK(px(out, 3, 0)[c] == px(src, 3, 0)[c]);
    // Animatable: the shift is a keyframed parameter.
    fx = withParams("hue-sat", {{"hue", 0}, {"range", 30}, {"softness", 20}});
    fx.params["hue_shift"].keys = {{0, 0.0}, {kTicksPerSecond, 120.0}};
    CHECK(samePixels(applied(fx, src, 0), src));
    CHECK_FALSE(samePixels(applied(fx, src, kTicksPerSecond), src));
}
