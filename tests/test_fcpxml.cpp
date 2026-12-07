// FCPXML interchange tests: exact time conversion, the spec's reference document
// (docs/research/fcp-behavior.md §11.7) and export -> import round trips.
#include "vela/core/Timeline.h"
#include "vela/interchange/Fcpxml.h"

#include <catch2/catch_test_macros.hpp>

using namespace vela;

namespace {

const FrameRate kNtsc{30000, 1001};
Ticks f(int64_t n) { return kNtsc.frameToTicks(n); }

// The reference example from fcp-behavior.md §11.7 (written for the spec, 29.97 fps).
const char* kExample = R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE fcpxml>
<fcpxml version="1.10">
  <resources>
    <format id="r1" name="FFVideoFormat1080p2997" frameDuration="1001/30000s" width="1920" height="1080"/>
    <asset id="r2" name="A" start="0s" duration="600600/30000s" hasVideo="1" hasAudio="1" format="r1" audioSources="1" audioChannels="2" audioRate="48000">
      <media-rep kind="original-media" src="file:///media/A.mov"/>
    </asset>
    <asset id="r3" name="B" start="0s" duration="600600/30000s" hasVideo="1" hasAudio="1" format="r1" audioSources="1" audioChannels="2" audioRate="48000">
      <media-rep kind="original-media" src="file:///media/B.mov"/>
    </asset>
    <asset id="r4" name="Music" start="0s" duration="600600/30000s" hasVideo="0" hasAudio="1" audioSources="1" audioChannels="2" audioRate="48000">
      <media-rep kind="original-media" src="file:///media/music.wav"/>
    </asset>
    <asset id="r5" name="C" start="0s" duration="600600/30000s" hasVideo="1" hasAudio="1" format="r1" audioSources="1" audioChannels="2" audioRate="48000">
      <media-rep kind="original-media" src="file:///media/C%20clip.mov"/>
    </asset>
  </resources>
  <library>
    <event name="Example Event">
      <project name="Magnetic Example">
        <sequence format="r1" duration="360360/30000s" tcStart="0s" tcFormat="NDF" audioLayout="stereo" audioRate="48k">
          <spine>
            <asset-clip name="A" ref="r2" offset="0s" start="60060/30000s" duration="165165/30000s" audioRole="dialogue">
              <asset-clip name="B" ref="r3" lane="1" offset="90090/30000s" start="0s" duration="60060/30000s" srcEnable="video"/>
              <asset-clip name="Music" ref="r4" lane="-1" offset="60060/30000s" start="0s" duration="300300/30000s" audioRole="music"/>
              <marker start="105105/30000s" duration="1001/30000s" value="Beat"/>
            </asset-clip>
            <transition name="Cross Dissolve" offset="135135/30000s" duration="30030/30000s"/>
            <asset-clip name="C" ref="r5" offset="135135/30000s" start="285285/30000s" duration="135135/30000s" audioRole="dialogue"/>
            <gap name="Gap" offset="270270/30000s" start="3600s" duration="90090/30000s">
              <spine lane="1" offset="3600s">
                <asset-clip name="B2" ref="r3" offset="0s" start="120120/30000s" duration="45045/30000s"/>
                <asset-clip name="C2" ref="r5" offset="45045/30000s" start="0s" duration="45045/30000s"/>
              </spine>
            </gap>
          </spine>
        </sequence>
      </project>
    </event>
  </library>
</fcpxml>)";

std::optional<PlacedClip> byName(const Sequence& s, const std::string& name) {
    for (const auto& pc : layoutSequence(s))
        if (pc.clip->name == name) return pc;
    return std::nullopt;
}

}  // namespace

TEST_CASE("FCPXML rational time is exact") {
    CHECK(fcpTime(f(1)) == "1001/30000s");
    CHECK(fcpTime(5 * kTicksPerSecond) == "5s");
    CHECK(fcpTime(0) == "0s");
    Ticks t = 0;
    REQUIRE(parseFcpTime("360360/30000s", t));
    CHECK(t == f(360));
    REQUIRE(parseFcpTime("3600s", t));
    CHECK(t == 3600 * kTicksPerSecond);
    CHECK_FALSE(parseFcpTime("12", t));
    CHECK_FALSE(parseFcpTime("1/0s", t));
    CHECK_FALSE(parseFcpTime("abc/30s", t));
}

