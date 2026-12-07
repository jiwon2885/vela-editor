// Media tests for multicam clips (sync, angle rendering and audio), speed ramps and B-029
// (reverse retime). All media is generated here: frame-coded video with per-angle colour
// seeds, and deterministic noise audio delayed by a known amount between angles.
#include "vela/core/ProjectIO.h"
#include "vela/core/Timeline.h"
#include "vela/media/Media.h"
#include "vela/media/Render.h"
#include "vela/media/Sync.h"
#include "vela/media/TestMedia.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <random>

using namespace vela;
namespace fs = std::filesystem;

namespace {

fs::path workDir() {
    static fs::path d = [] {
        auto p = fs::temp_directory_path() / ("vela-multicam-" + std::to_string(std::random_device{}()));
        fs::remove_all(p);
        fs::create_directories(p);
        return p;
    }();
    return d;
}

const FrameRate kRate{30, 1};
Ticks F(int64_t n) { return kRate.frameToTicks(n); }

std::string gen(const std::string& name, const TestPattern& p) {
    const auto path = pathToUtf8(workDir() / name);
    if (!fs::exists(pathFromUtf8(path))) {
        std::string err;
        INFO(err);
        REQUIRE(generateTestMedia(path, p, &err));
    }
    return path;
}

TestPattern pattern(int seed, int64_t frames, uint32_t noiseSeed, int64_t delaySamples) {
    TestPattern p;
    p.width = 320;
    p.height = 180;
    p.frames = frames;
    p.colorSeed = seed;
    p.syncEvery = 0;  // no flashes or bursts: the audio is the noise
    p.audioNoiseSeed = noiseSeed;
    p.audioDelaySamples = delaySamples;
    return p;
}

Asset importAsset(Project& proj, const std::string& path) {
    auto r = probeMedia(path);
    INFO(r.error);
    REQUIRE(r.ok);
    Asset a;
    a.id = proj.allocateId();
    a.path = path;
    a.name = pathToUtf8(pathFromUtf8(path).stem());
    a.info = r.info;
    proj.assets[a.id] = a;
    return a;
}

// Squared distance between the mean colour of a background patch (left edge, below the
// code band, away from the centre square) and the colour the generator drew for `seed`.
double colorDistance(const Image& img, int seed, int64_t frame) {
    TestPattern p;
    p.colorSeed = seed;
    p.width = img.width;
    p.height = img.height;
    const Image ref = makePatternFrame(p, frame);
    const int y = img.height / 2, h = img.height / 5, w = img.width / 8;
    double a[3], b[3];
    meanColor(img, 4, y, w, h, a);
    meanColor(ref, 4, y, w, h, b);
    double d = 0;
    for (int i = 0; i < 3; ++i) d += (a[i] - b[i]) * (a[i] - b[i]);
    return d;
}

}  // namespace

// ---- audio sync -------------------------------------------------------------------------------

TEST_CASE("sync: normalised cross-correlation finds a known lag (synthetic signals)") {
    std::mt19937 rng(5);
    std::normal_distribution<float> n(0.f, 1.f);
    std::vector<float> a(12000);
    for (auto& x : a) x = n(rng);
    // b is a delayed by 123 samples with extra noise and a different gain.
    std::vector<float> b(10000);
    for (size_t i = 0; i < b.size(); ++i) b[i] = (i >= 123 ? 0.5f * a[i - 123] : 0.f) + 0.1f * n(rng);
    LagEstimate e = estimateLag(a, b, 2000, 1000);
    REQUIRE(e.ok);
    CHECK(e.lag == 123);
    CHECK(e.score > 0.9);
    CHECK(e.runnerUp < 0.2);
    // Negative lag: b starts later in a's timeline (b[n] = a[n + 77]).
    std::vector<float> c(a.begin() + 77, a.begin() + 77 + 9000);
    e = estimateLag(a, c, 2000, 1000);
    REQUIRE(e.ok);
    CHECK(e.lag == -77);
    // Lags outside the window are not considered; no overlap at all is reported.
    e = estimateLag(a, b, 100, 1000);
    CHECK(e.lag != 123);
    CHECK_FALSE(estimateLag({}, b, 100, 10).ok);
}

