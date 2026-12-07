// Magnetic timeline acceptance tests. Scenario and expected values come from
// docs/research/fcp-behavior.md §12 (T-numbers refer to that table).
#include "vela/core/Timeline.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>

using Catch::Approx;

using namespace vela;

namespace {

const FrameRate kRate{30, 1};
Ticks F(int64_t frames) { return kRate.frameToTicks(frames); }

struct Fixture {
    Project project;
    Sequence seq;
    Timeline tl;
    ObjectId A = 0, B = 0, C = 0, X = 0;
    ObjectId assetId = 0;

    Fixture() : tl(seq, project.nextId, [this](const Clip& c) { return limits(c); }, &project.compounds) {
        seq.format.frameRate = kRate;
        Asset a;
        a.id = project.allocateId();
        a.name = "media";
        a.info.hasVideo = true;
        a.info.duration = F(1000);
        assetId = a.id;
        project.assets[a.id] = a;
        // Each clip starts 60 frames into its media (handles >= 60 on both sides).
        A = add(100);
        B = add(50);
        C = add(80);
        // X: lane +1, anchored to B at project frame 120 (B-local +20).
        Clip x = tl.makeMediaClip(project.assets[assetId], F(200), F(30));
        X = x.id;
        REQUIRE(tl.connect(x, F(120), 1));
        REQUIRE(tl.validate().empty());
    }
    MediaLimits limits(const Clip& c) const {
        const Asset* a = project.findAsset(c.assetId);
        return {0, a ? a->info.duration : F(1000)};
    }
    ObjectId add(int64_t frames) {
        Clip c = tl.makeMediaClip(project.assets[assetId], F(60), F(frames));
        ObjectId id = c.id;
        REQUIRE(tl.append(c));
        return id;
    }
    // (position, duration) of a clip in frames.
    std::pair<int64_t, int64_t> at(ObjectId id) const {
        auto pc = tl.find(id);
        REQUIRE(pc.has_value());
        return {kRate.ticksToFrame(pc->range.start), kRate.ticksToFrame(pc->range.duration)};
    }
    int64_t pos(ObjectId id) const { return at(id).first; }
    int64_t totalFrames() const { return kRate.ticksToFrame(tl.duration()); }
    size_t primaryCount() const { return seq.primary.size(); }
    bool exists(ObjectId id) const { return tl.find(id).has_value(); }
    ObjectId parentOf(ObjectId id) const { return tl.find(id)->parentId; }
};

}  // namespace

TEST_CASE("fixture layout matches the spec scenario") {
    Fixture f;
    CHECK(f.at(f.A) == std::pair<int64_t, int64_t>{0, 100});
    CHECK(f.at(f.B) == std::pair<int64_t, int64_t>{100, 50});
    CHECK(f.at(f.C) == std::pair<int64_t, int64_t>{150, 80});
    CHECK(f.pos(f.X) == 120);
    CHECK(f.parentOf(f.X) == f.B);
    CHECK(f.tl.find(f.X)->lane == 1);
    CHECK(f.totalFrames() == 230);
}

TEST_CASE("T1 delete B ripples and removes connected clips") {
    Fixture f;
    REQUIRE(f.tl.remove({f.B}));
    CHECK(f.at(f.A) == std::pair<int64_t, int64_t>{0, 100});
    CHECK(f.at(f.C) == std::pair<int64_t, int64_t>{100, 80});
    CHECK_FALSE(f.exists(f.X));
    CHECK(f.totalFrames() == 180);
    CHECK(f.tl.validate().empty());
}

TEST_CASE("T2 replace with gap keeps timing and connected clips") {
    Fixture f;
    REQUIRE(f.tl.replaceWithGap({f.B}));
    CHECK(f.seq.primary[1].isGap());
    CHECK(f.at(f.C) == std::pair<int64_t, int64_t>{150, 80});
    CHECK(f.pos(f.X) == 120);
    CHECK(f.parentOf(f.X) == f.seq.primary[1].id);
    CHECK(f.totalFrames() == 230);
}

TEST_CASE("T3 delete keeping connected clips re-parents them") {
    Fixture f;
    REQUIRE(f.tl.removeKeepConnected(f.B));
    CHECK(f.at(f.C) == std::pair<int64_t, int64_t>{100, 80});
    CHECK(f.pos(f.X) == 120);
    CHECK(f.parentOf(f.X) == f.C);
}

TEST_CASE("T4 select-tool move reorders and carries connected clips") {
    Fixture f;
    REQUIRE(f.tl.movePrimary(f.C, 0));
    CHECK(f.at(f.C) == std::pair<int64_t, int64_t>{0, 80});
    CHECK(f.at(f.A) == std::pair<int64_t, int64_t>{80, 100});
    CHECK(f.at(f.B) == std::pair<int64_t, int64_t>{180, 50});
    CHECK(f.pos(f.X) == 200);
    CHECK(f.totalFrames() == 230);
}

TEST_CASE("T6 ripple trim end of A") {
    Fixture f;
    REQUIRE(f.tl.rippleTrimEnd(f.A, F(-10)));
    CHECK(f.at(f.A) == std::pair<int64_t, int64_t>{0, 90});
    CHECK(f.at(f.B) == std::pair<int64_t, int64_t>{90, 50});
    CHECK(f.at(f.C) == std::pair<int64_t, int64_t>{140, 80});
    CHECK(f.pos(f.X) == 110);
    CHECK(f.totalFrames() == 220);
}

TEST_CASE("T7 ripple trim start of B keeps X pinned to B's media") {
    Fixture f;
    REQUIRE(f.tl.rippleTrimStart(f.B, F(10)));
    CHECK(f.at(f.B) == std::pair<int64_t, int64_t>{100, 40});
    CHECK(f.pos(f.C) == 140);
    CHECK(f.pos(f.X) == 110);
}

TEST_CASE("T8 roll keeps duration and X position") {
    Fixture f;
    REQUIRE(f.tl.roll(f.A, F(10)));
    CHECK(f.at(f.A) == std::pair<int64_t, int64_t>{0, 110});
    CHECK(f.at(f.B) == std::pair<int64_t, int64_t>{110, 40});
    CHECK(f.at(f.C) == std::pair<int64_t, int64_t>{150, 80});
    CHECK(f.pos(f.X) == 120);
    CHECK(f.totalFrames() == 230);
}

TEST_CASE("T9 slip changes source only; X follows B's media") {
    Fixture f;
    Ticks before = f.seq.primary[1].start;
    REQUIRE(f.tl.slip(f.B, F(10)));
    CHECK(f.seq.primary[1].start == before + F(10));
    CHECK(f.at(f.B) == std::pair<int64_t, int64_t>{100, 50});
    CHECK(f.pos(f.X) == 110);
}

TEST_CASE("T10 slide moves B between its neighbours") {
    Fixture f;
    REQUIRE(f.tl.slide(f.B, F(10)));
    CHECK(f.at(f.A) == std::pair<int64_t, int64_t>{0, 110});
    CHECK(f.at(f.B) == std::pair<int64_t, int64_t>{110, 50});
    CHECK(f.at(f.C) == std::pair<int64_t, int64_t>{160, 70});
    CHECK(f.pos(f.X) == 130);
    CHECK(f.totalFrames() == 230);
}

TEST_CASE("T11 insert mid-clip splits; X stays with the first half") {
    Fixture f;
    Clip d = f.tl.makeMediaClip(f.project.assets[f.assetId], F(0), F(30));
    ObjectId D = d.id;
    REQUIRE(f.tl.insert(d, F(125)));
    REQUIRE(f.primaryCount() == 5);
    CHECK(f.at(f.seq.primary[1].id) == std::pair<int64_t, int64_t>{100, 25});
    CHECK(f.at(D) == std::pair<int64_t, int64_t>{125, 30});
    CHECK(f.at(f.seq.primary[3].id) == std::pair<int64_t, int64_t>{155, 25});
    CHECK(f.pos(f.C) == 180);
    CHECK(f.pos(f.X) == 120);
    CHECK(f.parentOf(f.X) == f.seq.primary[1].id);
    CHECK(f.tl.validate().empty());
}

