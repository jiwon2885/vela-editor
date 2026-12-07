#include "vela/core/ProjectIO.h"
#include "vela/core/Timeline.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>

using namespace vela;
namespace fs = std::filesystem;

namespace {

fs::path tempDir(const std::string& name) {
    auto d = fs::temp_directory_path() / ("vela-test-" + name);
    fs::remove_all(d);
    fs::create_directories(d);
    return d;
}

Project sampleProject() {
    Project p;
    Asset a;
    a.id = p.allocateId();
    a.name = "clip.mov";
    a.path = "C:/media/clip.mov";
    a.info.hasVideo = true;
    a.info.duration = 10 * kTicksPerSecond;
    a.info.frameRate = FrameRate(30000, 1001);
    a.marked = {kTicksPerSecond, 2 * kTicksPerSecond};
    p.assets[a.id] = a;
    Sequence s;
    s.id = p.allocateId();
    s.format.frameRate = FrameRate(30000, 1001);
    Timeline tl(s, p.nextId);
    tl.append(tl.makeMediaClip(a, 0, 2 * kTicksPerSecond));
    tl.append(tl.makeMediaClip(a, kTicksPerSecond, 3 * kTicksPerSecond));
    Clip c = tl.makeMediaClip(a, 0, kTicksPerSecond);
    c.settings.opacity = 0.5;
    c.settings.volumeDb = -6;
    tl.connect(c, kTicksPerSecond, 1);
    tl.addMarker(kTicksPerSecond, "Beat");
    p.sequences.push_back(s);
    return p;
}

}  // namespace

TEST_CASE("project JSON round trip is lossless") {
    Project p = sampleProject();
    std::string json = projectToJson(p);
    Project q;
    REQUIRE(projectFromJson(json, q));
    REQUIRE(q.sequences.size() == 1);
    CHECK(q.sequences[0] == p.sequences[0]);
    CHECK(q.nextId == p.nextId);
    CHECK(q.assets.at(1).info.frameRate == FrameRate(30000, 1001));
    CHECK(q.assets.at(1).marked == TimeRange{kTicksPerSecond, 2 * kTicksPerSecond});
    CHECK(projectToJson(q) == json);
}

TEST_CASE("id counter is restored above every stored id even if nextId is wrong") {
    Project p = sampleProject();
    std::string json = projectToJson(p);
    auto pos = json.find("\"nextId\"");
    REQUIRE(pos != std::string::npos);
    json.replace(pos, json.find(',', pos) - pos, "\"nextId\": 1");
    Project q;
    REQUIRE(projectFromJson(json, q));
    CHECK(q.nextId == p.nextId);
}

TEST_CASE("atomic save replaces the file and leaves no temp files") {
    auto dir = tempDir("save");
    auto file = dir / u8"프로젝트 테스트.vela";
    Project p = sampleProject();
    REQUIRE(saveProject(p, file));
    p.name = "Second";
    REQUIRE(saveProject(p, file));
    Project q;
    REQUIRE(loadProject(file, q));
    CHECK(q.name == "Second");
    int files = 0;
    for (auto& e : fs::directory_iterator(dir)) (void)e, ++files;
    CHECK(files == 1);
}

TEST_CASE("damaged or foreign files are rejected with a message") {
    Project q;
    auto r = projectFromJson("{ not json", q);
    CHECK_FALSE(r.ok);
    CHECK_FALSE(r.error.empty());
    CHECK_FALSE(projectFromJson(R"({"format":"other"})", q).ok);
    CHECK_FALSE(projectFromJson(R"({"format":"vela.project","version":999,"assets":[],"sequences":[]})", q).ok);
}