TEST_CASE("imports the spec's reference FCPXML with exact positions") {
    Project p;
    auto r = importFcpxml(kExample, p);
    INFO(r.error);
    REQUIRE(r.ok);
    REQUIRE(p.sequences.size() == 1);
    const Sequence& s = p.sequences[0];
    CHECK(s.format.frameRate == kNtsc);
    CHECK(s.format.width == 1920);
    CHECK(sequenceDuration(s) == f(360));
    // A: project 0..150 (cut at the transition centre), source in 60f; 30f transition.
    auto a = byName(s, "A");
    REQUIRE(a);
    CHECK(a->range == TimeRange{0, f(150)});
    CHECK(a->clip->start == f(60));
    CHECK(a->clip->transitionOut == f(30));
    // C: visible from the cut (150f) with source in 300f, ends at 270f.
    auto c = byName(s, "C");
    REQUIRE(c);
    CHECK(c->range == TimeRange{f(150), f(120)});
    CHECK(c->clip->start == f(300));
    // Connected clips keep their parent-local anchoring: B at 30f (video only), music at 0.
    auto b = byName(s, "B");
    REQUIRE(b);
    CHECK(b->range.start == f(30));
    CHECK(b->lane == 1);
    CHECK_FALSE(b->clip->settings.audioEnabled);
    auto music = byName(s, "Music");
    REQUIRE(music);
    CHECK(music->range == TimeRange{0, f(300)});
    CHECK(music->lane == -1);
    // The gap carries a two-clip connected storyline starting at its first frame.
    auto b2 = byName(s, "B2");
    auto c2 = byName(s, "C2");
    REQUIRE(b2);
    REQUIRE(c2);
    CHECK(b2->range == TimeRange{f(270), f(45)});
    CHECK(c2->range == TimeRange{f(315), f(45)});
    // Marker at clip-local 105f on A (start 60f) -> project frame 45.
    REQUIRE(s.markers.size() == 1);
    CHECK(s.markers[0].time == f(45));
    CHECK(s.markers[0].name == "Beat");
    // Percent-encoded URL decoded.
    bool found = false;
    for (const auto& [id, asset] : p.assets) found |= asset.path == "/media/C clip.mov";
    CHECK(found);
    ObjectId next = p.nextId;
    for (const auto& [id, asset] : p.assets) CHECK(id < next);
}