TEST_CASE("T12 insert before X's anchor moves X with the second half") {
    Fixture f;
    Clip d = f.tl.makeMediaClip(f.project.assets[f.assetId], F(0), F(30));
    REQUIRE(f.tl.insert(d, F(110)));
    CHECK(f.at(f.seq.primary[1].id) == std::pair<int64_t, int64_t>{100, 10});
    CHECK(f.at(f.seq.primary[3].id) == std::pair<int64_t, int64_t>{140, 40});
    CHECK(f.pos(f.X) == 150);
    CHECK(f.parentOf(f.X) == f.seq.primary[3].id);
}

TEST_CASE("T13 overwrite does not ripple") {
    Fixture f;
    Clip d = f.tl.makeMediaClip(f.project.assets[f.assetId], F(0), F(30));
    ObjectId D = d.id;
    REQUIRE(f.tl.overwrite(d, F(140)));
    CHECK(f.at(f.B) == std::pair<int64_t, int64_t>{100, 40});
    CHECK(f.at(D) == std::pair<int64_t, int64_t>{140, 30});
    CHECK(f.at(f.seq.primary[3].id) == std::pair<int64_t, int64_t>{170, 60});
    CHECK(f.totalFrames() == 230);
    CHECK(f.pos(f.X) == 120);
}

TEST_CASE("T14 append ignores the playhead") {
    Fixture f;
    Clip d = f.tl.makeMediaClip(f.project.assets[f.assetId], F(0), F(30));
    ObjectId D = d.id;
    REQUIRE(f.tl.append(d));
    CHECK(f.pos(D) == 230);
}

TEST_CASE("T15/T16 connect anchors to the clip under the playhead and avoids lane collisions") {
    Fixture f;
    Clip d = f.tl.makeMediaClip(f.project.assets[f.assetId], F(0), F(20));
    ObjectId D = d.id;
    REQUIRE(f.tl.connect(d, F(10), 1));
    CHECK(f.parentOf(D) == f.A);
    CHECK(f.tl.find(D)->lane == 1);
    Clip e = f.tl.makeMediaClip(f.project.assets[f.assetId], F(0), F(20));
    ObjectId E = e.id;
    REQUIRE(f.tl.connect(e, F(125), 1));  // overlaps X (120..150) on lane 1
    CHECK(f.tl.find(E)->lane == 2);
    Clip g = f.tl.makeMediaClip(f.project.assets[f.assetId], F(0), F(20));
    ObjectId G = g.id;
    REQUIRE(f.tl.connect(g, F(125), -1));  // audio below
    CHECK(f.tl.find(G)->lane == -1);
}

TEST_CASE("T17 blade splits; X attached to the first half; join restores") {
    Fixture f;
    REQUIRE(f.tl.blade(F(125)));
    REQUIRE(f.primaryCount() == 4);
    CHECK(f.at(f.B) == std::pair<int64_t, int64_t>{100, 25});
    CHECK(f.at(f.seq.primary[2].id) == std::pair<int64_t, int64_t>{125, 25});
    CHECK(f.parentOf(f.X) == f.B);
    REQUIRE(f.tl.joinThroughEdit(f.B));
    CHECK(f.at(f.B) == std::pair<int64_t, int64_t>{100, 50});
    CHECK(f.primaryCount() == 3);
    CHECK(f.pos(f.X) == 120);
    CHECK_FALSE(f.tl.blade(F(100)));  // already an edit point
}

TEST_CASE("T20 range delete keeps the connected clip") {
    Fixture f;
    REQUIRE(f.tl.removeRange({F(110), F(20)}));
    CHECK(f.totalFrames() == 210);
    CHECK(f.pos(f.C) == 130);
    CHECK(f.exists(f.X));
    CHECK(f.pos(f.X) == 110);
    CHECK(f.tl.validate().empty());
}

TEST_CASE("range delete covering a whole clip deletes its connected clips (spec 1.5)") {
    Fixture f;
    REQUIRE(f.tl.removeRange({F(90), F(70)}));  // covers all of B (100..150)
    CHECK_FALSE(f.exists(f.X));
    CHECK(f.totalFrames() == 160);
    CHECK(f.tl.validate().empty());
}

TEST_CASE("clips made from media never extend past the media end") {
    Fixture f;
    Asset a;
    a.id = f.project.allocateId();
    a.info.duration = secondsToTicks(10.06);  // 301.8 frames at 30 fps
    Clip c = f.tl.makeMediaClip(a, 0, a.info.duration);
    CHECK(c.duration == F(301));
}

TEST_CASE("T22/T23 moving a connected clip re-anchors it") {
    Fixture f;
    REQUIRE(f.tl.moveConnected(f.X, F(123), 1));
    CHECK(f.pos(f.X) == 123);
    CHECK(f.parentOf(f.X) == f.B);
    REQUIRE(f.tl.moveConnected(f.X, F(160), 1));
    CHECK(f.pos(f.X) == 160);
    CHECK(f.parentOf(f.X) == f.C);
    // Re-anchored to C: rippling A now moves X too.
    REQUIRE(f.tl.rippleTrimEnd(f.A, F(-10)));
    CHECK(f.pos(f.X) == 150);
}

TEST_CASE("T24 insert gap ripples downstream") {
    Fixture f;
    REQUIRE(f.tl.insertGap(F(100), F(30)));
    CHECK(f.seq.primary[1].isGap());
    CHECK(f.pos(f.B) == 130);
    CHECK(f.pos(f.X) == 150);
}

TEST_CASE("Blade All cuts connected clips too") {
    Fixture f;
    REQUIRE(f.tl.bladeAll(F(130)));
    int xCount = 0;
    for (const auto& pc : f.tl.layout())
        if (pc.depth == 1) ++xCount;
    CHECK(xCount == 2);
    CHECK(f.tl.validate().empty());
}

TEST_CASE("Blade All also cuts clips inside connected storylines (B-017)") {
    Fixture f;
    Clip story;
    story.id = f.project.allocateId();
    story.kind = ClipKind::Storyline;
    story.spine.push_back(f.tl.makeMediaClip(f.project.assets[f.assetId], F(0), F(20)));
    story.spine.push_back(f.tl.makeMediaClip(f.project.assets[f.assetId], F(100), F(20)));
    story.duration = F(40);
    ObjectId sid = story.id;
    REQUIRE(f.tl.connect(story, F(20), 2));  // 20..60, lane 2
    REQUIRE(f.tl.bladeAll(F(30)));
    auto pc = f.tl.find(sid);
    REQUIRE(pc);
    CHECK(pc->clip->spine.size() == 3);
    CHECK(pc->range == TimeRange{F(20), F(40)});
    CHECK(f.tl.validate().empty());
}

TEST_CASE("T21 lift from storyline leaves a gap and keeps X with B") {
    Fixture f;
    REQUIRE(f.tl.liftFromStoryline({f.B}));
    CHECK(f.seq.primary[1].isGap());
    CHECK(f.totalFrames() == 230);  // no ripple
    auto b = f.tl.find(f.B);
    REQUIRE(b);
    CHECK(b->depth == 1);
    CHECK(b->range == TimeRange{F(100), F(50)});
    CHECK(f.pos(f.X) == 120);
    CHECK(f.parentOf(f.X) == f.B);
    CHECK(f.tl.validate().empty());
}