TEST_CASE("media is relinked relative to a moved project folder") {
    auto dir = tempDir("relink");
    auto original = dir / "orig";
    fs::create_directories(original / "media");
    { std::ofstream(original / "media" / "a.mov") << "x"; }
    Project p = sampleProject();
    p.assets.at(1).path = pathToUtf8(original / "media" / "a.mov");
    REQUIRE(saveProject(p, original / "p.vela"));
    auto moved = dir / "moved";
    fs::rename(original, moved);
    Project q;
    REQUIRE(loadProject(moved / "p.vela", q));
    CHECK(q.assets.at(1).online);
    CHECK(pathFromUtf8(q.assets.at(1).path) == (moved / "media" / "a.mov").lexically_normal());
}

TEST_CASE("a relative media path is resolved against the project folder") {
    auto dir = tempDir("relpath");
    { std::ofstream(dir / "clip.mov") << "x"; }
    Project p = sampleProject();
    p.assets.at(1).path = "clip.mov";  // as written by hand or by older tools
    p.assets.at(1).relativePath.clear();
    REQUIRE(saveProject(p, dir / "p.vela"));
    Project q;
    REQUIRE(loadProject(dir / "p.vela", q));
    CHECK(q.assets.at(1).online);
    CHECK(pathFromUtf8(q.assets.at(1).path) == (dir / "clip.mov").lexically_normal());
}

TEST_CASE("missing media is reported offline, not fatal") {
    auto dir = tempDir("offline");
    Project p = sampleProject();
    p.assets.at(1).path = pathToUtf8(dir / "gone.mov");
    REQUIRE(saveProject(p, dir / "p.vela"));
    Project q;
    REQUIRE(loadProject(dir / "p.vela", q));
    CHECK_FALSE(q.assets.at(1).online);
}

TEST_CASE("compound clips and blend modes survive a save/load round trip (format 3)") {
    Project p = sampleProject();
    Sequence& s = p.sequences[0];
    Timeline tl(s, p.nextId, {}, &p.compounds);
    ObjectId cc = 0;
    REQUIRE(tl.createCompound({s.primary[0].id, s.primary[1].id}, "Both", &cc));
    REQUIRE(tl.duplicateAfter(cc));
    ClipSettings blended = s.primary[1].settings;
    blended.blendMode = BlendMode::SoftLight;
    REQUIRE(tl.setClipSettings(s.primary[1].id, blended));
    REQUIRE(p.compounds.size() == 1);
    {
        // A blend mode inside the compound too.
        Sequence& def = p.compounds.begin()->second;
        def.primary[0].settings.blendMode = BlendMode::Multiply;
    }
    const std::string json = projectToJson(p);
    CHECK(json.find("\"version\": 3") != std::string::npos);
    CHECK(json.find("\"compound\"") != std::string::npos);
    CHECK(json.find("soft-light") != std::string::npos);
    Project q;
    auto r = projectFromJson(json, q);
    INFO(r.error);
    REQUIRE(r);
    CHECK(q.sequences[0] == p.sequences[0]);
    CHECK(q.compounds == p.compounds);
    CHECK(q.nextId == p.nextId);
    CHECK(q.sequences[0].primary[1].settings.blendMode == BlendMode::SoftLight);
    CHECK(projectToJson(q) == json);

    // Projects without compound clips stay version 2 (readable by older builds), and
    // version-2 files (no "compounds", no "blend") still load.
    Project plain = sampleProject();
    const std::string v2 = projectToJson(plain);
    CHECK(v2.find("\"version\": 2") != std::string::npos);
    Project back;
    REQUIRE(projectFromJson(v2, back));
    CHECK(back.compounds.empty());
    CHECK(back.sequences[0].primary[0].settings.blendMode == BlendMode::Normal);
}