TEST_CASE("sync: audio sync of generated angles is within one frame of the known delay") {
    // B is A's sound delayed by 0.5 s (B started recording 0.5 s earlier than A); C has
    // unrelated sound; D has no audio.
    Project proj;
    const Asset a = importAsset(proj, gen("sync-a.mp4", pattern(1, 150, 7, 0)));
    const Asset b = importAsset(proj, gen("sync-b.mp4", pattern(4, 150, 7, 24000)));
    TestPattern dp = pattern(6, 60, 0, 0);
    dp.audio = false;
    const Asset d = importAsset(proj, gen("sync-d.mp4", dp));
    SyncOptions opt;
    opt.maxLagSeconds = 3;
    opt.windowSeconds = 5;
    double lastProgress = 0;
    SyncResult r = syncByAudio({&a, &b, &d}, opt, [&](double p) {
        lastProgress = p;
        return true;
    });
    INFO(r.error);
    REQUIRE(r.ok);
    CHECK(lastProgress == 1.0);
    REQUIRE(r.offsets.size() == 3);
    CHECK(r.offsets[0] == 0);
    INFO("offset of B: " << ticksToSeconds(r.offsets[1]) << " s, score " << r.confidence[1]);
    CHECK(std::llabs(r.offsets[1] + kTicksPerSecond / 2) <= kRate.frameDuration());  // -0.5 s +- 1 frame
    // In practice it is sample-accurate at the 4 kHz analysis rate (0.25 ms).
    CHECK(std::llabs(r.offsets[1] + kTicksPerSecond / 2) <= kTicksPerSecond / 1000);
    CHECK(r.confidence[1] > 0.5);
    CHECK(r.offsets[2] == 0);  // no audio: aligned at its start, with a note
    REQUIRE_FALSE(r.notes.empty());
    // The other way round: B as the reference puts A 0.5 s later.
    r = syncByAudio({&b, &a}, opt);
    REQUIRE(r.ok);
    CHECK(std::llabs(r.offsets[1] - kTicksPerSecond / 2) <= kTicksPerSecond / 1000);
    // Built into a multicam definition: A starts 0.5 s into multicam time, B at 0.
    Multicam m = buildMulticam(proj, {a.id, b.id}, r.offsets, "MC", proj.nextId);
    CHECK(m.angles[0].offset == 0);  // B (reference here) is earliest
    CHECK(std::llabs(m.angles[1].offset - kTicksPerSecond / 2) <= kTicksPerSecond / 1000);
    // Cancellation.
    r = syncByAudio({&a, &b}, opt, [](double p) { return p < 0.2; });
    CHECK(r.cancelled);
    CHECK_FALSE(r.ok);
    // The first angle needs audio.
    r = syncByAudio({&d, &a}, opt);
    CHECK_FALSE(r.ok);
}

TEST_CASE("sync: start timecodes from .mov files give the offsets") {
    Project proj;
    TestPattern p1 = pattern(1, 30, 0, 0), p2 = pattern(2, 30, 0, 0);
    p1.audio = p2.audio = false;
    p1.timecode = "01:00:00:00";
    p2.timecode = "01:00:01:15";
    const Asset a = importAsset(proj, gen("tc-a.mov", p1));
    const Asset b = importAsset(proj, gen("tc-b.mov", p2));
    CHECK(a.info.timecode == "01:00:00:00");
    CHECK(b.info.timecode == "01:00:01:15");
    SyncResult r = syncByTimecode({&a, &b});
    REQUIRE(r.ok);
    CHECK(r.offsets[0] == 0);
    CHECK(r.offsets[1] == F(45));
    // Without timecodes: an error, nothing synchronised.
    TestPattern p3 = pattern(3, 30, 0, 0);
    p3.audio = false;
    const Asset c = importAsset(proj, gen("tc-none.mp4", p3));
    CHECK(c.info.timecode.empty());
    CHECK_FALSE(syncByTimecode({&c}).ok);
}