TEST_CASE("T27 create storyline from X and Y fills the hole with a gap; break apart restores") {
    Fixture f;
    Clip y = f.tl.makeMediaClip(f.project.assets[f.assetId], F(0), F(20));
    ObjectId Y = y.id;
    REQUIRE(f.tl.connect(y, F(170), 1));  // X 120..150, Y 170..190
    REQUIRE(f.tl.createStoryline({f.X, Y}));
    std::optional<PlacedClip> story;
    for (const auto& pc : f.tl.layout())
        if (pc.clip->isStoryline()) story = pc;
    REQUIRE(story);
    CHECK(story->range == TimeRange{F(120), F(70)});
    REQUIRE(story->clip->spine.size() == 3);
    CHECK(story->clip->spine[1].isGap());
    CHECK(f.pos(f.X) == 120);
    CHECK(f.pos(Y) == 170);
    // Trim inside the storyline ripples only the storyline (T28).
    REQUIRE(f.tl.rippleTrimEnd(f.X, F(-10)));
    CHECK(f.pos(Y) == 160);
    CHECK(f.totalFrames() == 230);
    REQUIRE(f.tl.breakApartStoryline(story->clip->id));
    CHECK(f.pos(f.X) == 120);
    CHECK(f.pos(Y) == 160);
    CHECK(f.tl.find(f.X)->depth == 1);
    CHECK(f.tl.validate().empty());
}

TEST_CASE("overwrite to primary replaces the storyline content under a connected clip") {
    Fixture f;
    REQUIRE(f.tl.overwriteToPrimary(f.X));  // X 120..150 over B
    CHECK(f.at(f.X) == std::pair<int64_t, int64_t>{120, 30});
    CHECK(f.tl.find(f.X)->depth == 0);
    CHECK(f.totalFrames() == 230);
    CHECK(f.tl.validate().empty());
}

TEST_CASE("detach audio creates an audio-only connected clip for split edits") {
    Fixture f;
    REQUIRE(f.tl.detachAudio(f.B));
    auto b = f.tl.find(f.B);
    CHECK_FALSE(b->clip->settings.audioEnabled);
    int audioClips = 0;
    for (const auto& pc : f.tl.layout())
        if (pc.lane < 0 && !pc.clip->settings.videoEnabled && pc.clip->settings.audioEnabled) {
            ++audioClips;
            CHECK(pc.range == TimeRange{F(100), F(50)});
            CHECK(pc.parentId == f.B);
        }
    CHECK(audioClips == 1);
    CHECK_FALSE(f.tl.detachAudio(f.B));  // nothing left to detach
}

TEST_CASE("retiming keeps the media range and ripples the timeline") {
    Fixture f;
    const Clip& b0 = *f.tl.find(f.B)->clip;
    TimeRange media = b0.mediaSpan();  // 60..110 frames
    REQUIRE(f.tl.setSpeed(f.B, Rational(1, 2)));  // 50 %: twice as long
    CHECK(f.at(f.B) == std::pair<int64_t, int64_t>{100, 100});
    CHECK(f.pos(f.C) == 200);
    const Clip& b1 = *f.tl.find(f.B)->clip;
    CHECK(b1.mediaSpan() == media);
    CHECK(b1.mediaTime(b1.start + F(20)) == media.start + F(10));
    REQUIRE(f.tl.setSpeed(f.B, Rational(2, 1)));  // 200 %
    CHECK(f.at(f.B).second == 25);
    REQUIRE(f.tl.setSpeed(f.B, Rational(-1, 1)));  // reverse at 100 %
    const Clip& b2 = *f.tl.find(f.B)->clip;
    CHECK(f.at(f.B).second == 50);
    CHECK(b2.mediaTime(b2.start) == media.end());
    CHECK(b2.mediaTime(b2.end()) == media.start);
    REQUIRE(f.tl.setSpeed(f.B, Rational(0, 1)));  // freeze frame keeps the duration
    const Clip& b3 = *f.tl.find(f.B)->clip;
    CHECK(b3.mediaTime(b3.start) == b3.mediaTime(b3.end()));
    CHECK(f.tl.validate().empty());
    // 20x keeps C's 80-frame media range in 4 timeline frames; beyond 2000 % is refused.
    REQUIRE(f.tl.setSpeed(f.B, Rational(1, 1)));
    REQUIRE(f.tl.setSpeed(f.C, Rational(20, 1)));
    CHECK(f.at(f.C).second == 4);
    CHECK_FALSE(f.tl.setSpeed(f.C, Rational(21, 1)));
    // Extending a sped-up clip consumes media 20x faster and hits the media end.
    CHECK_FALSE(f.tl.rippleTrimEnd(f.C, F(50)));
}

TEST_CASE("transitions need handles on both sides") {
    Fixture f;
    REQUIRE(f.tl.setTransition(f.A, F(30)));  // A and B have 60-frame handles
    CHECK(f.tl.find(f.A)->clip->transitionOut == F(30));
    CHECK(f.totalFrames() == 230);  // positions unchanged (T18)
    CHECK_FALSE(f.tl.setTransition(f.C, F(30)));  // nothing after C
    Clip d = f.tl.makeMediaClip(f.project.assets[f.assetId], F(0), F(40));  // no head handle
    REQUIRE(f.tl.append(d));
    CHECK_FALSE(f.tl.setTransition(f.C, F(30)));
    REQUIRE(f.tl.setTransition(f.A, 0));
    CHECK(f.tl.find(f.A)->clip->transitionOut == 0);
}

TEST_CASE("transitions are revalidated after neighbouring edits") {
    Fixture f;
    REQUIRE(f.tl.setTransition(f.A, F(40)));
    // Trimming A to 30 frames: the 40-frame transition no longer fits and is shortened.
    REQUIRE(f.tl.rippleTrimEnd(f.A, F(-70)));
    Ticks d = f.tl.find(f.A)->clip->transitionOut;
    CHECK(d > 0);
    CHECK(d <= F(30));
    // Deleting B makes A's transition go to C, which has handles: it stays valid.
    REQUIRE(f.tl.remove({f.B}));
    f.tl.finish();
    CHECK(f.tl.find(f.A)->clip->transitionOut == d);
    // Removing the clip after A removes the transition entirely.
    REQUIRE(f.tl.remove({f.C}));
    CHECK(f.tl.find(f.A)->clip->transitionOut == 0);
}

TEST_CASE("blade keeps fades on the outer edges; join restores them") {
    Fixture f;
    ClipSettings s = f.tl.find(f.B)->clip->settings;
    s.fadeIn = F(10);
    s.fadeOut = F(10);
    REQUIRE(f.tl.setClipSettings(f.B, s));
    REQUIRE(f.tl.blade(F(125)));
    const Clip& left = f.seq.primary[1];
    const Clip& right = f.seq.primary[2];
    CHECK(left.settings.fadeIn == F(10));
    CHECK(left.settings.fadeOut == 0);
    CHECK(right.settings.fadeIn == 0);
    CHECK(right.settings.fadeOut == F(10));
    REQUIRE(f.tl.joinThroughEdit(f.B));
    CHECK(f.seq.primary[1].settings.fadeIn == F(10));
    CHECK(f.seq.primary[1].settings.fadeOut == F(10));
}

TEST_CASE("editing a title keeps a caption-style name prefix") {
    Fixture f;
    Clip t = f.tl.makeTitle("Hello there", F(30));
    t.name = "Caption: Hello there";
    ObjectId id = t.id;
    REQUIRE(f.tl.connect(t, F(10), 1));
    TitleSettings s = f.tl.find(id)->clip->title;
    s.text = "Changed";
    REQUIRE(f.tl.setTitle(id, s));
    CHECK(f.tl.find(id)->clip->name == "Caption: Changed");
}

TEST_CASE("keyframes interpolate linearly, hold and ease") {
    std::vector<Keyframe> k{{F(0), 0.0, Interp::Linear}, {F(10), 1.0, Interp::Hold}, {F(20), 0.0, Interp::Ease}, {F(30), 1.0}};
    CHECK(evalKeyframes(k, -F(5), 9) == 0.0);
    CHECK(evalKeyframes(k, F(5), 9) == Approx(0.5));
    CHECK(evalKeyframes(k, F(15), 9) == 1.0);           // hold
    CHECK(evalKeyframes(k, F(25), 9) == Approx(0.5));   // smoothstep midpoint
    CHECK(evalKeyframes(k, F(22), 9) < 0.2);            // ease-in is slower than linear
    CHECK(evalKeyframes(k, F(99), 9) == 1.0);
    CHECK(evalKeyframes({}, F(5), 9) == 9.0);
}