TEST_CASE("a project whose compound contains itself is rejected") {
    Project p = sampleProject();
    Sequence& s = p.sequences[0];
    Timeline tl(s, p.nextId, {}, &p.compounds);
    ObjectId cc = 0;
    REQUIRE(tl.createCompound({s.primary[0].id}, "Loop", &cc));
    Sequence& def = p.compounds.begin()->second;
    Clip self = s.primary[0];  // the instance
    self.id = p.allocateId();
    def.primary.push_back(self);  // bypasses the edit guard
    Project q;
    auto r = projectFromJson(projectToJson(p), q);
    CHECK_FALSE(r.ok);
    CHECK(r.error.find("contains itself") != std::string::npos);
}

TEST_CASE("proxy paths are saved and follow a moved project folder") {
    auto dir = tempDir("proxy");
    auto original = dir / "orig";
    fs::create_directories(original / "media");
    fs::create_directories(original / "p.vela-proxies");
    { std::ofstream(original / "media" / "a.mov") << "x"; }
    { std::ofstream(original / "p.vela-proxies" / "a-proxy.mov") << "y"; }
    Project p = sampleProject();
    p.assets.at(1).path = pathToUtf8(original / "media" / "a.mov");
    p.assets.at(1).proxyPath = pathToUtf8(original / "p.vela-proxies" / "a-proxy.mov");
    REQUIRE(saveProject(p, original / "p.vela"));
    {
        Project q;
        REQUIRE(loadProject(original / "p.vela", q));
        CHECK(q.assets.at(1).proxyPath == p.assets.at(1).proxyPath);
    }
    auto moved = dir / "moved";
    fs::rename(original, moved);
    Project q;
    REQUIRE(loadProject(moved / "p.vela", q));
    CHECK(pathFromUtf8(q.assets.at(1).proxyPath) == (moved / "p.vela-proxies" / "a-proxy.mov").lexically_normal());
    // No proxy: no keys written, and the field stays empty.
    Project none = sampleProject();
    const std::string text = projectToJson(none);
    CHECK(text.find("proxyPath") == std::string::npos);
    Project r;
    REQUIRE(projectFromJson(text, r));
    CHECK(r.assets.at(1).proxyPath.empty());
}

TEST_CASE("effect chains round trip through the preset JSON") {
    Effect blur;
    blur.type = "blur";
    blur.params["radius"].value = 4.5;
    blur.params["radius"].keys = {{0, 1.0, Interp::Linear}, {kTicksPerSecond, 8.0, Interp::Ease}};
    Effect lut;
    lut.type = "lut";
    lut.enabled = false;
    lut.data = "C:/luts/film.cube";
    Effect gain;
    gain.type = "gain";
    gain.params["gain"].value = -6;
    std::vector<Effect> video{blur, lut}, audio{gain}, v2, a2;
    REQUIRE(effectChainFromJson(effectChainToJson(video, audio), v2, a2));
    CHECK(v2 == video);
    CHECK(a2 == audio);
    CHECK_FALSE(effectChainFromJson("{\"format\":\"something\"}", v2, a2).ok);
    CHECK_FALSE(effectChainFromJson("not json", v2, a2).ok);
}