TEST_CASE("export then import reproduces the edit") {
    Project p;
    Asset a;
    a.id = p.allocateId();
    a.name = "Clip A";
    a.path = "C:/Media/클립 A.mov";  // non-ASCII path survives URL encoding
    a.info.hasVideo = a.info.hasAudio = true;
    a.info.duration = f(600);
    a.info.width = 1920;
    a.info.height = 1080;
    a.info.frameRate = kNtsc;
    a.info.sampleRate = 48000;
    a.info.channels = 2;
    p.assets[a.id] = a;
    Sequence s;
    s.id = p.allocateId();
    s.name = "Round Trip";
    s.format = {1920, 1080, kNtsc};
    Timeline tl(s, p.nextId);
    Clip c1 = tl.makeMediaClip(a, f(60), f(150));
    ObjectId id1 = c1.id;
    REQUIRE(tl.append(c1));
    REQUIRE(tl.append(tl.makeMediaClip(a, f(300), f(120))));
    REQUIRE(tl.insertGap(f(270), f(90)));
    Clip broll = tl.makeMediaClip(a, f(0), f(60));
    broll.settings.audioEnabled = false;
    broll.settings.opacity = 0.5;
    broll.settings.volumeDb = -6;
    REQUIRE(tl.connect(broll, f(30), 1));
    Clip title = tl.makeTitle("Hello", f(90));
    title.title.size = 0.1;
    REQUIRE(tl.connect(title, f(200), 2));
    REQUIRE(tl.setTransition(id1, f(30)));
    REQUIRE(tl.addMarker(f(45), "Beat"));
    p.sequences.push_back(s);

    std::string xml;
    auto ex = exportFcpxml(p, p.sequences[0], xml);
    REQUIRE(ex.ok);
    CHECK(xml.find("<fcpxml version=\"1.10\">") != std::string::npos);
    CHECK(xml.find("frameDuration=\"1001/30000s\"") != std::string::npos);
    CHECK(xml.find("%ED%81%B4") != std::string::npos);  // UTF-8 of 클 percent-encoded

    Project q;
    auto im = importFcpxml(xml, q);
    INFO(im.error);
    REQUIRE(im.ok);
    const Sequence& s1 = p.sequences[0];
    const Sequence& s2 = q.sequences[0];
    CHECK(sequenceDuration(s2) == sequenceDuration(s1));
    auto L1 = layoutSequence(s1), L2 = layoutSequence(s2);
    REQUIRE(L1.size() == L2.size());
    for (size_t i = 0; i < L1.size(); ++i) {
        INFO("item " << i << " " << L1[i].clip->name);
        CHECK(L2[i].range == L1[i].range);
        CHECK(L2[i].lane == L1[i].lane);
        CHECK(L2[i].clip->kind == L1[i].clip->kind);
        CHECK(L2[i].clip->start == L1[i].clip->start);
        CHECK(L2[i].clip->transitionOut == L1[i].clip->transitionOut);
        CHECK(L2[i].clip->settings.audioEnabled == L1[i].clip->settings.audioEnabled);
        CHECK(L2[i].clip->settings.opacity == L1[i].clip->settings.opacity);
        CHECK(L2[i].clip->settings.volumeDb == L1[i].clip->settings.volumeDb);
    }
    REQUIRE(s2.markers.size() == 1);
    CHECK(s2.markers[0].time == f(45));
    bool titleOk = false;
    for (const auto& pc : L2)
        if (pc.clip->isTitle()) titleOk = pc.clip->title.text == "Hello" && std::abs(pc.clip->title.size - 0.1) < 1e-6;
    CHECK(titleOk);
    bool pathOk = false;
    for (const auto& [id, asset] : q.assets) pathOk |= asset.path == "C:/Media/클립 A.mov";
    CHECK(pathOk);
}

TEST_CASE("asset timecode origins (asset start) map to media time and back") {
    const char* xml = R"(<fcpxml version="1.10"><resources>
      <format id="r1" frameDuration="1/25s" width="1920" height="1080"/>
      <asset id="r2" name="Cam" start="3600s" duration="60s" hasVideo="1" hasAudio="0" format="r1">
        <media-rep kind="original-media" src="file:///cam.mov"/></asset></resources>
      <library><event name="e"><project name="Origin"><sequence format="r1" tcStart="0s"><spine>
        <asset-clip ref="r2" name="Cam" offset="0s" start="3612s" duration="10s">
          <asset-clip ref="r2" name="Child" lane="1" offset="3614s" start="3600s" duration="2s"/>
        </asset-clip>
      </spine></sequence></project></event></library></fcpxml>)";
    Project p;
    auto r = importFcpxml(xml, p);
    REQUIRE(r.ok);
    CHECK(p.name == "Origin");
    const Sequence& s = p.sequences[0];
    const Clip& c = s.primary[0];
    CHECK(c.mediaTime(c.start) == 12 * kTicksPerSecond);  // 12 s into the file
    auto child = byName(s, "Child");
    REQUIRE(child);
    CHECK(child->range.start == 2 * kTicksPerSecond);
    CHECK(child->clip->mediaTime(child->clip->start) == 0);
    // Export writes media time (asset start 0s) and keeps the child's position.
    std::string out;
    REQUIRE(exportFcpxml(p, s, out).ok);
    CHECK(out.find("start=\"12s\"") != std::string::npos);
    Project q;
    REQUIRE(importFcpxml(out, q).ok);
    auto child2 = byName(q.sequences[0], "Child");
    REQUIRE(child2);
    CHECK(child2->range.start == 2 * kTicksPerSecond);
}

