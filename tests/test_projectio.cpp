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

TEST_CASE("missing media is reported offline, not fatal") {
    auto dir = tempDir("offline");
    Project p = sampleProject();
    p.assets.at(1).path = pathToUtf8(dir / "gone.mov");
    REQUIRE(saveProject(p, dir / "p.vela"));
    Project q;
    REQUIRE(loadProject(dir / "p.vela", q));
    CHECK_FALSE(q.assets.at(1).online);
}