TEST_CASE("title animations, curves and stabilization data survive a save/load round trip") {
    Project p = sampleProject();
    Sequence& s = p.sequences[0];
    Timeline tl(s, p.nextId);
    Clip t = tl.makeTitle("Typed", 3 * kTicksPerSecond);
    t.title.animIn = TextAnimation::Typewriter;
    t.title.animInDuration = kTicksPerSecond;
    t.title.animOut = TextAnimation::SlideLeft;
    t.title.animOutDuration = kTicksPerSecond / 4;
    REQUIRE(tl.connect(t, 0, 2));
    Clip plain = tl.makeTitle("Static", kTicksPerSecond);
    REQUIRE(tl.connect(plain, kTicksPerSecond, 3));
    Effect curves;
    curves.type = "curves";
    curves.params["mix"].value = 1;
    curves.data = R"({"m":[[0,0],[0.5,0.6],[1,1]],"r":[[0,0.1],[1,0.9]]})";
    Effect stab;
    stab.type = "stabilize";
    stab.params["smoothness"].value = 0.7;
    stab.data = R"({"v":1,"asset":1,"rate":[30,1],"start":0,"aspect":1.7778,"n":1,"motion":"AAAAAAAA"})";
    REQUIRE(tl.setEffects(s.primary[0].id, {curves, stab}));
    const std::string json = projectToJson(p);
    CHECK(json.find("\"animIn\"") != std::string::npos);
    CHECK(json.find("\"typewriter\"") != std::string::npos);
    CHECK(json.find("\"slide-left\"") != std::string::npos);
    Project q;
    REQUIRE(projectFromJson(json, q));
    CHECK(q.sequences[0] == p.sequences[0]);
    CHECK(projectToJson(q) == json);
    // A title without animation writes no animation keys (older builds read it unchanged).
    Project only;
    Sequence os;
    os.id = only.allocateId();
    Timeline otl(os, only.nextId);
    REQUIRE(otl.append(otl.makeTitle("Static", kTicksPerSecond)));
    only.sequences.push_back(os);
    CHECK(projectToJson(only).find("anim") == std::string::npos);
    // Unknown animation names load as None.
    std::string odd = json;
    const size_t at = odd.find("\"typewriter\"");
    REQUIRE(at != std::string::npos);
    odd.replace(at, 12, "\"wobble\"");
    Project r;
    REQUIRE(projectFromJson(odd, r));
    bool found = false;
    for (const auto& pc : layoutSequence(r.sequences[0]))
        if (pc.clip->isTitle() && pc.clip->title.text == "Typed") {
            found = true;
            CHECK(pc.clip->title.animIn == TextAnimation::None);
            CHECK(pc.clip->title.animOut == TextAnimation::SlideLeft);
        }
    CHECK(found);
}

TEST_CASE("speed ramps, multicam clips and start timecodes survive a save/load round trip (format 4)") {
    Project p = sampleProject();
    Asset b = p.assets.at(1);
    b.id = p.allocateId();
    b.name = "cam-b.mov";
    b.path = "C:/media/cam-b.mov";
    b.info.hasAudio = true;
    b.info.timecode = "01:00:00;00";
    p.assets[b.id] = b;
    Sequence& s = p.sequences[0];
    Timeline tl(s, p.nextId, {}, &p.compounds, &p.multicams);
    const ObjectId first = s.primary[0].id;
    REQUIRE(tl.addSpeedSegment(first, s.primary[0].start + FrameRate(30000, 1001).frameToTicks(10)));
    REQUIRE(tl.setSegmentSpeed(first, 1, Rational(1, 2)));
    Multicam def = buildMulticam(p, {1, b.id}, {0, kTicksPerSecond / 2}, "Two cams", p.nextId);
    ObjectId mc = 0;
    REQUIRE(tl.createMulticam(def, 0, &mc));
    REQUIRE(tl.cutAndSwitchAngle(mc, FrameRate(30000, 1001).frameToTicks(30), p.multicams.begin()->second.angles[1].id,
                                 AngleSwitch::Video));
    const std::string json = projectToJson(p);
    CHECK(json.find("\"version\": 4") != std::string::npos);
    CHECK(json.find("\"ramp\"") != std::string::npos);
    CHECK(json.find("\"multicams\"") != std::string::npos);
    Project q;
    auto r = projectFromJson(json, q);
    INFO(r.error);
    REQUIRE(r);
    CHECK(q.sequences[0] == p.sequences[0]);
    CHECK(q.multicams == p.multicams);
    CHECK(q.assets.at(b.id).info.timecode == "01:00:00;00");
    CHECK(q.nextId == p.nextId);
    for (const auto& [id, m] : q.multicams)
        for (const auto& a : m.angles) CHECK(a.id < q.nextId);
    CHECK(projectToJson(q) == json);
    // A wrong stored nextId is raised above multicam and angle ids.
    std::string bad = json;
    const auto pos = bad.find("\"nextId\"");
    REQUIRE(pos != std::string::npos);
    bad.replace(pos, bad.find(',', pos) - pos, "\"nextId\": 1");
    Project q2;
    REQUIRE(projectFromJson(bad, q2));
    CHECK(q2.nextId == p.nextId);
    // A ramp with a negative speed is a damaged file (the writer stores what it is given).
    Project damaged = p;
    for (auto& c : damaged.sequences[0].primary)
        if (c.id == first) c.speedRamp[1].speed = Rational(-1, 2);
    Project q3;
    CHECK_FALSE(projectFromJson(projectToJson(damaged), q3));
}