TEST_CASE("markers after a transition export at the right time") {
    Project p;
    Asset a;
    a.id = p.allocateId();
    a.name = "A";
    a.path = "/m/a.mov";
    a.info.hasVideo = true;
    a.info.duration = f(600);
    a.info.width = 1920;
    a.info.height = 1080;
    a.info.frameRate = kNtsc;
    p.assets[a.id] = a;
    Sequence s;
    s.format = {1920, 1080, kNtsc};
    Timeline tl(s, p.nextId);
    Clip c1 = tl.makeMediaClip(a, f(60), f(100));
    ObjectId id1 = c1.id;
    REQUIRE(tl.append(c1));
    REQUIRE(tl.append(tl.makeMediaClip(a, f(200), f(100))));
    REQUIRE(tl.setTransition(id1, f(20)));
    REQUIRE(tl.addMarker(f(150), "After"));
    p.sequences.push_back(s);
    std::string xml;
    REQUIRE(exportFcpxml(p, p.sequences[0], xml).ok);
    Project q;
    REQUIRE(importFcpxml(xml, q).ok);
    REQUIRE(q.sequences[0].markers.size() == 1);
    CHECK(q.sequences[0].markers[0].time == f(150));
}

TEST_CASE("malformed or foreign XML is rejected with a message") {
    Project p;
    auto r = importFcpxml("<fcpxml version=\"1.10\"><resources>", p);
    CHECK_FALSE(r.ok);
    CHECK_FALSE(r.error.empty());
    r = importFcpxml("<xmeml version=\"5\"/>", p);
    CHECK_FALSE(r.ok);
    r = importFcpxml("<fcpxml version=\"1.10\"><resources/></fcpxml>", p);
    CHECK_FALSE(r.ok);  // no project
}

TEST_CASE("compound clips round-trip as <media><sequence> resources and <ref-clip>") {
    Project p;
    Asset a;
    a.id = p.allocateId();
    a.name = "A";
    a.path = "/m/a.mov";
    a.info.hasVideo = a.info.hasAudio = true;
    a.info.duration = f(600);
    a.info.width = 1920;
    a.info.height = 1080;
    a.info.frameRate = kNtsc;
    p.assets[a.id] = a;
    Sequence s;
    s.id = p.allocateId();
    s.name = "Compounds";
    s.format = {1920, 1080, kNtsc};
    Timeline tl(s, p.nextId, {}, &p.compounds);
    Clip c1 = tl.makeMediaClip(a, f(60), f(100));
    Clip c2 = tl.makeMediaClip(a, f(200), f(50));
    const ObjectId id1 = c1.id, id2 = c2.id;
    REQUIRE(tl.append(c1));
    REQUIRE(tl.append(c2));
    REQUIRE(tl.append(tl.makeMediaClip(a, f(300), f(40))));
    Clip inner = tl.makeMediaClip(a, f(0), f(30));
    inner.name = "Inner B-roll";
    REQUIRE(tl.connect(inner, f(20), 1));  // connected to c1: goes inside
    ObjectId cc = 0;
    REQUIRE(tl.createCompound({id1, id2}, "My Compound", &cc));
    REQUIRE(tl.rippleTrimStart(cc, f(10)));  // the instance shows compound time 10..150
    Clip over = tl.makeTitle("On compound", f(20));
    over.name = "Over";
    REQUIRE(tl.connect(over, f(30), 2));  // connected to the compound clip
    REQUIRE(tl.duplicateAfter(cc));       // second instance of the same definition
    REQUIRE(tl.validate().empty());
    p.sequences.push_back(s);

    std::string xml;
    auto ex = exportFcpxml(p, p.sequences[0], xml);
    REQUIRE(ex.ok);
    CHECK(xml.find("<media id=") != std::string::npos);
    CHECK(xml.find("name=\"My Compound\"") != std::string::npos);
    CHECK(xml.find("<ref-clip") != std::string::npos);
    // One definition, written once for both instances.
    CHECK(xml.find("<media ") == xml.rfind("<media "));

    Project q;
    auto im = importFcpxml(xml, q);
    INFO(im.error);
    REQUIRE(im.ok);
    for (const auto& w : im.warnings) CHECK(w.find("imported as gaps") == std::string::npos);
    REQUIRE(q.compounds.size() == 1);
    const Sequence& defP = p.compounds.begin()->second;
    const Sequence& defQ = q.compounds.begin()->second;
    CHECK(defQ.name == "My Compound");
    CHECK(compoundDuration(defQ) == compoundDuration(defP));
    auto LP = layoutSequence(defP), LQ = layoutSequence(defQ);
    REQUIRE(LP.size() == LQ.size());
    for (size_t i = 0; i < LP.size(); ++i) {
        CHECK(LQ[i].range == LP[i].range);
        CHECK(LQ[i].lane == LP[i].lane);
        CHECK(LQ[i].clip->start == LP[i].clip->start);
    }
    const Sequence& s1 = p.sequences[0];
    const Sequence& s2 = q.sequences[0];
    auto L1 = layoutSequence(s1), L2 = layoutSequence(s2);
    REQUIRE(L1.size() == L2.size());
    int compounds = 0;
    for (size_t i = 0; i < L1.size(); ++i) {
        INFO("item " << i << " " << L1[i].clip->name);
        CHECK(L2[i].range == L1[i].range);
        CHECK(L2[i].lane == L1[i].lane);
        CHECK(L2[i].clip->kind == L1[i].clip->kind);
        CHECK(L2[i].clip->start == L1[i].clip->start);
        if (L2[i].clip->isCompound()) {
            ++compounds;
            CHECK(L2[i].clip->compoundId == defQ.id);
            CHECK(L2[i].clip->name == "My Compound");
        }
    }
    CHECK(compounds == 2);
    auto ov = byName(s2, "Over");
    REQUIRE(ov);
    CHECK(ov->range.start == f(30));
    CHECK(ov->lane == 2);
}