TEST_CASE("titles are unbounded generator clips") {
    Fixture f;
    Clip t = f.tl.makeTitle("Hello", F(90));
    ObjectId T = t.id;
    REQUIRE(f.tl.connect(t, F(10), 1));
    REQUIRE(f.tl.rippleTrimEnd(T, F(500)));  // generators have no media limit
    TitleSettings s;
    s.text = "Changed";
    REQUIRE(f.tl.setTitle(T, s));
    CHECK(f.tl.find(T)->clip->title.text == "Changed");
    CHECK(f.tl.validate().empty());
}

TEST_CASE("Blade tool on a connected clip splits it in place") {
    Fixture f;
    REQUIRE(f.tl.bladeClip(f.X, F(130)));
    int pieces = 0;
    for (const auto& pc : f.tl.layout())
        if (pc.depth == 1) {
            ++pieces;
            CHECK(pc.parentId == f.B);
            CHECK(pc.lane == 1);
        }
    CHECK(pieces == 2);
    CHECK(f.at(f.X) == std::pair<int64_t, int64_t>{120, 10});
    CHECK_FALSE(f.tl.bladeClip(f.X, F(120)));  // on its edge
    CHECK(f.tl.validate().empty());
}

TEST_CASE("Trims respect media limits and minimum duration") {
    Fixture f;
    CHECK_FALSE(f.tl.rippleTrimStart(f.B, F(-61)));  // only 60 frames of handle
    CHECK(f.tl.rippleTrimStart(f.B, F(-60)));
    CHECK_FALSE(f.tl.rippleTrimEnd(f.A, F(-100)));    // would be zero length
    CHECK_FALSE(f.tl.slip(f.B, F(-200)));
    CHECK(f.tl.validate().empty());
}

TEST_CASE("Deleting the last clip leaves no trailing gap") {
    Fixture f;
    REQUIRE(f.tl.replaceWithGap({f.C}));
    CHECK(f.primaryCount() == 2);  // empty trailing gap removed
    CHECK(f.totalFrames() == 150);
}

TEST_CASE("T29 undo/redo restores exact state including anchors and lanes") {
    Fixture f;
    EditHistory h;
    Sequence original = f.seq;
    h.push(f.seq, "Insert");
    Clip d = f.tl.makeMediaClip(f.project.assets[f.assetId], F(0), F(30));
    REQUIRE(f.tl.insert(d, F(110)));
    h.push(f.seq, "Delete");
    REQUIRE(f.tl.remove({f.A}));
    Sequence afterAll = f.seq;
    REQUIRE(h.undo(f.seq));
    REQUIRE(h.undo(f.seq));
    CHECK(f.seq == original);
    REQUIRE(h.redo(f.seq));
    REQUIRE(h.redo(f.seq));
    CHECK(f.seq == afterAll);
    CHECK_FALSE(h.canRedo());
}

TEST_CASE("Connecting into an empty timeline creates a gap") {
    Project p;
    Sequence s;
    Timeline tl(s, p.nextId);
    Clip c;
    c.id = p.allocateId();
    c.duration = F(30);
    REQUIRE(tl.connect(c, 0, 1));
    REQUIRE(s.primary.size() == 1);
    CHECK(s.primary[0].isGap());
    CHECK(tl.validate().empty());
}

TEST_CASE("29.97 fps edits stay frame-aligned over long timelines") {
    Project p;
    Sequence s;
    s.format.frameRate = FrameRate(30000, 1001);
    Timeline tl(s, p.nextId);
    Asset a;
    a.id = p.allocateId();
    a.info.duration = s.format.frameRate.frameToTicks(1'000'000);
    for (int i = 0; i < 500; ++i) REQUIRE(tl.append(tl.makeMediaClip(a, 0, s.format.frameRate.frameToTicks(37))));
    Ticks d = tl.duration();
    CHECK(d == s.format.frameRate.frameToTicks(500 * 37));
    REQUIRE(tl.blade(s.format.frameRate.frameToTicks(12345)));
    for (Ticks e : tl.editPoints()) CHECK(s.format.frameRate.floorToFrame(e) == e);
}

// ---- Compound clips (fcp-behavior.md §3.2) ---------------------------------------------

namespace {

const Clip* clipIn(const Sequence& s, ObjectId id) {
    for (const auto& pc : layoutSequence(s))
        if (pc.clip->id == id) return pc.clip;
    return nullptr;
}

// Timeline editing a compound definition of the fixture's project.
Timeline innerTimeline(Fixture& f, ObjectId compoundId) {
    return Timeline(f.project.compounds.at(compoundId), f.project.nextId, [&f](const Clip& c) { return f.limits(c); },
                    &f.project.compounds);
}

}  // namespace

TEST_CASE("compound: New Compound Clip from a contiguous range keeps positions; contents go inside") {
    Fixture f;
    ObjectId cc = 0;
    REQUIRE(f.tl.createCompound({f.B, f.C}, "BC", &cc));
    REQUIRE(f.primaryCount() == 2);
    CHECK(f.tl.validate().empty());
    CHECK(f.at(cc) == std::pair<int64_t, int64_t>{100, 130});
    CHECK(f.totalFrames() == 230);
    const Clip* c = clipIn(f.seq, cc);
    REQUIRE(c);
    CHECK(c->isCompound());
    CHECK(c->start == 0);
    CHECK(c->name == "BC");
    REQUIRE(f.project.compounds.count(c->compoundId));
    const Sequence& def = f.project.compounds.at(c->compoundId);
    CHECK(def.id == c->compoundId);
    CHECK(def.format == f.seq.format);
    REQUIRE(def.primary.size() == 2);
    CHECK(def.primary[0].id == f.B);  // the clips moved inside unchanged
    CHECK(def.primary[1].id == f.C);
    // X (connected to B) went inside with B, at the same offset from the range start.
    CHECK_FALSE(f.exists(f.X));
    bool xInside = false;
    for (const auto& pc : layoutSequence(def))
        if (pc.clip->id == f.X) xInside = pc.range.start == F(20) && pc.lane == 1;
    CHECK(xInside);
    CHECK(compoundDuration(def) == F(130));
}

TEST_CASE("compound: a non-contiguous selection or an empty one is refused without changes") {
    Fixture f;
    const Sequence before = f.seq;
    CHECK_FALSE(f.tl.createCompound({f.A, f.C}));
    CHECK_FALSE(f.tl.createCompound({}));
    CHECK(f.seq == before);
    CHECK(f.project.compounds.empty());
    Timeline noProject(f.seq, f.project.nextId);
    CHECK_FALSE(noProject.createCompound({f.A}));
}

TEST_CASE("compound: Break Apart restores the clips at the same positions") {
    Fixture f;
    ObjectId cc = 0;
    REQUIRE(f.tl.createCompound({f.B, f.C}, "BC", &cc));
    const ObjectId def = clipIn(f.seq, cc)->compoundId;
    REQUIRE(f.tl.breakApart(cc));
    CHECK(f.tl.validate().empty());
    REQUIRE(f.primaryCount() == 3);
    CHECK(f.totalFrames() == 230);
    Ticks p = 0;
    const std::vector<std::pair<int64_t, int64_t>> want{{0, 100}, {100, 50}, {150, 80}};
    for (size_t i = 0; i < 3; ++i) {
        CHECK(std::pair<int64_t, int64_t>{kRate.ticksToFrame(p), kRate.ticksToFrame(f.seq.primary[i].duration)} == want[i]);
        CHECK(f.seq.primary[i].start == F(60));
        p += f.seq.primary[i].duration;
    }
    // X is back at 120 on lane 1 (a fresh copy: the definition is kept for other instances).
    int found = 0;
    for (const auto& pc : f.tl.layout())
        if (pc.depth == 1) {
            ++found;
            CHECK(pc.range == TimeRange{F(120), F(30)});
            CHECK(pc.lane == 1);
        }
    CHECK(found == 1);
    CHECK(f.project.compounds.count(def) == 1);
    CHECK_FALSE(f.tl.breakApart(f.A));  // neither storyline nor compound
}