TEST_CASE("B-038: timecode sync across midnight wraps by 24 hours (with a note)") {
    Project proj;
    TestPattern p1 = pattern(1, 30, 0, 0), p2 = pattern(2, 30, 0, 0), p3 = pattern(3, 30, 0, 0);
    p1.audio = p2.audio = p3.audio = false;
    p1.timecode = "23:59:50:00";  // started 20 s before the second camera, across midnight
    p2.timecode = "00:00:10:00";
    p3.timecode = "11:00:00:00";  // 11 h later than p1's day: no wrap below 12 h
    const Asset a = importAsset(proj, gen("tc-night-a.mov", p1));
    const Asset b = importAsset(proj, gen("tc-night-b.mov", p2));
    const Asset c = importAsset(proj, gen("tc-night-c.mov", p3));
    REQUIRE(a.info.timecode == "23:59:50:00");
    SyncResult r = syncByTimecode({&a, &b});
    REQUIRE(r.ok);
    CHECK(r.offsets[1] == 20 * kTicksPerSecond);
    bool noted = false;
    for (const auto& n : r.notes) noted |= n.find("midnight") != std::string::npos;
    CHECK(noted);
    // The other way round: the first camera is 20 s later.
    r = syncByTimecode({&b, &a});
    REQUIRE(r.ok);
    CHECK(r.offsets[1] == -20 * kTicksPerSecond);
    // 00:00:10 -> 11:00:00 is less than 12 h: taken as is, no note.
    r = syncByTimecode({&b, &c});
    REQUIRE(r.ok);
    CHECK(r.offsets[1] == 11 * 3600 * kTicksPerSecond - 10 * kTicksPerSecond);
    CHECK(r.notes.empty());
}

TEST_CASE("B-037: a cancel reported at the very end of audio sync cancels it") {
    Project proj;
    const Asset a = importAsset(proj, gen("sync-a.mp4", pattern(1, 150, 7, 0)));
    const Asset b = importAsset(proj, gen("sync-b.mp4", pattern(4, 150, 7, 24000)));
    TestPattern dp = pattern(6, 60, 0, 0);
    dp.audio = false;
    const Asset d = importAsset(proj, gen("sync-d.mp4", dp));
    SyncOptions opt;
    opt.maxLagSeconds = 3;
    opt.windowSeconds = 5;
    // Cancelled while the last angle was being correlated: the next report says so.
    SyncResult r = syncByAudio({&a, &b}, opt, [](double p) { return p < 0.94; });
    CHECK(r.cancelled);
    CHECK_FALSE(r.ok);
    // Only the final report (1.0) sees the cancel: still cancelled (it used to be ignored).
    r = syncByAudio({&a, &b}, opt, [](double p) { return p < 1.0; });
    CHECK(r.cancelled);
    CHECK_FALSE(r.ok);
    // The last angle has no audio (no correlation step): the cancel is still honoured.
    r = syncByAudio({&a, &d}, opt, [](double p) { return p < 0.94; });
    CHECK(r.cancelled);
    CHECK_FALSE(r.ok);
    // Never cancelled: ok.
    r = syncByAudio({&a, &b, &d}, opt, [](double) { return true; });
    CHECK(r.ok);
}

// ---- multicam rendering and mixing ----------------------------------------------------------------

namespace {

struct McMedia {
    Project proj;
    Sequence seq;
    Asset a, b, c;
    ObjectId clip = 0;
    McMedia() {
        // A and B: video (different colour seeds) with the same sound, B 0.5 s earlier;
        // C: audio only, different sound.
        a = importAsset(proj, gen("mc-a.mp4", pattern(1, 150, 7, 0)));
        b = importAsset(proj, gen("mc-b.mp4", pattern(4, 150, 7, 24000)));
        TestPattern cp = pattern(9, 150, 11, 0);
        c = importAsset(proj, gen("mc-c.mp4", cp));
        // Exact offsets (the sync test covers estimating them): A at 15 frames, B and C at 0.
        Multicam m = buildMulticam(proj, {a.id, b.id, c.id}, {F(15), 0, 0}, "Show", proj.nextId);
        m.angles[2].hasVideo = false;  // C is used for its sound only
        seq.id = proj.allocateId();
        seq.format = {320, 180, kRate};
        seq.masterLimiter = false;
        Timeline t = tl();
        REQUIRE(t.createMulticam(m, 0, &clip));
    }
    Timeline tl() {
        return Timeline(seq, proj.nextId, [this](const Clip& x) { return MediaLimits{0, proj.findAsset(x.assetId)->info.duration}; },
                        &proj.compounds, &proj.multicams);
    }
    const Multicam& def() const { return proj.multicams.begin()->second; }
    ObjectId angle(size_t i) const { return def().angles[i].id; }
    ObjectId clipAt(int64_t frame) {
        for (const auto& pc : layoutSequence(seq))
            if (pc.clip->isMulticam() && pc.range.contains(F(frame))) return pc.clip->id;
        return 0;
    }
};

}  // namespace