TEST_CASE("an FCP ref-clip with a compound tcStart maps to compound time") {
    const char* xml = R"(<fcpxml version="1.10"><resources>
      <format id="r1" frameDuration="1/25s" width="1920" height="1080"/>
      <asset id="r2" name="Cam" start="0s" duration="60s" hasVideo="1" hasAudio="0" format="r1">
        <media-rep kind="original-media" src="file:///cam.mov"/></asset>
      <media id="r3" name="Nest"><sequence format="r1" duration="10s" tcStart="3600s"><spine>
        <asset-clip ref="r2" name="Shot" offset="3600s" start="5s" duration="10s"/>
      </spine></sequence></media>
      <media id="r4" name="Cams"><multicam/></media></resources>
      <library><event name="e"><project name="P"><sequence format="r1" tcStart="0s"><spine>
        <ref-clip ref="r3" name="Nest" offset="0s" start="3602s" duration="6s">
          <asset-clip ref="r2" name="Child" lane="1" offset="3603s" start="0s" duration="1s"/>
        </ref-clip>
      </spine></sequence></project></event></library></fcpxml>)";
    Project p;
    auto r = importFcpxml(xml, p);
    REQUIRE(r.ok);
    REQUIRE(p.compounds.size() == 1);
    const Sequence& def = p.compounds.begin()->second;
    REQUIRE(def.primary.size() == 1);
    CHECK(def.primary[0].duration == 10 * kTicksPerSecond);
    const Clip& rc = p.sequences[0].primary[0];
    CHECK(rc.isCompound());
    CHECK(rc.start == 2 * kTicksPerSecond);  // 3602 s - tcStart 3600 s
    CHECK(rc.duration == 6 * kTicksPerSecond);
    auto child = byName(p.sequences[0], "Child");
    REQUIRE(child);
    CHECK(child->range.start == kTicksPerSecond);  // 3603 - 3602
    // Multicam resources are imported when an mc-clip uses them (see the mc-clip round trip);
    // this empty, unused one creates nothing. (Before multicam support this test expected an
    // "unsupported" warning here.)
    CHECK(p.multicams.empty());
}

TEST_CASE("animated titles export static with a warning") {
    Project p;
    Sequence s;
    s.id = p.allocateId();
    s.format = {1920, 1080, kNtsc};
    Timeline tl(s, p.nextId);
    Clip t = tl.makeTitle("Hello", f(90));
    t.title.animIn = TextAnimation::Fade;
    REQUIRE(tl.append(t));
    p.sequences.push_back(s);
    std::string xml;
    auto ex = exportFcpxml(p, p.sequences[0], xml);
    REQUIRE(ex.ok);
    bool warned = false;
    for (const auto& w : ex.warnings) warned |= w.find("Title animations") != std::string::npos;
    CHECK(warned);
    CHECK(xml.find("Hello") != std::string::npos);
    // Without animation: no such warning.
    Project p2;
    Sequence s2;
    s2.id = p2.allocateId();
    s2.format = {1920, 1080, kNtsc};
    Timeline tl2(s2, p2.nextId);
    REQUIRE(tl2.append(tl2.makeTitle("Static", f(30))));
    p2.sequences.push_back(s2);
    std::string xml2;
    auto ex2 = exportFcpxml(p2, p2.sequences[0], xml2);
    REQUIRE(ex2.ok);
    for (const auto& w : ex2.warnings) CHECK(w.find("Title animations") == std::string::npos);
}