TEST_CASE("compound: trims are limited by the contents; a trimmed compound breaks apart into the visible part") {
    Fixture f;
    ObjectId cc = 0;
    REQUIRE(f.tl.createCompound({f.A, f.B}, "AB", &cc));  // [0,150), X at compound time 120
    // Untrimmed: no handles on either side (media limits = the compound's duration).
    CHECK_FALSE(f.tl.rippleTrimStart(cc, -F(1)));
    CHECK_FALSE(f.tl.rippleTrimEnd(cc, F(1)));
    REQUIRE(f.tl.rippleTrimStart(cc, F(10)));
    REQUIRE(f.tl.rippleTrimEnd(cc, -F(20)));  // visible window: compound time [10, 130)
    CHECK(f.at(cc) == std::pair<int64_t, int64_t>{0, 120});
    REQUIRE(f.tl.rippleTrimEnd(cc, F(20)));   // handles exist now
    REQUIRE(f.tl.rippleTrimEnd(cc, -F(20)));
    CHECK(f.tl.slip(cc, F(5)));               // slipping uses the handles too
    CHECK(f.tl.slip(cc, -F(5)));
    CHECK_FALSE(f.tl.slip(cc, F(21)));
    CHECK(f.tl.validate().empty());

    REQUIRE(f.tl.breakApart(cc));
    CHECK(f.tl.validate().empty());
    REQUIRE(f.primaryCount() == 3);
    CHECK(f.totalFrames() == 200);
    // A shows from its local 70 (60 + 10) for 90 frames, B its first 30 frames, then C.
    CHECK(f.seq.primary[0].start == F(70));
    CHECK(f.seq.primary[0].duration == F(90));
    CHECK(f.seq.primary[1].start == F(60));
    CHECK(f.seq.primary[1].duration == F(30));
    CHECK(f.seq.primary[2].id == f.C);
    // X overlapped the window (compound 120..150): it stays at timeline 110 (120 - 10).
    int found = 0;
    for (const auto& pc : f.tl.layout())
        if (pc.depth == 1) {
            ++found;
            CHECK(pc.range == TimeRange{F(110), F(30)});
            CHECK(pc.lane == 1);
        }
    CHECK(found == 1);
}

TEST_CASE("compound: connected clips become a connected compound clip and break apart in place") {
    Fixture f;
    Clip y = f.tl.makeMediaClip(f.project.assets[f.assetId], F(300), F(20));
    const ObjectId Y = y.id;
    REQUIRE(f.tl.connect(y, F(160), 2));
    ObjectId cc = 0;
    REQUIRE(f.tl.createCompound({f.X, Y}, "XY", &cc));
    CHECK(f.tl.validate().empty());
    CHECK(f.primaryCount() == 3);
    auto pc = f.tl.find(cc);
    REQUIRE(pc);
    CHECK(pc->range == TimeRange{F(120), F(60)});  // from X's start to Y's end
    CHECK(pc->lane == 1);
    const Sequence& def = f.project.compounds.at(pc->clip->compoundId);
    REQUIRE(def.primary.size() == 1);
    CHECK(def.primary[0].isGap());
    CHECK(def.primary[0].anchored.size() == 2);

    REQUIRE(f.tl.breakApart(cc));
    CHECK(f.tl.validate().empty());
    std::vector<std::pair<TimeRange, int>> got;
    for (const auto& q : f.tl.layout())
        if (q.depth == 1) got.push_back({q.range, q.lane});
    std::sort(got.begin(), got.end(), [](const auto& a, const auto& b) { return a.first.start < b.first.start; });
    REQUIRE(got.size() == 2);
    CHECK(got[0] == std::pair<TimeRange, int>{TimeRange{F(120), F(30)}, 1});
    CHECK(got[1] == std::pair<TimeRange, int>{TimeRange{F(160), F(20)}, 2});
}

TEST_CASE("compound: a compound clip may not contain itself (directly or through another)") {
    Fixture f;
    ObjectId c1 = 0, c2 = 0;
    REQUIRE(f.tl.createCompound({f.B}, "One", &c1));
    REQUIRE(f.tl.createCompound({f.A}, "Two", &c2));
    const Clip inst1 = *clipIn(f.seq, c1);
    const Clip inst2 = *clipIn(f.seq, c2);
    const ObjectId d1 = inst1.compoundId, d2 = inst2.compoundId;
    {
        Timeline in1 = innerTimeline(f, d1);
        Clip again = inst1;
        again.id = f.project.allocateId();
        CHECK_FALSE(in1.append(again));
        CHECK_FALSE(in1.connect(again, 0, 1));
        CHECK_FALSE(in1.insert(again, 0));
        CHECK_FALSE(in1.overwrite(again, 0));
    }
    // Two may contain One...
    {
        Timeline in2 = innerTimeline(f, d2);
        Clip one = inst1;
        one.id = f.project.allocateId();
        REQUIRE(in2.append(one));
    }
    CHECK(compoundContains(f.project.compounds, d2, d1));
    CHECK_FALSE(compoundContains(f.project.compounds, d1, d2));
    // ...but then One may not contain Two (it would contain itself through Two).
    {
        Timeline in1 = innerTimeline(f, d1);
        Clip two = inst2;
        two.id = f.project.allocateId();
        CHECK_FALSE(in1.append(two));
        const Clip* wrapped = nullptr;
        Clip holder = f.tl.makeGap(F(10));
        Clip nested = inst2;
        nested.lane = 1;
        holder.anchored.push_back(nested);  // also found when nested in a clip's children
        wrapped = &holder;
        CHECK_FALSE(in1.append(*wrapped));
    }
    // The top-level sequence can hold anything.
    Clip again = inst1;
    again.id = f.project.allocateId();
    CHECK(f.tl.append(again));
}

TEST_CASE("compound: instances share the definition; Reference New Parent Clip makes one independent") {
    Fixture f;
    ObjectId cc = 0;
    REQUIRE(f.tl.createCompound({f.B, f.C}, "BC", &cc));
    REQUIRE(f.tl.duplicateAfter(cc));
    REQUIRE(f.primaryCount() == 3);
    const ObjectId second = f.seq.primary[2].id;
    const ObjectId def = f.seq.primary[1].compoundId;
    CHECK(f.seq.primary[2].compoundId == def);  // a duplicate is another instance
    REQUIRE(f.tl.referenceNewParentClip(second));
    const ObjectId def2 = clipIn(f.seq, second)->compoundId;
    CHECK(def2 != def);
    REQUIRE(f.project.compounds.count(def2));
    const Sequence& a = f.project.compounds.at(def);
    const Sequence& b = f.project.compounds.at(def2);
    REQUIRE(a.primary.size() == b.primary.size());
    for (size_t i = 0; i < a.primary.size(); ++i) {
        CHECK(a.primary[i].duration == b.primary[i].duration);
        CHECK(a.primary[i].id != b.primary[i].id);  // fresh ids in the copy
    }
    // Editing the original definition leaves the copy alone.
    Timeline in = innerTimeline(f, def);
    REQUIRE(in.blade(F(10)));
    CHECK(f.project.compounds.at(def).primary.size() == 3);
    CHECK(f.project.compounds.at(def2).primary.size() == 2);
    CHECK_FALSE(f.tl.referenceNewParentClip(f.A));
}