TEST_CASE("multicam: the active angle renders at multicam time minus its sync offset; cuts switch the source") {
    McMedia m;
    FrameRenderer fr;
    auto at = [&](int64_t f) { return fr.render(m.proj, m.seq, F(f), 320, 180); };
    REQUIRE(m.seq.primary.size() == 1);
    CHECK(m.seq.primary[0].duration == F(165));  // A: 15 + 150 frames
    // Angle A (video): frame t shows A's frame t - 15, in A's colours.
    {
        auto img = at(40);
        CHECK(readFrameCode(*img) == 25);
        CHECK(colorDistance(*img, 1, 25) < colorDistance(*img, 4, 40));
    }
    // Before A starts recording nothing is drawn (black; a black frame reads as code 0).
    auto isBlack = [](const Image& img) {
        double rgb[3];
        meanColor(img, 0, 0, img.width, img.height, rgb);
        return rgb[0] + rgb[1] + rgb[2] < 3.0;
    };
    CHECK(isBlack(*at(5)));
    CHECK_FALSE(isBlack(*at(15)));
    // Cut to B at frame 60: B's frame 60 from there on, A before.
    {
        Timeline t = m.tl();
        REQUIRE(t.cutAndSwitchAngle(m.clip, F(60), m.angle(1)));
    }
    CHECK(readFrameCode(*at(59)) == 44);
    {
        auto img = at(60);
        CHECK(readFrameCode(*img) == 60);
        CHECK(colorDistance(*img, 4, 60) < colorDistance(*img, 1, 45));
    }
    CHECK(readFrameCode(*at(149)) == 149);
    CHECK(isBlack(*at(155)));  // B ended at 150
    // Switching the second clip back to A (video only): A's frames again, no new cut.
    {
        Timeline t = m.tl();
        REQUIRE(t.switchAngle(m.clipAt(100), m.angle(0), AngleSwitch::Video));
    }
    CHECK(m.seq.primary.size() == 2);
    CHECK(readFrameCode(*at(100)) == 85);
    // Export path == preview path: a fresh renderer (as an export uses) agrees.
    FrameRenderer fresh;
    CHECK(readFrameCode(*fresh.render(m.proj, m.seq, F(60), 320, 180)) == 45);
}

