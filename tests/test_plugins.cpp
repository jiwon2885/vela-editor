// Video effect plug-in tests (T2-PLUGINS): the example plug-in (examples/plugins/invert)
// is loaded through the C ABI, registered like a built-in, applied directly, through the
// renderer and concurrently; bad libraries and missing plug-ins never crash.
#include "vela/core/ProjectIO.h"
#include "vela/core/Timeline.h"
#include "vela/media/Effects.h"
#include "vela/media/Plugins.h"
#include "vela/media/Render.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace vela;

namespace {

namespace fs = std::filesystem;

Image gradient(int w, int h) {
    Image img(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t* p = img.row(y) + size_t(x) * 4;
            p[0] = uint8_t(x * 255 / (w - 1));
            p[1] = uint8_t(y * 255 / (h - 1));
            p[2] = uint8_t((x + y) % 256);
            p[3] = 255;
        }
    return img;
}

// Loads the example plug-in once per process.
const std::string& invertType() {
    static const std::string type = [] {
        PluginLoadReport r;
#ifdef VELA_EXAMPLE_PLUGIN
        loadPlugin(VELA_EXAMPLE_PLUGIN, r);
#endif
        for (const auto& e : r.errors) UNSCOPED_INFO("plug-in error: " << e);
        return r.loaded.empty() || r.loaded[0].types.empty() ? std::string() : r.loaded[0].types[0];
    }();
    return type;
}

int32_t failingApply(void*, VelaImage* img, const double*, uint32_t, double) {
    if (img && img->pixels) img->pixels[0] = 7;  // modifies, then reports failure
    return 1;
}

}  // namespace

TEST_CASE("the example plug-in loads and registers like a built-in effect", "[plugins]") {
#ifndef VELA_EXAMPLE_PLUGIN
    SKIP("example plug-ins are not built (VELA_BUILD_EXAMPLE_PLUGINS=OFF)");
#endif
    // Test cases may run in any order in one process: the plug-in may be loaded already.
    const bool loadedBefore = findEffect("plugin:example.invert") != nullptr;
    const size_t countBefore = videoEffects().size();
    REQUIRE(invertType() == "plugin:example.invert");
    const EffectSpec* spec = findEffect(invertType());
    REQUIRE(spec);
    CHECK(spec->name == "Invert (example plug-in)");
    CHECK(spec->category == "Stylize");
    REQUIRE(spec->params.size() == 1);
    CHECK(spec->params[0].name == "amount");
    CHECK(spec->params[0].def == 1.0);
    // Appended after the built-ins (15 of them); earlier entries did not move.
    CHECK(videoEffects().size() == countBefore + (loadedBefore ? 0 : 1));
    const ptrdiff_t index = spec - videoEffects().data();
    CHECK(index >= 15);
    CHECK(videoEffects()[size_t(index)].type == "plugin:example.invert");
    CHECK(findEffect("color") == &videoEffects()[0]);
    const size_t countAfter = videoEffects().size();
    const auto loaded = loadedPlugins();
    REQUIRE(loaded.size() == 1);
    CHECK(loaded[0].name == "Vela example: Invert");

    // makeEffect gives the plug-in's defaults; applying inverts RGB exactly, alpha untouched.
    const Effect e = makeEffect(invertType());
    REQUIRE(e.params.count("amount"));
    const Image src = gradient(64, 48);
    Image out = src;
    applyEffect(e, out, 0);
    for (size_t i = 0; i < src.pixels.size(); i += 4) {
        CHECK(out.pixels[i] == 255 - src.pixels[i]);
        CHECK(out.pixels[i + 1] == 255 - src.pixels[i + 1]);
        CHECK(out.pixels[i + 2] == 255 - src.pixels[i + 2]);
        CHECK(out.pixels[i + 3] == 255);
    }
    // The amount is evaluated (keyframes too) and clamped by the host.
    Effect half = e;
    half.params["amount"].value = 0.0;
    Image same = src;
    applyEffect(half, same, 0);
    CHECK(same.pixels == src.pixels);
    half.params["amount"].value = 5.0;  // clamped to 1
    Image clamped = src;
    applyEffect(half, clamped, 0);
    CHECK(clamped.pixels == out.pixels);
    Effect keyed = e;
    keyed.params["amount"].keys = {{0, 0.0}, {kTicksPerSecond, 1.0}};
    Image atStart = src, atEnd = src;
    applyEffect(keyed, atStart, 0);
    applyEffect(keyed, atEnd, kTicksPerSecond);
    CHECK(atStart.pixels == src.pixels);
    CHECK(atEnd.pixels == out.pixels);

    // Loading the same library twice is refused (no duplicate registration).
    PluginLoadReport again;
#ifdef VELA_EXAMPLE_PLUGIN
    CHECK_FALSE(loadPlugin(VELA_EXAMPLE_PLUGIN, again));
#endif
    CHECK_FALSE(again.errors.empty());
    CHECK(videoEffects().size() == countAfter);
}