TEST_CASE("compound: instances follow their contents' length; undo restores") {
    Fixture f;
    ObjectId cc = 0;
    EditHistory h;
    Sequence before = f.seq;
    REQUIRE(f.tl.createCompound({f.B, f.C}, "BC", &cc));
    h.push(before, "New Compound Clip");
    const ObjectId def = clipIn(f.seq, cc)->compoundId;
    std::map<ObjectId, Ticks> known;
    Project& p = f.project;
    p.sequences.push_back(f.seq);  // the instance lives in a project sequence for syncing
    CHECK_FALSE(syncCompoundInstances(p, known));  // first call records durations
    {
        Timeline in = innerTimeline(f, def);
        REQUIRE(in.remove({f.C}));  // contents shrink to 50 frames
    }
    CHECK(syncCompoundInstances(p, known));
    const Clip* inst = clipIn(p.sequences[0], cc);
    REQUIRE(inst);
    CHECK(inst->duration == F(50));
    CHECK(sequenceDuration(p.sequences[0]) == F(150));
    // Growing again: the instance follows because its end was at the contents' end.
    {
        Timeline in = innerTimeline(f, def);
        REQUIRE(in.append(in.makeMediaClip(p.assets[f.assetId], F(0), F(40))));
    }
    CHECK(syncCompoundInstances(p, known));
    CHECK(clipIn(p.sequences[0], cc)->duration == F(90));
    // Undo of the parent edit brings the original clips back.
    REQUIRE(h.undo(f.seq));
    CHECK(f.primaryCount() == 3);
    CHECK(f.seq.primary[1].id == f.B);
    // An unused definition is removed by pruning (e.g. after loading).
    p.sequences.clear();
    p.sequences.push_back(f.seq);
    pruneUnusedCompounds(p);
    CHECK(p.compounds.empty());
}

// ---- B-029: reverse retime -----------------------------------------------------------------

TEST_CASE("B-029: a reversed clip shows its media span's last frame first and its first frame last") {
    Fixture f;
    REQUIRE(f.tl.setSpeed(f.B, Rational(-1, 1)));  // media 60..110 reversed
    const Clip& b = *f.tl.find(f.B)->clip;
    CHECK(b.mediaSpan() == TimeRange{F(60), F(50)});  // the span is unchanged (frames 60..109)
    CHECK(b.displayTime(b.start, kRate) == F(109));
    CHECK(b.displayTime(b.start + F(1), kRate) == F(108));
    CHECK(b.displayTime(b.start + F(49), kRate) == F(60));
    for (int k = 0; k < 50; ++k) CHECK(b.displayTime(b.start + F(k), kRate) == F(109 - k));
    // Mid-frame local times (sub-frame scrubbing) stay inside the same frame.
    CHECK(b.displayTime(b.start + F(10) + 1000, kRate) == F(99));
    // -200 %: every other frame, mirrored (109, 107, ..., 61).
    REQUIRE(f.tl.setSpeed(f.B, Rational(-2, 1)));
    const Clip& b2 = *f.tl.find(f.B)->clip;
    CHECK(f.at(f.B).second == 25);
    CHECK(b2.displayTime(b2.start, kRate) == F(109));
    CHECK(b2.displayTime(b2.start + F(24), kRate) == F(61));
    // -50 %: each frame twice, the first frame shown is still the last of the span.
    REQUIRE(f.tl.setSpeed(f.B, Rational(-1, 2)));
    const Clip& b3 = *f.tl.find(f.B)->clip;
    CHECK(b3.displayTime(b3.start, kRate) == F(109));
    CHECK(b3.displayTime(b3.start + F(1), kRate) == F(109));
    CHECK(b3.displayTime(b3.start + F(2), kRate) == F(108));
    CHECK(b3.displayTime(b3.end() - F(1), kRate) == F(60));
    // Forward clips: the display time is the media time.
    REQUIRE(f.tl.setSpeed(f.B, Rational(1, 1)));
    const Clip& b4 = *f.tl.find(f.B)->clip;
    CHECK(b4.displayTime(b4.start + F(7), kRate) == F(67));
    CHECK(f.tl.validate().empty());
}

// ---- speed ramps ---------------------------------------------------------------------------

namespace {
int64_t mediaFrameAt(const Fixture& f, ObjectId id, int64_t localFrame) {
    const Clip& c = *f.tl.find(id)->clip;
    return kRate.ticksToFrame(c.mediaTime(c.start + F(localFrame)));
}
}  // namespace

TEST_CASE("speed ramps: media time is the integral of the segment speeds; changes ripple") {
    Fixture f;
    // B: 50 frames of media 60..110 at 100 %. Blade its speed 20 frames in.
    {
        const Clip& b = *f.tl.find(f.B)->clip;
        REQUIRE(f.tl.addSpeedSegment(f.B, b.start + F(20)));
    }
    REQUIRE(f.tl.find(f.B)->clip->speedRamp.size() == 2);
    CHECK(f.at(f.B).second == 50);  // same speed on both sides: nothing moves
    for (int k = 0; k < 50; ++k) CHECK(mediaFrameAt(f, f.B, k) == 60 + k);
    CHECK_FALSE(f.tl.addSpeedSegment(f.B, f.tl.find(f.B)->clip->start + F(20)));  // already a boundary
    // Second segment at 200 %: its 30 frames of media play in 15; the clip and C ripple.
    REQUIRE(f.tl.setSegmentSpeed(f.B, 1, Rational(2, 1)));
    CHECK(f.at(f.B).second == 35);
    CHECK(f.pos(f.C) == 135);
    for (int k = 0; k < 20; ++k) CHECK(mediaFrameAt(f, f.B, k) == 60 + k);
    for (int k = 20; k < 35; ++k) CHECK(mediaFrameAt(f, f.B, k) == 80 + 2 * (k - 20));
    CHECK(f.tl.find(f.B)->clip->mediaSpan() == TimeRange{F(60), F(50)});  // media kept
    CHECK(f.tl.validate().empty());
    // A hold segment keeps its length; the media after it continues from the held frame.
    {
        const Clip& b = *f.tl.find(f.B)->clip;
        REQUIRE(f.tl.addSpeedSegment(f.B, b.start + F(10)));
    }
    REQUIRE(f.tl.setSegmentSpeed(f.B, 1, Rational(0, 1)));
    CHECK(f.at(f.B).second == 35);
    for (int k = 10; k < 20; ++k) CHECK(mediaFrameAt(f, f.B, k) == 70);
    for (int k = 20; k < 35; ++k) CHECK(mediaFrameAt(f, f.B, k) == 70 + 2 * (k - 20));
    {
        const Clip& b = *f.tl.find(f.B)->clip;
        CHECK(b.speedAt(b.start + F(15)).num == 0);
        CHECK(b.speedAt(b.start + F(25)) == Rational(2, 1));
        auto segs = Timeline::speedSegments(b);
        REQUIRE(segs.size() == 3);
        CHECK(segs[0].end - segs[0].begin == F(10));
        CHECK(segs[2].end == b.end());
    }
    // Back to 100 %: the hold consumes media again (later media shifts forward, still fits).
    REQUIRE(f.tl.setSegmentSpeed(f.B, 1, Rational(1, 1)));
    for (int k = 0; k < 20; ++k) CHECK(mediaFrameAt(f, f.B, k) == 60 + k);
    for (int k = 20; k < 35; ++k) CHECK(mediaFrameAt(f, f.B, k) == 80 + 2 * (k - 20));
    // Reverse and out-of-range speeds are refused, the clip is unchanged.
    const Clip before = *f.tl.find(f.B)->clip;
    CHECK_FALSE(f.tl.setSegmentSpeed(f.B, 0, Rational(-1, 1)));
    CHECK_FALSE(f.tl.setSegmentSpeed(f.B, 0, Rational(21, 1)));
    CHECK_FALSE(f.tl.setSegmentSpeed(f.B, 7, Rational(1, 2)));
    CHECK(*f.tl.find(f.B)->clip == before);
    // Constant speed replaces the ramp and keeps the media range.
    REQUIRE(f.tl.setSpeed(f.B, Rational(1, 1)));
    CHECK(f.tl.find(f.B)->clip->speedRamp.empty());
    CHECK(f.at(f.B).second == 50);
    CHECK(mediaFrameAt(f, f.B, 0) == 60);
    CHECK(f.tl.validate().empty());
}