TEST_CASE("renderer: cutting between angles or parts of one file reuses (seeks) its decoders; layers still get their own") {
    {
        // Two 10 s angles cut A, B, A, B every 70 frames (more than the 2 s a decoder may
        // decode forward instead of seeking).
        Project p;
        const Asset a = importAsset(p, gen("reuse-cam-a.mp4", pattern(1, 300, 3, 0)));
        const Asset b = importAsset(p, gen("reuse-cam-b.mp4", pattern(4, 300, 3, 0)));
        Sequence s;
        s.id = p.allocateId();
        s.format = {320, 180, kRate};
        Timeline t(s, p.nextId, {}, &p.compounds, &p.multicams);
        ObjectId clip = 0;
        REQUIRE(t.createMulticam(buildMulticam(p, {a.id, b.id}, {0, 0}, "Cams", p.nextId), 0, &clip));
        const Multicam& def = p.multicams.begin()->second;
        for (int64_t f = 70, k = 1; f < 300; f += 70, ++k) {
            ObjectId under = 0;
            for (const auto& pc : layoutSequence(s))
                if (pc.range.contains(F(f))) under = pc.clip->id;
            REQUIRE(t.cutAndSwitchAngle(under, F(f), def.angles[size_t(k % 2)].id));
        }
        FrameRenderer fr;
        for (int64_t f = 0; f < 300; ++f) {
            ImagePtr img = fr.render(p, s, F(f), 320, 180);
            REQUIRE(img);
            CHECK(readFrameCode(*img) == f);  // both angles show their frame f
            if (f % 35 == 0) {
                FrameRenderer one;  // a fresh renderer (as an export or a seek uses) agrees exactly
                ImagePtr ref = one.render(p, s, F(f), 320, 180);
                REQUIRE(ref);
                CHECK(img->pixels == ref->pixels);
            }
        }
        // One decoder per angle file (it used to open another at each cut back, up to six).
        CHECK(fr.decoderCount() == 2);
        CHECK(fr.stats().decoderOpens == 2);
    }
    // Many cuts within one file (2 s clips from different places): one decoder.
    {
        Project p;
        const Asset a = importAsset(p, gen("reuse-long.mp4", pattern(2, 300, 3, 0)));
        Sequence s;
        s.id = p.allocateId();
        s.format = {320, 180, kRate};
        Timeline t(s, p.nextId);
        for (int64_t in : {200, 30, 150, 60, 240}) REQUIRE(t.append(t.makeMediaClip(a, F(in), F(20))));
        FrameRenderer r;
        for (int64_t f = 0; f < 100; ++f) {
            ImagePtr img = r.render(p, s, F(f), 320, 180);
            const int64_t clipIn[] = {200, 30, 150, 60, 240};
            REQUIRE(img);
            CHECK(readFrameCode(*img) == clipIn[f / 20] + f % 20);
        }
        CHECK(r.stats().decoderOpens == 1);
        // Two layers of the same file at different times keep one sequential decoder each.
        Clip top = t.makeMediaClip(a, F(100), F(60));
        top.settings.scale = 0.5;
        REQUIRE(t.connect(top, 0, 1));
        FrameRenderer layered;
        for (int64_t f = 0; f < 60; ++f) layered.render(p, s, F(f), 320, 180);
        CHECK(layered.decoderCount() >= 2);  // never one decoder seeking between the layers
    }
}

TEST_CASE("mixer: a pitch-preserved clip after another of the same file reuses its decoder with identical samples") {
    Project p;
    const Asset a = importAsset(p, gen("reuse-audio.mp4", pattern(3, 300, 5, 0)));
    Sequence s;
    s.id = p.allocateId();
    s.format = {320, 180, kRate};
    s.masterLimiter = false;
    Timeline t(s, p.nextId);
    Clip c1 = t.makeMediaClip(a, F(0), F(60)), c2 = t.makeMediaClip(a, F(120), F(90)), c3 = t.makeMediaClip(a, F(60), F(60));
    const ObjectId id1 = c1.id, id2 = c2.id, id3 = c3.id;
    REQUIRE(t.append(c1));
    REQUIRE(t.append(c2));
    REQUIRE(t.append(c3));
    REQUIRE(t.setSpeed(id1, {3, 2}));  // 40 frames
    REQUIRE(t.setSpeed(id2, {3, 2}));  // 60 frames from 40
    REQUIRE(t.setSpeed(id3, {3, 2}));  // 40 frames from 100
    REQUIRE(usesPitchPreservingRetime(s.primary[2]));
    const int64_t boundary = ticksToSamples(F(100), 48000), n = ticksToSamples(F(40), 48000);
    // Continuous playback through the cuts (1024-sample chunks): clip 3's stretcher takes the
    // decoder clip 1 used (clip 1 ended two calls before clip 3 starts).
    AudioMixer playing(48000, 2);
    std::vector<float> through(size_t(boundary + n) * 2), chunk(1024 * 2);
    for (int64_t pos = 0; pos < boundary + n; pos += 1024) {
        const int m = int(std::min<int64_t>(1024, boundary + n - pos));
        playing.mix(p, s, pos, m, chunk.data());
        std::copy(chunk.begin(), chunk.begin() + m * 2, through.begin() + pos * 2);
    }
    // A fresh mixer started at the cut (newly opened decoder), same chunking.
    AudioMixer fresh(48000, 2);
    std::vector<float> ref(size_t(n) * 2);
    for (int64_t pos = 0; pos < n; pos += 1024) {
        const int m = int(std::min<int64_t>(1024, n - pos));
        fresh.mix(p, s, boundary + pos, m, chunk.data());
        std::copy(chunk.begin(), chunk.begin() + m * 2, ref.begin() + pos * 2);
    }
    float peak = 0;
    bool same = true;
    for (int64_t i = 0; i < n * 2; ++i) {
        peak = std::max(peak, std::abs(ref[size_t(i)]));
        same = same && through[size_t(boundary * 2 + i)] == ref[size_t(i)];
    }
    CHECK(peak > 0.05f);
    CHECK(same);  // bit-identical
    CHECK(playing.stretchDecoderOpens() == 2);  // clips 1 and 2; clip 3 took clip 1's decoder
    CHECK(fresh.stretchDecoderOpens() == 1);
}