TEST_CASE("plug-in effects render through FrameRenderer and may run concurrently", "[plugins]") {
#ifndef VELA_EXAMPLE_PLUGIN
    SKIP("example plug-ins are not built");
#endif
    REQUIRE(!invertType().empty());
    // Concurrent apply() from several threads: identical, correct results.
    const Image src = gradient(320, 180);
    Image ref = src;
    applyEffect(makeEffect(invertType()), ref, 0);
    std::vector<Image> outs(6, src);
    std::vector<std::thread> threads;
    for (size_t i = 0; i < outs.size(); ++i)
        threads.emplace_back([&, i] {
            for (int k = 0; k < 20; ++k) {
                Image w = src;
                applyEffect(makeEffect(invertType()), w, 0);
                if (k == 19) outs[i] = std::move(w);
            }
        });
    for (auto& t : threads) t.join();
    for (const auto& o : outs) CHECK(o.pixels == ref.pixels);

    // In a chain with built-ins, in order.
    std::vector<Effect> chain = {makeEffect("black-white"), makeEffect(invertType())};
    Image img = gradient(64, 32);
    applyEffects(chain, img, 0, 0);
    for (size_t i = 0; i < img.pixels.size(); i += 4) {
        CHECK(img.pixels[i] == img.pixels[i + 1]);  // grey (black & white ran first)
        CHECK(img.pixels[i + 3] == 255);
    }

    // Through the renderer (the path preview and export share): a title whose picture is
    // solid red (stub rasterizer) with the plug-in effect renders cyan.
    setTitleRasterizer([](const TitleSettings&, int w, int h, int) {
        auto im = std::make_shared<Image>(w, h);
        for (size_t i = 0; i < im->pixels.size(); i += 4) {
            im->pixels[i] = 255;
            im->pixels[i + 3] = 255;
        }
        return ImagePtr(im);
    });
    Project proj;
    Sequence seq;
    seq.id = proj.allocateId();
    seq.format = {160, 90, FrameRate(30, 1)};
    Timeline tl(seq, proj.nextId);
    Clip title = tl.makeTitle("X", kTicksPerSecond);
    title.effects = {makeEffect(invertType())};
    REQUIRE(tl.append(title));
    FrameRenderer fr;
    const ImagePtr frame = fr.render(proj, seq, 0, 160, 90);
    setTitleRasterizer(nullptr);
    REQUIRE(frame);
    const uint8_t* p = frame->row(45) + 80 * 4;
    CHECK(int(p[0]) == 0);
    CHECK(int(p[1]) == 255);
    CHECK(int(p[2]) == 255);
}

TEST_CASE("bad plug-ins are rejected with a reason; missing plug-in effects render as no effect", "[plugins]") {
    // Not a library.
    const fs::path dir = fs::temp_directory_path() / ("vela-plugins-" + std::to_string(std::random_device{}()));
    fs::create_directories(dir);
    {
        std::ofstream(dir / (std::string("broken") + pluginSuffix()), std::ios::binary) << "this is not a library";
        std::ofstream(dir / "readme.txt") << "ignored";
    }
    PluginLoadReport r;
    loadPluginsFrom(pathToUtf8(dir), r);
    CHECK(r.loaded.empty());
    REQUIRE(r.errors.size() == 1);  // the .txt file is not even tried
    CHECK(r.errors[0].find("broken") != std::string::npos);
    PluginLoadReport none;
    loadPluginsFrom(pathToUtf8(dir / "does-not-exist"), none);
    CHECK(none.errors.empty());
    std::error_code ec;
    fs::remove_all(dir, ec);

    // Registration checks the description.
    static const VelaParamSpec badRange[] = {{"amount", "Amount", 1.0, 0.0, 0.5}};
    static const VelaParamSpec okParam[] = {{"amount", "Amount", 0.0, 1.0, 0.5}};
    VelaEffectDesc d{sizeof(VelaEffectDesc), "Bad Id!", "Bad", nullptr, 0, nullptr, failingApply, nullptr};
    std::string err;
    CHECK(registerPluginEffect(d, &err).empty());
    CHECK_FALSE(err.empty());
    d.id = "test.badrange";
    d.param_count = 1;
    d.params = badRange;
    CHECK(registerPluginEffect(d, &err).empty());
    d.params = okParam;
    d.apply = nullptr;
    CHECK(registerPluginEffect(d, &err).empty());
    d.struct_size = 8;
    d.apply = failingApply;
    CHECK(registerPluginEffect(d, &err).empty());

    // A plug-in whose apply() fails leaves the picture unchanged.
    d.struct_size = sizeof(VelaEffectDesc);
    d.id = "test.failing";
    const std::string type = registerPluginEffect(d, &err);
    REQUIRE(type == "plugin:test.failing");
    CHECK(findEffect(type)->category == "Plug-ins");
    CHECK(registerPluginEffect(d, &err).empty());  // duplicate id
    const Image src = gradient(32, 16);
    Image img = src;
    applyEffect(makeEffect(type), img, 0);
    CHECK(img.pixels == src.pixels);

    // A project that uses a plug-in that is not installed: reported, rendered as no effect.
    Effect missing;
    missing.type = "plugin:not.installed";
    missing.params["strength"].value = 1;
    Image m = src;
    applyEffect(missing, m, 0);
    CHECK(m.pixels == src.pixels);
    Project proj;
    Sequence seq;
    seq.id = proj.allocateId();
    Timeline tl(seq, proj.nextId);
    Clip t = tl.makeTitle("x", kTicksPerSecond);
    t.effects = {missing, makeEffect("blur")};
    REQUIRE(tl.append(t));
    proj.sequences.push_back(seq);
    const auto unknown = unknownVideoEffectTypes(proj);
    REQUIRE(unknown.size() == 1);
    CHECK(unknown[0] == "plugin:not.installed");
    FrameRenderer fr;
    CHECK(fr.render(proj, proj.sequences[0], 0, 64, 36) != nullptr);
    // The project keeps the effect (and its parameters) through save/load.
    Project back;
    REQUIRE(projectFromJson(projectToJson(proj), back));
    REQUIRE(back.sequences.size() == 1);
    REQUIRE(back.sequences[0].primary[0].effects.size() == 2);
    CHECK(back.sequences[0].primary[0].effects[0] == missing);
}