TEST_CASE("speed ramps: a segment that would run past the media end trims the clip end") {
    Fixture f;
    // D ends at the end of its media (900..1000 of a 1000-frame asset).
    Clip d = f.tl.makeMediaClip(f.project.assets[f.assetId], F(900), F(100));
    const ObjectId D = d.id;
    REQUIRE(f.tl.append(d));
    const Clip& c0 = *f.tl.find(D)->clip;
    REQUIRE(f.tl.addSpeedSegment(D, c0.start + F(50)));
    // First half held: 100 frames show media 900, 900, ..., 900..949.
    REQUIRE(f.tl.setSegmentSpeed(D, 0, Rational(0, 1)));
    CHECK(f.at(D).second == 100);
    CHECK(mediaFrameAt(f, D, 49) == 900);
    CHECK(mediaFrameAt(f, D, 50) == 900);
    // Hold -> 200 %: the first 50 frames now consume all 100 media frames; the second segment
    // has no media left, so the clip ends after the first one.
    REQUIRE(f.tl.setSegmentSpeed(D, 0, Rational(2, 1)));
    CHECK(f.at(D).second == 50);
    CHECK(f.tl.find(D)->clip->speedRamp.size() == 1);
    CHECK(f.tl.find(D)->clip->mediaSpan().end() == F(1000));
    CHECK(f.tl.validate().empty());
}

TEST_CASE("speed ramps: Speed Ramp to 0 % and 200 % step the speed, keep the media, whole frames") {
    Fixture f;
    REQUIRE(f.tl.speedRampTo(f.B, Rational(0, 1)));
    const Clip& b = *f.tl.find(f.B)->clip;
    REQUIRE(b.speedRamp.size() == 4);
    CHECK(b.speedRamp[0].speed == Rational(7, 8));
    CHECK(b.speedRamp[1].speed == Rational(5, 8));
    CHECK(b.speedRamp[2].speed == Rational(3, 8));
    CHECK(b.speedRamp[3].speed == Rational(1, 8));
    // 12.5 media frames per segment: 14 + 20 + 33 + 100 timeline frames (rounded).
    CHECK(f.at(f.B).second == 167);
    CHECK(f.pos(f.C) == 267);
    for (size_t i = 0; i < b.speedRamp.size(); ++i)
        CHECK((b.speedRamp[i].begin - b.start) % kRate.frameDuration() == 0);
    CHECK(b.mediaSpan().start == F(60));
    CHECK(b.mediaSpan().end() <= F(110));
    CHECK(b.mediaSpan().end() > F(109));
    CHECK(f.tl.validate().empty());
    // To 200 %: 9/8 .. 15/8; the rounded lengths would overrun the media by a fraction of a
    // frame, so the end is trimmed back one frame to stay inside it.
    REQUIRE(f.tl.speedRampTo(f.B, Rational(2, 1)));
    const Clip& b2 = *f.tl.find(f.B)->clip;
    CHECK(b2.speedRamp[0].speed == Rational(9, 8));
    CHECK(b2.speedRamp[3].speed == Rational(15, 8));
    CHECK(f.at(f.B).second == 34);
    CHECK(b2.mediaSpan().end() <= F(110));
    CHECK(f.tl.validate().empty());
    // Reverse clips cannot be ramped.
    REQUIRE(f.tl.setSpeed(f.C, Rational(-1, 1)));
    CHECK_FALSE(f.tl.speedRampTo(f.C, Rational(0, 1)));
    CHECK_FALSE(f.tl.addSpeedSegment(f.C, f.tl.find(f.C)->clip->start + F(10)));
}

TEST_CASE("speed ramps: trimming, blading and joining keep the picture; undo restores") {
    Fixture f;
    EditHistory h;
    h.push(f.seq, "ramp");
    {
        const Clip& b = *f.tl.find(f.B)->clip;
        REQUIRE(f.tl.addSpeedSegment(f.B, b.start + F(20)));
    }
    REQUIRE(f.tl.setSegmentSpeed(f.B, 1, Rational(2, 1)));  // 20 frames at 1x, 15 at 2x
    // Trim 5 frames off the start: the remaining frames show the same media.
    REQUIRE(f.tl.rippleTrimStart(f.B, F(5)));
    CHECK(mediaFrameAt(f, f.B, 0) == 65);
    CHECK(mediaFrameAt(f, f.B, 15) == 80);
    CHECK(mediaFrameAt(f, f.B, 16) == 82);
    // Editing a segment after the trim drops the hidden part of the ramp (picture unchanged).
    REQUIRE(f.tl.setSegmentSpeed(f.B, 0, Rational(1, 1)));
    CHECK(f.tl.find(f.B)->clip->speedRamp.front().begin == f.tl.find(f.B)->clip->start);
    CHECK(mediaFrameAt(f, f.B, 0) == 65);
    CHECK(mediaFrameAt(f, f.B, 16) == 82);
    // Blade through the ramp and join again.
    const Ticks cut = f.tl.find(f.B)->range.start + F(10);
    REQUIRE(f.tl.blade(cut));
    const ObjectId left = f.B;
    CHECK(mediaFrameAt(f, f.seq.primary[2].id, 0) == 75);
    REQUIRE(f.tl.joinThroughEdit(left));
    CHECK(f.at(f.B).second == 30);
    CHECK(f.tl.validate().empty());
    REQUIRE(h.undo(f.seq));
    CHECK(f.tl.find(f.B)->clip->speedRamp.empty());
    CHECK(f.at(f.B).second == 50);
}

// ---- multicam --------------------------------------------------------------------------------

namespace {

struct McFixture {
    Project project;
    Sequence seq;
    Timeline tl;
    ObjectId A = 0, B = 0, C = 0;  // assets: A video+audio 300 f, B video+audio 200 f, C audio only 400 f
    McFixture() : tl(seq, project.nextId, [this](const Clip& c) { return limits(c); }, &project.compounds, &project.multicams) {
        seq.id = project.allocateId();
        seq.format.frameRate = kRate;
        A = asset("A", true, true, 300);
        B = asset("B", true, true, 200);
        C = asset("C", false, true, 400);
    }
    ObjectId asset(const std::string& name, bool video, bool audio, int64_t frames) {
        Asset a;
        a.id = project.allocateId();
        a.name = name;
        a.info.hasVideo = video;
        a.info.hasAudio = audio;
        a.info.duration = F(frames);
        a.info.width = 640;
        a.info.height = 360;
        project.assets[a.id] = a;
        return a.id;
    }
    MediaLimits limits(const Clip& c) const {
        const Asset* a = project.findAsset(c.assetId);
        return {0, a ? a->info.duration : 0};
    }
    // A multicam clip of A, B, C with the given sync offsets, appended; returns its clip id.
    ObjectId make(std::vector<Ticks> offsets) {
        Multicam def = buildMulticam(project, {A, B, C}, std::move(offsets), "MC", project.nextId);
        ObjectId id = 0;
        REQUIRE(tl.createMulticam(def, tl.duration(), &id));
        return id;
    }
    const Multicam& def() const { return project.multicams.begin()->second; }
    ObjectId angle(size_t i) const { return def().angles.at(i).id; }
    const Clip& clipAt(Ticks t) const {
        for (const auto& pc : tl.layout())
            if (pc.clip->isMulticam() && pc.range.contains(t)) return *pc.clip;
        FAIL("no multicam clip at " << t);
        return seq.primary.front();
    }
};

}  // namespace

TEST_CASE("multicam: sync offsets are normalised; the clip spans every angle") {
    McFixture m;
    const ObjectId id = m.make({F(10), F(0), F(-20)});
    const Multicam& d = m.def();
    REQUIRE(d.angles.size() == 3);
    CHECK(d.angles[0].offset == F(30));  // earliest angle (C) starts at multicam time 0
    CHECK(d.angles[1].offset == F(20));
    CHECK(d.angles[2].offset == F(0));
    CHECK(d.duration == F(400));          // C: 0 + 400 frames
    CHECK(d.angles[0].name == "A");
    CHECK_FALSE(d.angles[2].hasVideo);
    const Clip& c = *m.tl.find(id)->clip;
    CHECK(c.isMulticam());
    CHECK(c.duration == F(400));
    CHECK(c.videoAngle == m.angle(0));   // first angle with video
    CHECK(c.audioAngle == m.angle(0));   // first angle with audio
    // Media limits: the multicam duration.
    CHECK_FALSE(m.tl.rippleTrimEnd(id, F(1)));
    REQUIRE(m.tl.rippleTrimEnd(id, -F(100)));
    REQUIRE(m.tl.slip(id, F(50)));
    CHECK_FALSE(m.tl.slip(id, F(51)));
    CHECK(m.tl.validate().empty());
    // Without a project map the operation is refused.
    Sequence s2;
    Timeline bare(s2, m.project.nextId);
    CHECK_FALSE(bare.createMulticam(Multicam{}, 0));
}