TEST_CASE("multicam: audio comes from the audio angle at multicam time minus its offset") {
    McMedia m;
    // Reference audio of each file at its own sample positions.
    auto decode = [](const Asset& a, int64_t start, int n) {
        AudioDecoder dec;
        REQUIRE(dec.open(a.path, 48000, 2));
        std::vector<float> out(size_t(n) * 2);
        dec.read(start, n, out.data());
        return out;
    };
    auto mix = [&](int64_t start, int n) {
        AudioMixer mixer(48000, 2);
        std::vector<float> out(size_t(n) * 2);
        mixer.mix(m.proj, m.seq, start, n, out.data());
        return out;
    };
    auto maxDiff = [](const std::vector<float>& x, const std::vector<float>& y) {
        float d = 0;
        for (size_t i = 0; i < x.size(); ++i) d = std::max(d, std::abs(x[i] - y[i]));
        return d;
    };
    auto peak = [](const std::vector<float>& x) {
        float p = 0;
        for (float v : x) p = std::max(p, std::abs(v));
        return p;
    };
    const int n = 9600;               // 0.2 s
    const int64_t t0 = 48000;         // multicam time 1.0 s
    // Audio angle A (offset 0.5 s): A's samples from 0.5 s.
    auto heard = mix(t0, n);
    CHECK(peak(heard) > 0.05f);
    CHECK(maxDiff(heard, decode(m.a, t0 - 24000, n)) < 1e-5f);
    // Audio only switch to C: C's sound (unrelated noise), the picture stays A.
    {
        Timeline t = m.tl();
        REQUIRE(t.switchAngle(m.clip, m.angle(2), AngleSwitch::Audio));
    }
    heard = mix(t0, n);
    CHECK(maxDiff(heard, decode(m.c, t0, n)) < 1e-5f);
    CHECK(maxDiff(heard, decode(m.a, t0 - 24000, n)) > 0.05f);
    CHECK(m.seq.primary[0].videoAngle == m.angle(0));
    // Before A's recording starts, A's audio is silent (multicam time 0.1 s).
    {
        Timeline t = m.tl();
        REQUIRE(t.switchAngle(m.clip, m.angle(0), AngleSwitch::Audio));
    }
    CHECK(peak(mix(4800, 4800)) == 0.0f);
}

TEST_CASE("multicam: a project with a multicam clip renders the same after save and load") {
    McMedia m;
    {
        Timeline t = m.tl();
        REQUIRE(t.cutAndSwitchAngle(m.clip, F(60), m.angle(1)));
    }
    m.proj.sequences.push_back(m.seq);
    const auto file = workDir() / "multicam.vela";
    REQUIRE(saveProject(m.proj, file));
    Project q;
    REQUIRE(loadProject(file, q));
    REQUIRE(q.multicams == m.proj.multicams);
    FrameRenderer fr;
    for (int64_t f : {20, 59, 60, 120})
        CHECK(readFrameCode(*fr.render(q, q.sequences[0], F(f), 320, 180)) == (f < 60 ? f - 15 : f));
}

// ---- speed ramps ---------------------------------------------------------------------------------