TEST_CASE("multicam clips round-trip as <media><multicam> resources and <mc-clip> with mc-source") {
    Project p;
    auto addAsset = [&](const std::string& name, int64_t frames, bool video) {
        Asset a;
        a.id = p.allocateId();
        a.name = name;
        a.path = "/m/" + name + ".mov";
        a.info.hasVideo = video;
        a.info.hasAudio = true;
        a.info.duration = f(frames);
        a.info.width = 1920;
        a.info.height = 1080;
        a.info.frameRate = kNtsc;
        p.assets[a.id] = a;
        return a.id;
    };
    const ObjectId camA = addAsset("CamA", 600, true), camB = addAsset("CamB", 500, true), rec = addAsset("Recorder", 700, false);
    Sequence s;
    s.id = p.allocateId();
    s.name = "Multicam";
    s.format = {1920, 1080, kNtsc};
    Timeline tl(s, p.nextId, {}, &p.compounds, &p.multicams);
    Multicam def = buildMulticam(p, {camA, camB, rec}, {f(30), f(0), f(-15)}, "Concert", p.nextId);
    ObjectId mc = 0;
    REQUIRE(tl.createMulticam(def, 0, &mc));
    const Multicam& d = p.multicams.begin()->second;
    // Cut to camera B (video only) at frame 120, keep the recorder's audio from frame 240.
    REQUIRE(tl.switchAngle(mc, d.angles[2].id, AngleSwitch::Audio));
    REQUIRE(tl.cutAndSwitchAngle(mc, f(120), d.angles[1].id, AngleSwitch::Video));
    REQUIRE(tl.rippleTrimStart(s.primary[0].id, f(10)));  // local start 10: written start 10 frames
    std::string xml;
    auto er = exportFcpxml(p, s, xml);
    REQUIRE(er.ok);
    INFO(xml);
    CHECK(xml.find("<multicam") != std::string::npos);
    CHECK(xml.find("<mc-angle") != std::string::npos);
    CHECK(xml.find("<mc-clip") != std::string::npos);
    CHECK(xml.find("srcEnable=\"video\"") != std::string::npos);
    CHECK(xml.find("srcEnable=\"audio\"") != std::string::npos);

    Project q;
    auto ir = importFcpxml(xml, q);
    REQUIRE(ir.ok);
    REQUIRE(q.multicams.size() == 1);
    const Multicam& qd = q.multicams.begin()->second;
    REQUIRE(qd.angles.size() == 3);
    for (size_t i = 0; i < 3; ++i) {
        CHECK(qd.angles[i].offset == d.angles[i].offset);
        CHECK(qd.angles[i].name == d.angles[i].name);
        CHECK(q.assets.at(qd.angles[i].assetId).name == p.assets.at(d.angles[i].assetId).name);
    }
    CHECK(qd.duration == d.duration);
    const Sequence& qs = q.sequences.at(0);
    REQUIRE(qs.primary.size() == s.primary.size());
    for (size_t i = 0; i < s.primary.size(); ++i) {
        const Clip& a = s.primary[i];
        const Clip& b = qs.primary[i];
        CHECK(b.isMulticam());
        CHECK(b.start == a.start);
        CHECK(b.duration == a.duration);
        CHECK(qd.angleIndex(b.videoAngle) == d.angleIndex(a.videoAngle));
        CHECK(qd.angleIndex(b.audioAngle) == d.angleIndex(a.audioAngle));
    }
    Timeline qt(const_cast<Sequence&>(qs), q.nextId, {}, &q.compounds, &q.multicams);
    CHECK(qt.validate().empty());
}