TEST_CASE("Preserve Pitch survives a save/load round trip (format 5 only when off); older files load with it on") {
    Project p = sampleProject();
    Sequence& s = p.sequences[0];
    Timeline tl(s, p.nextId);
    const ObjectId first = s.primary[0].id;
    REQUIRE(tl.setSpeed(first, Rational(2, 1)));
    // On (the default) is not written: the file stays readable by version-2 builds.
    REQUIRE(s.primary[0].preservePitch);
    std::string json = projectToJson(p);
    CHECK(json.find("preservePitch") == std::string::npos);
    CHECK(json.find("\"version\": 2") != std::string::npos);
    // Off: written, and the file is version 5 (a version-4 build would drop the setting).
    REQUIRE(tl.setPreservePitch(first, false));
    CHECK_FALSE(tl.setPreservePitch(s.primary.size() + 1000, false));  // unknown clip
    json = projectToJson(p);
    CHECK(json.find("\"preservePitch\": false") != std::string::npos);
    CHECK(json.find("\"version\": 5") != std::string::npos);
    Project q;
    auto r = projectFromJson(json, q);
    INFO(r.error);
    REQUIRE(r);
    CHECK(q.sequences[0] == p.sequences[0]);
    CHECK_FALSE(q.sequences[0].primary[0].preservePitch);
    CHECK(q.sequences[0].primary[1].preservePitch);
    CHECK(projectToJson(q) == json);
    // A connected clip with the option off also makes the file version 5.
    Project c = sampleProject();
    c.sequences[0].primary[0].anchored.push_back(c.sequences[0].primary[1]);
    c.sequences[0].primary[0].anchored.back().id = c.allocateId();
    c.sequences[0].primary[0].anchored.back().lane = 1;
    c.sequences[0].primary[0].anchored.back().preservePitch = false;
    CHECK(projectToJson(c).find("\"version\": 5") != std::string::npos);
    // Files written before format 5 (no key) load with Preserve Pitch on, retimed or not.
    std::string old = projectToJson(sampleProject());
    REQUIRE(old.find("\"version\": 2") != std::string::npos);
    Project o;
    REQUIRE(projectFromJson(old, o));
    for (const auto& clip : o.sequences[0].primary) CHECK(clip.preservePitch);
    // A version-4 file with a retimed clip.
    Project v4 = sampleProject();
    Timeline t4(v4.sequences[0], v4.nextId);
    REQUIRE(t4.addSpeedSegment(v4.sequences[0].primary[0].id, v4.sequences[0].primary[0].start + kTicksPerSecond / 2));
    REQUIRE(t4.setSegmentSpeed(v4.sequences[0].primary[0].id, 1, Rational(2, 1)));
    const std::string j4 = projectToJson(v4);
    REQUIRE(j4.find("\"version\": 4") != std::string::npos);
    Project o4;
    REQUIRE(projectFromJson(j4, o4));
    CHECK(o4.sequences[0].primary[0].preservePitch);
    // Media clips only.
    Sequence ts;
    Timeline tt(ts, p.nextId);
    REQUIRE(tt.append(tt.makeGap(kTicksPerSecond)));
    CHECK_FALSE(tt.setPreservePitch(ts.primary[0].id, false));
}
