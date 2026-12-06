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