TEST_CASE("speed ramps: frame codes follow the integral of the speed (0-30 at 100 %, then 200 %)") {
    Project proj;
    TestPattern p = pattern(3, 150, 0, 0);
    p.syncEvery = 30;
    const Asset a = importAsset(proj, gen("ramp.mp4", p));
    Sequence seq;
    seq.id = proj.allocateId();
    seq.format = {320, 180, kRate};
    Timeline tl(seq, proj.nextId, [&](const Clip& c) { return MediaLimits{0, proj.findAsset(c.assetId)->info.duration}; });
    Clip c = tl.makeMediaClip(a, 0, F(90));
    const ObjectId id = c.id;
    REQUIRE(tl.append(c));
    REQUIRE(tl.addSpeedSegment(id, F(30)));
    REQUIRE(tl.setSegmentSpeed(id, 1, Rational(2, 1)));
    REQUIRE(tl.duration() == F(60));
    FrameRenderer fr;
    int correct = 0;
    for (int64_t k = 0; k < 60; ++k) {
        const int expect = int(k < 30 ? k : 30 + 2 * (k - 30));  // 0..29, 30, 32, ..., 88
        correct += readFrameCode(*fr.render(proj, seq, F(k), 320, 180)) == expect;
    }
    CHECK(correct == 60);
    // A hold segment in the middle shows one frame; the rest continues from it.
    REQUIRE(tl.addSpeedSegment(id, F(10)));
    REQUIRE(tl.setSegmentSpeed(id, 1, Rational(0, 1)));  // frames 10..29 hold media frame 10
    CHECK(readFrameCode(*fr.render(proj, seq, F(10), 320, 180)) == 10);
    CHECK(readFrameCode(*fr.render(proj, seq, F(29), 320, 180)) == 10);
    CHECK(readFrameCode(*fr.render(proj, seq, F(30), 320, 180)) == 10);  // 200 % from media 10
    CHECK(readFrameCode(*fr.render(proj, seq, F(31), 320, 180)) == 12);
}

TEST_CASE("speed ramps: audio follows the ramp sample-accurately; holds are silent") {
    Project proj;
    TestPattern p = pattern(3, 150, 0, 0);
    p.syncEvery = 30;  // bursts at media frames 0, 30, 60, 90, 120
    p.codec = VideoCodec::FFV1;
    p.audioCodec = AudioCodec::PCM16;
    const Asset a = importAsset(proj, gen("ramp-audio.mov", p));
    Sequence seq;
    seq.id = proj.allocateId();
    seq.format = {320, 180, kRate};
    seq.masterLimiter = false;
    Timeline tl(seq, proj.nextId, [&](const Clip& c) { return MediaLimits{0, proj.findAsset(c.assetId)->info.duration}; });
    Clip c = tl.makeMediaClip(a, 0, F(120));
    // Resampled ramp audio (Preserve Pitch off: pitch follows the speed). The pitch-preserving
    // default is covered in test_timestretch.cpp.
    c.preservePitch = false;
    const ObjectId id = c.id;
    REQUIRE(tl.append(c));
    REQUIRE(tl.addSpeedSegment(id, F(30)));
    REQUIRE(tl.setSegmentSpeed(id, 1, Rational(2, 1)));  // media 30..120 in timeline 30..75
    const int n = 48000 * 75 / 30;
    std::vector<float> out(size_t(n) * 2);
    AudioMixer mixer(48000, 2);
    for (int pos = 0; pos < n; pos += 1024) mixer.mix(proj, seq, pos, std::min(1024, n - pos), out.data() + size_t(pos) * 2);
    auto onset = [&](int from, int to) {
        for (int i = from; i < to; ++i)
            if (std::abs(out[size_t(i) * 2]) > 0.5f) return i;
        return -1;
    };
    // Bursts at media frames 30, 60, 90 play at timeline frames 30, 45, 60.
    CHECK(std::abs(onset(47000, 49000) - 48000) <= 2);
    CHECK(std::abs(onset(71000, 73000) - 72000) <= 2);
    CHECK(std::abs(onset(95000, 97000) - 96000) <= 2);
    // Burst length halves at 200 % (10 ms -> 5 ms of loud samples).
    int loud = 0;
    for (int i = 72000; i < 72000 + 960; ++i) loud += std::abs(out[size_t(i) * 2]) > 0.5f;
    CHECK(std::abs(loud - 240) <= 24);
    // Hold: the first 30 frames frozen on media frame 0 -> silence there.
    REQUIRE(tl.setSegmentSpeed(id, 0, Rational(0, 1)));
    AudioMixer m2(48000, 2);
    std::vector<float> held(size_t(48000) * 2);
    m2.mix(proj, seq, 0, 48000, held.data());
    float pk = 0;
    for (float v : held) pk = std::max(pk, std::abs(v));
    CHECK(pk == 0.0f);
}