TEST_CASE("multicam: cut and switch blades at the playhead; switch changes a whole clip; undo") {
    McFixture m;
    const ObjectId id = m.make({0, 0, 0});
    EditHistory h;
    h.push(m.seq, "before");
    const Sequence original = m.seq;
    // Cut to angle B at frame 100: [0,100) A, [100,400) B (video and audio).
    REQUIRE(m.tl.cutAndSwitchAngle(id, F(100), m.angle(1)));
    REQUIRE(m.seq.primary.size() == 2);
    CHECK(m.clipAt(F(99)).videoAngle == m.angle(0));
    CHECK(m.clipAt(F(100)).videoAngle == m.angle(1));
    CHECK(m.clipAt(F(100)).audioAngle == m.angle(1));
    CHECK(m.clipAt(F(100)).start == F(100));  // multicam time continues across the cut
    // The active angle again: refused, nothing changes (no blade).
    const Sequence s1 = m.seq;
    CHECK_FALSE(m.tl.cutAndSwitchAngle(m.clipAt(F(200)).id, F(200), m.angle(1)));
    CHECK(m.seq == s1);
    // C has no video: a video-only switch is refused; an audio-only cut works.
    CHECK_FALSE(m.tl.cutAndSwitchAngle(m.clipAt(F(250)).id, F(250), m.angle(2), AngleSwitch::Video));
    REQUIRE(m.tl.cutAndSwitchAngle(m.clipAt(F(250)).id, F(250), m.angle(2), AngleSwitch::Audio));
    CHECK(m.seq.primary.size() == 3);
    CHECK(m.clipAt(F(300)).videoAngle == m.angle(1));
    CHECK(m.clipAt(F(300)).audioAngle == m.angle(2));
    // Switch without a cut: the whole first clip's video.
    REQUIRE(m.tl.switchAngle(m.seq.primary[0].id, m.angle(1), AngleSwitch::Video));
    CHECK(m.seq.primary.size() == 3);
    CHECK(m.seq.primary[0].videoAngle == m.angle(1));
    CHECK(m.seq.primary[0].audioAngle == m.angle(0));
    // At a clip's first frame a cut only switches.
    REQUIRE(m.tl.cutAndSwitchAngle(m.seq.primary[1].id, F(100), m.angle(0)));
    CHECK(m.seq.primary.size() == 3);
    // Same angles on both sides of an edit: a through edit that joins.
    REQUIRE(m.tl.switchAngle(m.seq.primary[0].id, m.angle(0), AngleSwitch::Video));
    REQUIRE(m.tl.joinThroughEdit(m.seq.primary[0].id));
    CHECK(m.seq.primary.size() == 2);
    CHECK(m.seq.primary[0].duration == F(250));
    CHECK(m.tl.validate().empty());
    // Undo restores the single clip.
    REQUIRE(h.undo(m.seq));
    CHECK(m.seq == original);
}

TEST_CASE("B-034: cut and switch uses the frame containing the time, never the next one or the clip end") {
    McFixture m;
    const ObjectId id = m.make({0, 0, 0});  // 400 frames
    // 0.75 of the way into frame 100: the cut is at frame 100 (rounding gave 101).
    REQUIRE(m.tl.cutAndSwitchAngle(id, F(100) + F(1) * 3 / 4, m.angle(1)));
    CHECK(m.clipAt(F(99)).videoAngle == m.angle(0));
    CHECK(m.clipAt(F(100)).videoAngle == m.angle(1));
    // Inside the last frame (rounding reached the clip end and the cut failed).
    const ObjectId right = m.clipAt(F(399)).id;
    REQUIRE(m.tl.cutAndSwitchAngle(right, F(400) - 1, m.angle(0)));
    CHECK(m.clipAt(F(399)).videoAngle == m.angle(0));
    CHECK(m.clipAt(F(399)).duration == F(1));
    CHECK(m.tl.validate().empty());
}

TEST_CASE("multicam: unused definitions are pruned; nested in a compound they stay") {
    McFixture m;
    const ObjectId id = m.make({0, 0, 0});
    m.project.sequences.push_back(m.seq);
    pruneUnusedMulticams(m.project);
    CHECK(m.project.multicams.size() == 1);
    // The same clip inside a compound definition keeps it alive.
    Sequence def;
    def.id = m.project.allocateId();
    def.primary.push_back(*m.tl.find(id)->clip);
    m.project.compounds[def.id] = def;
    m.project.sequences.clear();
    pruneUnusedMulticams(m.project);
    CHECK(m.project.multicams.size() == 1);
    m.project.compounds.clear();
    pruneUnusedMulticams(m.project);
    CHECK(m.project.multicams.empty());
}

TEST_CASE("copy and paste: insert at the playhead, connected clips travel, new ids") {
    Fixture f;
    // B carries X: copying B copies X too (listed once); A alone.
    const auto copied = f.tl.copyClips({f.B, f.X, f.A});
    REQUIRE(copied.size() == 2);
    CHECK(copied[0].id == f.A);
    CHECK(copied[1].id == f.B);
    REQUIRE(copied[1].anchored.size() == 1);
    // Cmd+V at frame 230 (the end): A then B, ripple-inserted, with new ids.
    REQUIRE(f.tl.pasteInsert(copied, F(230)));
    CHECK(f.totalFrames() == 230 + 100 + 50);
    REQUIRE(f.primaryCount() == 5);
    const Clip& a2 = f.seq.primary[3];
    const Clip& b2 = f.seq.primary[4];
    CHECK(a2.id != f.A);
    CHECK(b2.id != f.B);
    CHECK(f.at(a2.id) == std::pair<int64_t, int64_t>{230, 100});
    CHECK(f.at(b2.id) == std::pair<int64_t, int64_t>{330, 50});
    REQUIRE(b2.anchored.size() == 1);
    CHECK(b2.anchored[0].id != f.X);
    CHECK(f.pos(b2.anchored[0].id) == 350);  // same place relative to its parent as X in B
    CHECK(f.tl.validate().empty());
    // Pasting mid-clip splits it (insert semantics) and ripples.
    REQUIRE(f.tl.pasteInsert(f.tl.copyClips({f.C}), F(160)));
    CHECK(f.totalFrames() == 380 + 80);
    CHECK(f.tl.validate().empty());
}

TEST_CASE("copy and paste: Option+V connects, keeping relative timing") {
    Fixture f;
    const auto copied = f.tl.copyClips({f.A, f.C});  // A at 0, C at 150
    REQUIRE(copied.size() == 2);
    const size_t before = f.primaryCount();
    REQUIRE(f.tl.pasteConnected(copied, F(10)));
    CHECK(f.primaryCount() == before);  // nothing inserted into the primary storyline
    CHECK(f.totalFrames() == 230);
    std::vector<std::pair<int64_t, int64_t>> connected;
    for (const auto& pc : layoutSequence(f.seq))
        if (pc.depth > 0 && pc.clip->id != f.X) connected.push_back({f.pos(pc.clip->id), f.at(pc.clip->id).second});
    std::sort(connected.begin(), connected.end());
    REQUIRE(connected.size() == 2);
    CHECK(connected[0] == std::pair<int64_t, int64_t>{10, 100});
    CHECK(connected[1] == std::pair<int64_t, int64_t>{160, 80});
    CHECK(f.tl.validate().empty());
    // Empty clipboards and gaps are refused / skipped.
    CHECK_FALSE(f.tl.pasteInsert({}, 0));
}
