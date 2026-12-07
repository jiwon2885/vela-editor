#include "vela/core/Timeline.h"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <set>

namespace vela {

namespace {

Ticks storylineDuration(const Clip& s) {
    Ticks d = 0;
    for (const auto& c : s.spine) d += c.duration;
    return d;
}

void refreshStorylines(std::vector<Clip>& items) {
    for (auto& c : items) {
        refreshStorylines(c.anchored);
        if (c.isStoryline()) {
            refreshStorylines(c.spine);
            c.duration = storylineDuration(c);
        }
    }
}

void reassignIds(Clip& c, ObjectId& next) {
    c.id = next++;
    for (auto& a : c.anchored) reassignIds(a, next);
    for (auto& s : c.spine) reassignIds(s, next);
}

}  // namespace

Timeline::Timeline(Sequence& seq, ObjectId& idCounter, LimitsFn limits, CompoundMap* compounds, MulticamMap* multicams)
    : seq_(seq), nextId_(idCounter), limits_(std::move(limits)), compounds_(compounds), multicams_(multicams) {}

// ---------------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------------

namespace {

void layoutChildren(const Clip& parent, Ticks parentAbs, int parentLane, int depth, std::vector<PlacedClip>& out) {
    for (const auto& a : parent.anchored) {
        Ticks abs = parentAbs + (a.offset - parent.start);
        int lane = parentLane + a.lane;
        out.push_back({&a, {abs, a.duration}, lane, parent.id, depth});
        if (a.isStoryline()) {
            Ticks p = abs;
            for (const auto& s : a.spine) {
                out.push_back({&s, {p, s.duration}, lane, a.id, depth + 1});
                layoutChildren(s, p, lane, depth + 2, out);
                p += s.duration;
            }
        }
        layoutChildren(a, abs, lane, depth + 1, out);
    }
}

}  // namespace

std::vector<PlacedClip> layoutSequence(const Sequence& seq) {
    std::vector<PlacedClip> out;
    out.reserve(seq.primary.size() * 2);
    Ticks p = 0;
    for (const auto& c : seq.primary) {
        out.push_back({&c, {p, c.duration}, 0, 0, 0});
        p += c.duration;
    }
    p = 0;
    for (const auto& c : seq.primary) {
        layoutChildren(c, p, 0, 1, out);
        p += c.duration;
    }
    return out;
}

Ticks sequenceDuration(const Sequence& seq) {
    Ticks d = 0;
    for (const auto& c : seq.primary) d += c.duration;
    // Connected clips may extend past the primary storyline.
    for (const auto& pc : layoutSequence(seq)) d = std::max(d, pc.range.end());
    return d;
}

Ticks Timeline::duration() const {
    Ticks d = 0;
    for (const auto& c : seq_.primary) d += c.duration;
    return d;
}

Ticks Timeline::positionOfPrimary(size_t index) const {
    Ticks p = 0;
    for (size_t i = 0; i < index && i < seq_.primary.size(); ++i) p += seq_.primary[i].duration;
    return p;
}

int Timeline::primaryIndexAt(Ticks t) const {
    Ticks p = 0;
    for (size_t i = 0; i < seq_.primary.size(); ++i) {
        Ticks d = seq_.primary[i].duration;
        if (t >= p && t < p + d) return int(i);
        p += d;
    }
    return -1;
}

std::vector<PlacedClip> Timeline::layout() const { return layoutSequence(seq_); }

std::optional<PlacedClip> Timeline::find(ObjectId id) const {
    for (const auto& pc : layout())
        if (pc.clip->id == id) return pc;
    return std::nullopt;
}

std::vector<Ticks> Timeline::editPoints() const {
    std::vector<Ticks> pts{0};
    Ticks p = 0;
    for (const auto& c : seq_.primary) {
        p += c.duration;
        pts.push_back(p);
    }
    return pts;
}

// ---------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------

std::optional<Timeline::Located> Timeline::locate(ObjectId id) {
    std::function<std::optional<Located>(std::vector<Clip>&, Clip*, bool)> search =
        [&](std::vector<Clip>& vec, Clip* parent, bool inSpine) -> std::optional<Located> {
        for (size_t i = 0; i < vec.size(); ++i) {
            if (vec[i].id == id) return Located{&vec, i, parent, inSpine};
            if (auto r = search(vec[i].anchored, &vec[i], false)) return r;
            if (auto r = search(vec[i].spine, &vec[i], true)) return r;
        }
        return std::nullopt;
    };
    return search(seq_.primary, nullptr, true);
}

Clip* Timeline::clipById(ObjectId id) {
    auto loc = locate(id);
    return loc ? &(*loc->container)[loc->index] : nullptr;
}

MediaLimits Timeline::limitsOf(const Clip& c) const {
    if (c.isCompound() && compounds_) {
        // A compound's "media" is its contents: local time 0 .. the contents' extent.
        auto it = compounds_->find(c.compoundId);
        if (it != compounds_->end()) return {0, compoundDuration(it->second)};
    }
    if (c.isMulticam() && multicams_) {
        // Multicam time: 0 .. the extent of all angles.
        auto it = multicams_->find(c.multicamId);
        if (it != multicams_->end()) return {0, it->second.duration};
    }
    if ((c.kind != ClipKind::Media && !c.isCompound() && !c.isMulticam()) || !limits_) return {};
    return limits_(c);
}

void Timeline::normalizePrimary() {
    std::function<void(std::vector<Clip>&)> dropEmpty = [&](std::vector<Clip>& v) {
        for (auto& c : v) {
            dropEmpty(c.anchored);
            dropEmpty(c.spine);
        }
        v.erase(std::remove_if(v.begin(), v.end(),
                               [](const Clip& c) {
                                   return c.duration <= 0 && !(c.isStoryline() && !c.spine.empty());
                               }),
                v.end());
    };
    // Remove empty storylines first (their duration is recomputed below).
    refreshStorylines(seq_.primary);
    dropEmpty(seq_.primary);
    // Trailing gaps that carry nothing are meaningless: drop them.
    while (!seq_.primary.empty() && seq_.primary.back().isGap() && seq_.primary.back().anchored.empty())
        seq_.primary.pop_back();
    sanitizeTransitions(seq_.primary);
}

// Keeps every transition valid after edits: it must have a following clip, fit inside
// both clips, not overlap the previous transition, and have media handles. Invalid ones
// are shortened to the longest frame-multiple that fits (or removed).
void Timeline::sanitizeTransitions(std::vector<Clip>& v) {
    const FrameRate& rate = seq_.format.frameRate;
    for (size_t i = 0; i < v.size(); ++i) {
        sanitizeTransitions(v[i].anchored);
        if (v[i].isStoryline()) sanitizeTransitions(v[i].spine);
        Clip& l = v[i];
        if (l.transitionOut <= 0) continue;
        if (i + 1 >= v.size()) {
            l.transitionOut = 0;
            continue;
        }
        const Clip& r = v[i + 1];
        const Ticks prevTail = i > 0 ? v[i - 1].transitionOut - v[i - 1].transitionOut / 2 : 0;  // eats l's head
        auto fits = [&](Ticks d) {
            if (d > std::min(l.duration - prevTail, r.duration)) return false;
            Clip pl = l, pr = r;
            pl.duration += d / 2;
            pr.start -= d - d / 2;
            pr.duration += d - d / 2;
            return fitsMedia(pl) && fitsMedia(pr);
        };
        if (fits(l.transitionOut)) continue;
        int64_t lo = 0, hi = rate.ticksToFrame(l.transitionOut);  // largest fitting frame count
        while (lo < hi) {
            int64_t mid = (lo + hi + 1) / 2;
            if (fits(rate.frameToTicks(mid))) lo = mid;
            else hi = mid - 1;
        }
        l.transitionOut = lo >= 2 ? rate.frameToTicks(lo) : 0;
    }
}

std::pair<Clip, Clip> Timeline::splitClip(const Clip& c, Ticks localT) {
    Clip left = c, right = c;
    left.anchored.clear();
    right.anchored.clear();
    right.id = nextId_++;
    left.duration = localT - c.start;
    left.transitionOut = 0;  // the outgoing transition stays on the last piece
    left.settings.fadeOut = 0;  // fades belong to the clip's outer edges only
    right.settings.fadeIn = 0;
    right.start = localT;
    right.duration = c.end() - localT;
    for (const auto& a : c.anchored) {
        // A connected clip follows the half that contains its anchor (connection point).
        if (a.offset < localT)
            left.anchored.push_back(a);
        else
            right.anchored.push_back(a);
    }
    return {left, right};
}

int Timeline::splitPrimaryAt(Ticks t) {
    int idx = primaryIndexAt(t);
    if (idx < 0) return -1;
    Ticks pos = positionOfPrimary(size_t(idx));
    if (t == pos) return idx;  // already an edit point
    const Clip& c = seq_.primary[size_t(idx)];
    auto [l, r] = splitClip(c, c.start + (t - pos));
    seq_.primary[size_t(idx)] = std::move(l);
    seq_.primary.insert(seq_.primary.begin() + idx + 1, std::move(r));
    return idx + 1;
}

void Timeline::collectAbsolute(const Clip& c, Ticks absStart, std::vector<std::pair<Clip, Ticks>>& out) const {
    for (const auto& a : c.anchored) out.emplace_back(a, absStart + (a.offset - c.start));
}

int Timeline::freeLane(Ticks absStart, Ticks dur, int desiredLane, ObjectId ignoreId) const {
    int dir = desiredLane >= 0 ? 1 : -1;
    int lane = desiredLane == 0 ? 1 : desiredLane;
    TimeRange r{absStart, dur};
    auto placed = layout();
    for (int guard = 0; guard < 1000; ++guard, lane += dir) {
        bool busy = false;
        for (const auto& pc : placed) {
            if (pc.depth == 0 || pc.clip->id == ignoreId || pc.lane != lane) continue;
            if (pc.parentId == ignoreId) continue;
            if (pc.range.overlaps(r)) {
                busy = true;
                break;
            }
        }
        if (!busy) return lane;
    }
    return lane;
}

void Timeline::attachAt(Clip child, Ticks t, bool avoidCollisions) {
    if (seq_.primary.empty()) seq_.primary.push_back(makeGap(std::max(child.duration, frameDuration())));
    int idx = primaryIndexAt(t);
    if (idx < 0) idx = t < 0 ? 0 : int(seq_.primary.size()) - 1;
    Ticks pos = positionOfPrimary(size_t(idx));
    Clip& parent = seq_.primary[size_t(idx)];
    if (child.lane == 0) child.lane = 1;
    if (avoidCollisions) child.lane = freeLane(t, child.duration, child.lane, child.id);
    child.offset = parent.start + (t - pos);
    parent.anchored.push_back(std::move(child));
}

// ---------------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------------

Clip Timeline::makeMediaClip(const Asset& asset, Ticks sourceIn, Ticks dur) {
    Clip c;
    c.id = nextId_++;
    c.kind = ClipKind::Media;
    c.assetId = asset.id;
    c.name = asset.name;
    c.start = sourceIn;
    // Round down: a clip must never extend past the end of its media.
    c.duration = std::max(frameDuration(), seq_.format.frameRate.floorToFrame(dur));
    return c;
}

Clip Timeline::makeGap(Ticks dur) {
    Clip c;
    c.id = nextId_++;
    c.kind = ClipKind::Gap;
    c.name = "Gap";
    c.duration = dur;
    return c;
}

// ---------------------------------------------------------------------------------
// Source-to-timeline edits
// ---------------------------------------------------------------------------------

EditResult Timeline::checkNesting(const Clip& c) const {
    // Only a compound definition can be made to contain itself; a top-level sequence's id
    // is never a definition key.
    if (!compounds_ || !compounds_->count(seq_.id)) return {};
    if (clipContainsCompound(*compounds_, c, seq_.id)) return EditResult::fail("A compound clip cannot contain itself");
    return {};
}

EditResult Timeline::append(Clip clip) {
    if (clip.duration <= 0) return EditResult::fail("Clip has no duration");
    if (auto r = checkNesting(clip); !r) return r;
    clip.lane = 0;
    clip.offset = 0;
    seq_.primary.push_back(std::move(clip));
    return {};
}

EditResult Timeline::insert(Clip clip, Ticks at) {
    if (clip.duration <= 0) return EditResult::fail("Clip has no duration");
    if (auto r = checkNesting(clip); !r) return r;
    at = seq_.format.frameRate.roundToFrame(at);
    Ticks total = duration();
    clip.lane = 0;
    clip.offset = 0;
    if (at < 0) at = 0;
    if (at > total) {
        // Inserting beyond the end: fill with a gap first so the clip lands where asked.
        seq_.primary.push_back(makeGap(at - total));
        seq_.primary.push_back(std::move(clip));
        return {};
    }
    if (at == total) {
        seq_.primary.push_back(std::move(clip));
        return {};
    }
    int idx = splitPrimaryAt(at);
    seq_.primary.insert(seq_.primary.begin() + idx, std::move(clip));
    return {};
}

EditResult Timeline::overwrite(Clip clip, Ticks at) {
    if (clip.duration <= 0) return EditResult::fail("Clip has no duration");
    if (auto r = checkNesting(clip); !r) return r;
    at = std::max<Ticks>(0, seq_.format.frameRate.roundToFrame(at));
    clip.lane = 0;
    clip.offset = 0;
    Ticks total = duration();
    if (at >= total) {
        if (at > total) seq_.primary.push_back(makeGap(at - total));
        seq_.primary.push_back(std::move(clip));
        return {};
    }
    Ticks end = at + clip.duration;
    int first = splitPrimaryAt(at);
    if (end < duration()) splitPrimaryAt(end);
    // Remove items fully covered by [at, end); keep their connected clips at absolute time.
    std::vector<std::pair<Clip, Ticks>> orphans;
    size_t i = size_t(first);
    Ticks pos = positionOfPrimary(i);
    while (i < seq_.primary.size() && pos < end) {
        collectAbsolute(seq_.primary[i], pos, orphans);
        pos += seq_.primary[i].duration;
        seq_.primary.erase(seq_.primary.begin() + std::ptrdiff_t(i));
    }
    seq_.primary.insert(seq_.primary.begin() + first, std::move(clip));
    for (auto& [c, t] : orphans) attachAt(std::move(c), t, false);
    normalizePrimary();
    return {};
}

EditResult Timeline::connect(Clip clip, Ticks at, int lane) {
    if (clip.duration <= 0) return EditResult::fail("Clip has no duration");
    if (auto r = checkNesting(clip); !r) return r;
    at = seq_.format.frameRate.roundToFrame(at);
    clip.lane = lane == 0 ? 1 : lane;
    attachAt(std::move(clip), at, true);
    return {};
}

EditResult Timeline::insertGap(Ticks at, Ticks dur) {
    dur = seq_.format.frameRate.roundToFrame(dur);
    if (dur <= 0) return EditResult::fail("Gap duration must be positive");
    return insert(makeGap(dur), at);
}

// ---------------------------------------------------------------------------------
// Cutting / deleting
// ---------------------------------------------------------------------------------

EditResult Timeline::blade(Ticks at) {
    at = seq_.format.frameRate.roundToFrame(at);
    int idx = primaryIndexAt(at);
    if (idx < 0) return EditResult::fail("No clip at the blade position");
    if (positionOfPrimary(size_t(idx)) == at) return EditResult::fail("Already an edit point");
    splitPrimaryAt(at);
    return {};
}

EditResult Timeline::bladeAll(Ticks at) {
    at = seq_.format.frameRate.roundToFrame(at);
    bool any = false;
    // Cut every non-primary clip (connected clips and clips inside connected storylines)
    // that straddles at. Ids are collected first: edits invalidate layout pointers.
    std::vector<ObjectId> targets;
    for (const auto& pc : layout())
        if (pc.depth > 0 && !pc.clip->isStoryline() && pc.range.start < at && at < pc.range.end())
            targets.push_back(pc.clip->id);
    for (ObjectId id : targets) any = bladeClip(id, at).ok || any;
    // Then the primary storyline. Splitting a primary clip keeps each connected half on the
    // parent half that contains its anchor, so positions are unchanged.
    int idx = primaryIndexAt(at);
    if (idx >= 0 && positionOfPrimary(size_t(idx)) != at) {
        splitPrimaryAt(at);
        any = true;
    }
    if (!any) return EditResult::fail("Nothing to cut at this position");
    return {};
}

EditResult Timeline::bladeClip(ObjectId id, Ticks at) {
    at = seq_.format.frameRate.roundToFrame(at);
    auto placed = find(id);
    auto loc = locate(id);
    if (!placed || !loc) return EditResult::fail("Clip not found");
    if (!(placed->range.start < at && at < placed->range.end())) return EditResult::fail("Not inside the clip");
    const Clip& c = (*loc->container)[loc->index];
    if (c.isStoryline()) return EditResult::fail("Blade the clips inside the storyline");
    auto [l, r] = splitClip(c, c.start + (at - placed->range.start));
    if (!loc->inSpine) r.offset = l.offset + l.duration;  // both halves anchored to the same parent
    (*loc->container)[loc->index] = std::move(l);
    loc->container->insert(loc->container->begin() + std::ptrdiff_t(loc->index + 1), std::move(r));
    return {};
}

EditResult Timeline::remove(const std::vector<ObjectId>& ids) {
    bool any = false;
    for (ObjectId id : ids) {
        auto loc = locate(id);
        if (!loc) continue;  // already removed together with its parent
        loc->container->erase(loc->container->begin() + std::ptrdiff_t(loc->index));
        any = true;
    }
    if (!any) return EditResult::fail("Nothing selected to delete");
    normalizePrimary();
    return {};
}

EditResult Timeline::removeKeepConnected(ObjectId id) {
    auto loc = locate(id);
    if (!loc) return EditResult::fail("Clip not found");
    if (loc->container != &seq_.primary) return remove({id});
    Ticks pos = positionOfPrimary(loc->index);
    std::vector<std::pair<Clip, Ticks>> kids;
    collectAbsolute(seq_.primary[loc->index], pos, kids);
    seq_.primary.erase(seq_.primary.begin() + std::ptrdiff_t(loc->index));
    for (auto& [c, t] : kids) attachAt(std::move(c), t, true);
    normalizePrimary();
    return {};
}

EditResult Timeline::replaceWithGap(const std::vector<ObjectId>& ids) {
    bool any = false;
    for (ObjectId id : ids) {
        auto loc = locate(id);
        if (!loc) continue;
        Clip& c = (*loc->container)[loc->index];
        if (!loc->inSpine) {  // connected clip: no storyline to preserve
            loc->container->erase(loc->container->begin() + std::ptrdiff_t(loc->index));
            any = true;
            continue;
        }
        if (c.isGap()) continue;
        Clip gap;
        gap.id = c.id;  // keep identity so selection remains meaningful
        gap.kind = ClipKind::Gap;
        gap.name = "Gap";
        gap.start = c.start;  // same local time base: connected offsets stay valid
        gap.duration = c.duration;
        gap.anchored = std::move(c.anchored);
        c = std::move(gap);
        any = true;
    }
    if (!any) return EditResult::fail("Nothing to replace");
    normalizePrimary();
    return {};
}

EditResult Timeline::removeRange(TimeRange range) {
    auto& fr = seq_.format.frameRate;
    Ticks s = std::max<Ticks>(0, fr.roundToFrame(range.start));
    Ticks e = std::min(duration(), fr.roundToFrame(range.end()));
    if (e <= s) return EditResult::fail("Empty range");
    // Clips entirely inside the range are deleted with their connected clips (spec §1.5);
    // connected clips of partially deleted clips survive and move to the nearest clip.
    std::set<ObjectId> fullyInside;
    {
        Ticks p = 0;
        for (const auto& c : seq_.primary) {
            if (p >= s && p + c.duration <= e) fullyInside.insert(c.id);
            p += c.duration;
        }
    }
    splitPrimaryAt(s);
    if (e < duration()) splitPrimaryAt(e);
    std::vector<std::pair<Clip, Ticks>> orphans;
    size_t i = size_t(primaryIndexAt(s));
    Ticks pos = s;
    while (i < seq_.primary.size() && pos < e) {
        if (!fullyInside.count(seq_.primary[i].id)) collectAbsolute(seq_.primary[i], pos, orphans);
        pos += seq_.primary[i].duration;
        seq_.primary.erase(seq_.primary.begin() + std::ptrdiff_t(i));
    }
    Ticks removed = e - s;
    for (auto& [c, t] : orphans) {
        Ticks nt = t < s ? t : (t >= e ? t - removed : s);
        attachAt(std::move(c), nt, true);
    }
    normalizePrimary();
    return {};
}

EditResult Timeline::joinThroughEdit(ObjectId leftId) {
    auto loc = locate(leftId);
    if (!loc || !loc->inSpine) return EditResult::fail("Not a storyline clip");
    auto& v = *loc->container;
    if (loc->index + 1 >= v.size()) return EditResult::fail("No clip to the right");
    Clip& l = v[loc->index];
    Clip& r = v[loc->index + 1];
    // A through edit: same media continuing, same settings (fades excepted: a split puts
    // them on the outer edges), same retiming, effects and title.
    ClipSettings ls = l.settings, rs = r.settings;
    ls.fadeOut = rs.fadeOut = 0;
    ls.fadeIn = rs.fadeIn = 0;
    bool continuous = l.kind == r.kind && l.assetId == r.assetId && l.compoundId == r.compoundId &&
                      l.multicamId == r.multicamId && l.videoAngle == r.videoAngle && l.audioAngle == r.audioAngle &&
                      l.end() == r.start && ls == rs && l.speedRamp == r.speedRamp &&
                      l.speed == r.speed && l.retimeAnchor == r.retimeAnchor && l.mediaAnchor == r.mediaAnchor &&
                      l.effects == r.effects && l.audioEffects == r.audioEffects && l.title == r.title;
    if (!continuous) return EditResult::fail("Not a through edit");
    l.duration += r.duration;
    l.settings.fadeOut = r.settings.fadeOut;
    l.transitionOut = r.transitionOut;
    l.transitionType = r.transitionType;
    for (auto& a : r.anchored) l.anchored.push_back(std::move(a));
    v.erase(v.begin() + std::ptrdiff_t(loc->index + 1));
    return {};
}

// ---------------------------------------------------------------------------------
// Trimming
// ---------------------------------------------------------------------------------

EditResult Timeline::rippleTrimStart(ObjectId id, Ticks delta) {
    delta = seq_.format.frameRate.roundToFrame(delta);
    auto loc = locate(id);
    if (!loc) return EditResult::fail("Clip not found");
    Clip& c = (*loc->container)[loc->index];
    if (c.isStoryline()) return EditResult::fail("Trim the clips inside the storyline");
    auto lim = limitsOf(c);
    Ticks ns = c.start + delta;
    Ticks nd = c.duration - delta;
    if (nd < frameDuration()) return EditResult::fail("Clip would become shorter than one frame");
    Clip probe = c;
    probe.start = ns;
    probe.duration = nd;
    if (!fitsMedia(probe)) return EditResult::fail("Reached the start of the media");
    (void)lim;
    c.start = ns;
    c.duration = nd;
    if (!loc->inSpine) c.offset += delta;  // connected clip: its first frame moves in time
    normalizePrimary();
    return {};
}

EditResult Timeline::rippleTrimEnd(ObjectId id, Ticks delta) {
    delta = seq_.format.frameRate.roundToFrame(delta);
    auto loc = locate(id);
    if (!loc) return EditResult::fail("Clip not found");
    Clip& c = (*loc->container)[loc->index];
    if (c.isStoryline()) return EditResult::fail("Trim the clips inside the storyline");
    auto lim = limitsOf(c);
    Ticks nd = c.duration + delta;
    if (nd < frameDuration()) return EditResult::fail("Clip would become shorter than one frame");
    Clip probe = c;
    probe.duration = nd;
    if (!fitsMedia(probe)) return EditResult::fail("Reached the end of the media");
    (void)lim;
    c.duration = nd;
    normalizePrimary();
    return {};
}

EditResult Timeline::roll(ObjectId leftId, Ticks delta) {
    delta = seq_.format.frameRate.roundToFrame(delta);
    auto loc = locate(leftId);
    if (!loc || !loc->inSpine) return EditResult::fail("Roll needs an edit point in a storyline");
    auto& v = *loc->container;
    if (loc->index + 1 >= v.size()) return EditResult::fail("No clip to the right of this edit");
    Clip& l = v[loc->index];
    Clip& r = v[loc->index + 1];
    if (l.duration + delta < frameDuration() || r.duration - delta < frameDuration())
        return EditResult::fail("Clip would become shorter than one frame");
    Clip pl = l, pr = r;
    pl.duration += delta;
    pr.start += delta;
    pr.duration -= delta;
    if (!fitsMedia(pl)) return EditResult::fail("Reached the end of the outgoing media");
    if (!fitsMedia(pr)) return EditResult::fail("Reached the start of the incoming media");
    l = std::move(pl);
    r = std::move(pr);
    return {};
}

EditResult Timeline::slip(ObjectId id, Ticks delta) {
    delta = seq_.format.frameRate.roundToFrame(delta);
    auto loc = locate(id);
    if (!loc) return EditResult::fail("Clip not found");
    Clip& c = (*loc->container)[loc->index];
    if (c.kind != ClipKind::Media && !c.isCompound() && !c.isMulticam())
        return EditResult::fail("Only media, compound and multicam clips can be slipped");
    // Position and duration are unchanged. Clips connected to this one are pinned to its
    // media frames (FCPXML model), so their offsets stay and they follow the slipped media.
    // Retimed clips slip by moving the media anchor (the local time base stays put).
    Clip probe = c;
    if (c.isRetimed()) probe.mediaAnchor += delta;
    else probe.start += delta;
    if (!fitsMedia(probe)) return EditResult::fail("Not enough media to slip");
    c = std::move(probe);
    return {};
}

EditResult Timeline::slide(ObjectId id, Ticks delta) {
    delta = seq_.format.frameRate.roundToFrame(delta);
    auto loc = locate(id);
    if (!loc || !loc->inSpine) return EditResult::fail("Slide needs a storyline clip");
    auto& v = *loc->container;
    if (loc->index == 0 || loc->index + 1 >= v.size()) return EditResult::fail("Slide needs clips on both sides");
    Clip& l = v[loc->index - 1];
    Clip& r = v[loc->index + 1];
    if (l.duration + delta < frameDuration() || r.duration - delta < frameDuration())
        return EditResult::fail("Neighbouring clip would become shorter than one frame");
    Clip pl = l, pr = r;
    pl.duration += delta;
    pr.start += delta;
    pr.duration -= delta;
    if (!fitsMedia(pl)) return EditResult::fail("Not enough media in the previous clip");
    if (!fitsMedia(pr)) return EditResult::fail("Not enough media in the next clip");
    l = std::move(pl);
    r = std::move(pr);
    return {};
}

// ---------------------------------------------------------------------------------
// Moving
// ---------------------------------------------------------------------------------

EditResult Timeline::movePrimary(ObjectId id, Ticks at) {
    auto loc = locate(id);
    if (!loc || loc->container != &seq_.primary) return EditResult::fail("Not a primary storyline clip");
    Clip c = std::move(seq_.primary[loc->index]);
    seq_.primary.erase(seq_.primary.begin() + std::ptrdiff_t(loc->index));
    // Choose the edit point nearest the drop position.
    size_t best = 0;
    Ticks bestDist = INT64_MAX, p = 0;
    for (size_t k = 0; k <= seq_.primary.size(); ++k) {
        Ticks d = p > at ? p - at : at - p;
        if (d < bestDist) {
            bestDist = d;
            best = k;
        }
        if (k < seq_.primary.size()) p += seq_.primary[k].duration;
    }
    seq_.primary.insert(seq_.primary.begin() + std::ptrdiff_t(best), std::move(c));
    normalizePrimary();
    return {};
}

EditResult Timeline::moveConnected(ObjectId id, Ticks newStart, int lane) {
    if (lane == 0) return EditResult::fail("Use insert/overwrite to move into the primary storyline");
    auto loc = locate(id);
    if (!loc || loc->inSpine) return EditResult::fail("Not a connected clip");
    Clip c = std::move((*loc->container)[loc->index]);
    loc->container->erase(loc->container->begin() + std::ptrdiff_t(loc->index));
    c.lane = lane;
    attachAt(std::move(c), std::max<Ticks>(0, seq_.format.frameRate.roundToFrame(newStart)), true);
    normalizePrimary();
    return {};
}

EditResult Timeline::setClipSettings(ObjectId id, const ClipSettings& s) {
    Clip* c = clipById(id);
    if (!c) return EditResult::fail("Clip not found");
    c->settings = s;
    return {};
}

EditResult Timeline::createStoryline(const std::vector<ObjectId>& ids) {
    // Collect the connected clips with their absolute positions, then detach them.
    std::vector<std::pair<Clip, Ticks>> items;
    int lane = 0;
    for (ObjectId id : ids) {
        auto pc = find(id);
        if (!pc || pc->depth != 1 || pc->clip->isStoryline()) continue;
        if (lane == 0 || std::abs(pc->lane) < std::abs(lane)) lane = pc->lane;
        items.emplace_back(*pc->clip, pc->range.start);
    }
    if (items.size() < 2) return EditResult::fail("Select at least two connected clips");
    for (auto& [c, t] : items) {
        auto loc = locate(c.id);
        loc->container->erase(loc->container->begin() + std::ptrdiff_t(loc->index));
    }
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    Clip story;
    story.id = nextId_++;
    story.kind = ClipKind::Storyline;
    story.name = "Storyline";
    story.lane = lane;
    Ticks cursor = items.front().second;
    for (auto& [c, t] : items) {
        if (t > cursor) story.spine.push_back(makeGap(t - cursor));  // fill holes
        Ticks overlap = std::max<Ticks>(0, cursor - t);              // overlapping clips: trim the head
        if (overlap >= c.duration) continue;
        c.lane = 0;
        c.offset = 0;
        c.start += overlap;
        c.duration -= overlap;
        cursor = std::max(cursor, t) + c.duration;
        story.spine.push_back(std::move(c));
    }
    Ticks at = items.front().second;
    story.duration = cursor - at;
    attachAt(std::move(story), at, true);
    normalizePrimary();
    return {};
}

EditResult Timeline::breakApartStoryline(ObjectId id) {
    auto pc = find(id);
    if (!pc || !pc->clip->isStoryline()) return EditResult::fail("Not a storyline");
    std::vector<std::pair<Clip, Ticks>> pieces;
    Ticks p = pc->range.start;
    for (const auto& c : pc->clip->spine) {
        if (!c.isGap()) {
            Clip x = c;
            x.lane = pc->lane;
            pieces.emplace_back(std::move(x), p);
        }
        p += c.duration;
    }
    auto loc = locate(id);
    loc->container->erase(loc->container->begin() + std::ptrdiff_t(loc->index));
    for (auto& [c, t] : pieces) attachAt(std::move(c), t, false);
    normalizePrimary();
    return {};
}

EditResult Timeline::liftFromStoryline(const std::vector<ObjectId>& ids) {
    bool any = false;
    for (ObjectId id : ids) {
        auto loc = locate(id);
        if (!loc || loc->container != &seq_.primary) continue;
        Clip& c = seq_.primary[loc->index];
        if (c.isGap()) continue;
        Ticks pos = positionOfPrimary(loc->index);
        Clip lifted = c;  // keeps its own connected clips (T21)
        Clip gap;
        gap.id = nextId_++;
        gap.kind = ClipKind::Gap;
        gap.name = "Gap";
        gap.start = 0;
        gap.duration = c.duration;
        c = std::move(gap);
        lifted.lane = 1;
        attachAt(std::move(lifted), pos, true);
        any = true;
    }
    if (!any) return EditResult::fail("Select primary storyline clips to lift");
    return {};
}

EditResult Timeline::overwriteToPrimary(ObjectId id) {
    auto pc = find(id);
    if (!pc || pc->depth != 1 || pc->clip->isStoryline()) return EditResult::fail("Select a connected clip");
    Clip c = *pc->clip;
    Ticks at = pc->range.start;
    auto loc = locate(id);
    loc->container->erase(loc->container->begin() + std::ptrdiff_t(loc->index));
    std::vector<Clip> kids = std::move(c.anchored);
    c.anchored.clear();
    c.lane = 0;
    c.offset = 0;
    EditResult r = overwrite(c, at);
    // Its own connected clips (if any) stay at their absolute positions.
    for (auto& k : kids) {
        Ticks abs = at + (k.offset - c.start);
        attachAt(std::move(k), abs, true);
    }
    return r;
}

EditResult Timeline::detachAudio(ObjectId id) {
    auto pc = find(id);
    if (!pc || pc->clip->kind != ClipKind::Media) return EditResult::fail("Select a clip");
    if (!pc->clip->settings.audioEnabled || !pc->clip->settings.videoEnabled)
        return EditResult::fail("The clip has no attached audio to detach");
    Clip audio = *pc->clip;
    audio.id = nextId_++;
    audio.anchored.clear();
    audio.spine.clear();
    audio.settings.videoEnabled = false;
    audio.name = pc->clip->name + " (audio)";
    audio.lane = -1;
    Ticks at = pc->range.start;
    audio.effects.clear();  // video effects stay with the picture, audio effects move with the sound
    Clip* video = clipById(id);
    video->settings.audioEnabled = false;
    video->audioEffects.clear();
    attachAt(std::move(audio), at, true);
    return {};
}

bool Timeline::fitsMedia(const Clip& c) const {
    if (c.kind != ClipKind::Media && !c.isCompound() && !c.isMulticam()) return true;
    auto lim = limitsOf(c);
    TimeRange m = c.mediaSpan();
    return m.start >= lim.minStart && m.end() <= lim.maxEnd;
}

EditResult Timeline::setSpeed(ObjectId id, Rational speed) {
    auto loc = locate(id);
    if (!loc) return EditResult::fail("Clip not found");
    Clip& c = (*loc->container)[loc->index];
    if (c.kind != ClipKind::Media) return EditResult::fail("Only media clips can be retimed");
    speed = speed.reduced();
    if (std::abs(speed.toDouble()) > 20.0) return EditResult::fail("Speed is limited to 2000 %");
    const TimeRange media = c.mediaSpan();
    const bool wasFrozen = c.speed.num == 0;
    Clip probe = c;
    probe.speedRamp.clear();  // constant speed replaces a ramp (keeping its media range)
    probe.speed = speed;
    probe.retimeAnchor = c.start;
    if (speed.num == 0) {
        probe.mediaAnchor = c.mediaTime(c.start);  // hold the current first frame
    } else {
        // Keep the same media range: duration scales by |old speed| / |new speed|.
        Ticks span = wasFrozen ? c.duration : media.duration;
        Ticks newDur = mulDivRound(span, std::abs(speed.den), std::abs(speed.num));
        probe.duration = std::max(frameDuration(), seq_.format.frameRate.roundToFrame(newDur));
        probe.mediaAnchor = speed.num > 0 ? media.start : media.end();
    }
    if (!fitsMedia(probe)) return EditResult::fail("Not enough media for this speed");
    c = std::move(probe);
    normalizePrimary();
    return {};
}

EditResult Timeline::setPreservePitch(ObjectId id, bool on) {
    Clip* c = clipById(id);
    if (!c || c->kind != ClipKind::Media) return EditResult::fail("Select a media clip");
    c->preservePitch = on;
    return {};
}

// ---------------------------------------------------------------------------------
// Speed ramps
// ---------------------------------------------------------------------------------

void Timeline::normalizeRamp(Clip& c) const {
    const Ticks m0 = c.mediaTime(c.start);
    std::vector<SpeedSegment> r;
    if (c.speedRamp.empty()) {
        r.push_back({c.start, c.speed.reduced()});
    } else {
        for (size_t i = 0; i < c.speedRamp.size(); ++i) {
            const Ticks b = i == 0 ? INT64_MIN : c.speedRamp[i].begin;  // the first one extends backwards
            const Ticks e = i + 1 < c.speedRamp.size() ? c.speedRamp[i + 1].begin : INT64_MAX;
            if (e <= c.start) continue;            // entirely before the visible range
            if (b >= c.end() && !r.empty()) break;  // after it
            r.push_back({std::max(b, c.start), c.speedRamp[i].speed.reduced()});
        }
    }
    c.speedRamp = std::move(r);
    c.speed = {1, 1};
    c.retimeAnchor = c.start;
    c.mediaAnchor = m0;  // the media shown at the first frame is unchanged
}

std::vector<Timeline::SegmentView> Timeline::speedSegments(const Clip& c) {
    std::vector<SegmentView> out;
    if (c.speedRamp.empty()) {
        out.push_back({c.start, c.end(), c.speed});
        return out;
    }
    for (size_t i = 0; i < c.speedRamp.size(); ++i) {
        const Ticks b = i == 0 ? c.start : std::max(c.start, c.speedRamp[i].begin);
        const Ticks e = i + 1 < c.speedRamp.size() ? std::min(c.end(), c.speedRamp[i + 1].begin) : c.end();
        if (e > b) out.push_back({b, e, c.speedRamp[i].speed});
    }
    return out;
}

namespace {
// Largest frame-multiple duration (>= 1 frame) for which `fits` holds, searching below the
// clip's current duration; false if even one frame does not fit.
bool shrinkToFit(Clip& c, Ticks frame, const std::function<bool(const Clip&)>& fits) {
    if (fits(c)) return true;
    int64_t lo = 1, hi = c.duration / frame;
    Clip probe = c;
    probe.duration = frame;
    if (!fits(probe)) return false;
    while (lo < hi) {
        const int64_t mid = (lo + hi + 1) / 2;
        probe.duration = mid * frame;
        if (fits(probe)) lo = mid;
        else hi = mid - 1;
    }
    c.duration = lo * frame;
    while (c.speedRamp.size() > 1 && c.speedRamp.back().begin >= c.end()) c.speedRamp.pop_back();
    return true;
}
}  // namespace

EditResult Timeline::addSpeedSegment(ObjectId id, Ticks localAt) {
    auto loc = locate(id);
    if (!loc) return EditResult::fail("Clip not found");
    Clip& c = (*loc->container)[loc->index];
    if (c.kind != ClipKind::Media) return EditResult::fail("Only media clips can be retimed");
    if (c.speedAt(c.start).num < 0) return EditResult::fail("Reverse clips cannot have speed segments");
    localAt = c.start + seq_.format.frameRate.roundToFrame(localAt - c.start);
    if (!(localAt > c.start && localAt < c.end())) return EditResult::fail("Place the playhead inside the clip to add a speed segment");
    Clip probe = c;
    normalizeRamp(probe);
    auto& r = probe.speedRamp;
    size_t i = 0;
    while (i + 1 < r.size() && localAt >= r[i + 1].begin) ++i;
    if (r[i].begin == localAt) return EditResult::fail("A speed segment already starts here");
    r.insert(r.begin() + std::ptrdiff_t(i + 1), SpeedSegment{localAt, r[i].speed});
    c = std::move(probe);
    return {};
}

EditResult Timeline::setSegmentSpeed(ObjectId id, size_t index, Rational speed) {
    auto loc = locate(id);
    if (!loc) return EditResult::fail("Clip not found");
    Clip& c = (*loc->container)[loc->index];
    if (c.kind != ClipKind::Media) return EditResult::fail("Only media clips can be retimed");
    if (speed.den == 0) return EditResult::fail("Invalid speed");
    speed = speed.reduced();
    if (speed.num < 0) return EditResult::fail("Speed segments play forward (Reverse Clip reverses a whole clip)");
    if (speed.toDouble() > 20.0) return EditResult::fail("Speed is limited to 2000 %");
    if (c.speedAt(c.start).num < 0) return EditResult::fail("Reverse clips cannot have speed segments");
    Clip probe = c;
    normalizeRamp(probe);
    auto& r = probe.speedRamp;
    if (index >= r.size()) return EditResult::fail("No such speed segment");
    const Ticks frame = frameDuration();
    const Rational old = r[index].speed;
    const Ticks b = r[index].begin;
    const Ticks e = index + 1 < r.size() ? r[index + 1].begin : probe.end();
    const Ticks len = e - b;
    Ticks newLen = len;
    if (old.num > 0 && speed.num > 0) {
        // Same media, played at the new speed: length * old / new, whole frames.
        newLen = mulDivRound(len, old.num * speed.den, old.den * speed.num);
        newLen = std::max(frame, seq_.format.frameRate.roundToFrame(newLen));
    }
    const Ticks delta = newLen - len;
    r[index].speed = speed;
    for (size_t k = index + 1; k < r.size(); ++k) r[k].begin += delta;
    probe.duration += delta;
    if (probe.duration < frame) return EditResult::fail("Clip would become shorter than one frame");
    if (!shrinkToFit(probe, frame, [this](const Clip& x) { return fitsMedia(x); }))
        return EditResult::fail("Not enough media for this speed");
    c = std::move(probe);
    normalizePrimary();
    return {};
}

EditResult Timeline::speedRampTo(ObjectId id, Rational target, int steps) {
    auto loc = locate(id);
    if (!loc) return EditResult::fail("Clip not found");
    Clip& c = (*loc->container)[loc->index];
    if (c.kind != ClipKind::Media) return EditResult::fail("Only media clips can be retimed");
    if (target.den == 0 || steps < 1 || steps > 16) return EditResult::fail("Invalid speed ramp");
    target = target.reduced();
    if (target.num < 0 || target.toDouble() > 20.0) return EditResult::fail("Speed ramps go to 0 % ... 2000 %");
    if (c.speedAt(c.start).num < 0) return EditResult::fail("Reverse clips cannot have speed segments");
    const TimeRange span = c.mediaSpan();
    if (span.duration <= 0) return EditResult::fail("A freeze frame has no media to ramp");
    const Ticks frame = frameDuration();
    Clip probe = c;
    probe.speed = {1, 1};
    probe.retimeAnchor = c.start;
    probe.mediaAnchor = span.start;
    probe.speedRamp.clear();
    Ticks b = c.start;
    for (int k = 0; k < steps; ++k) {
        const Ticks ma = span.start + mulDivRound(span.duration, k, steps);
        const Ticks mb = span.start + mulDivRound(span.duration, k + 1, steps);
        // s_k = 1 + (T - 1)(2k + 1) / (2 steps), exactly as a rational.
        const int64_t den = 2 * int64_t(steps) * target.den;
        Rational s = Rational(den + (target.num - target.den) * (2 * int64_t(k) + 1), den).reduced();
        const Ticks len = std::max(frame, seq_.format.frameRate.roundToFrame(mulDivRound(mb - ma, s.den, s.num)));
        probe.speedRamp.push_back({b, s});
        b += len;
    }
    probe.duration = b - c.start;
    // Whole frames per segment can overrun the clip's media by a fraction of a frame: trim
    // the end back so the ramp shows no media beyond the clip's original range.
    if (!shrinkToFit(probe, frame, [this, &span](const Clip& x) { return fitsMedia(x) && x.mediaSpan().end() <= span.end(); }))
        return EditResult::fail("Not enough media for this speed ramp");
    c = std::move(probe);
    normalizePrimary();
    return {};
}

EditResult Timeline::setTransition(ObjectId leftId, Ticks d, const std::string& type) {
    d = seq_.format.frameRate.roundToFrame(d);
    auto loc = locate(leftId);
    if (!loc || !loc->inSpine) return EditResult::fail("Transitions go on edit points in a storyline");
    auto& v = *loc->container;
    if (loc->index + 1 >= v.size()) return EditResult::fail("No clip after this edit point");
    Clip& l = v[loc->index];
    const Clip& r = v[loc->index + 1];
    if (d <= 0) {
        l.transitionOut = 0;
        return {};
    }
    if (d > std::min(l.duration, r.duration)) return EditResult::fail("Transition is longer than the clips");
    // Centred on the cut: half the duration comes from media beyond each edit (handles).
    const Ticks half = d / 2;
    Clip pl = l, pr = r;
    pl.duration += half;
    pr.start -= d - half;
    pr.duration += d - half;
    if (!fitsMedia(pl) || !fitsMedia(pr)) return EditResult::fail("Not enough media handles for this transition");
    l.transitionOut = d;
    l.transitionType = type;
    return {};
}

EditResult Timeline::setEffects(ObjectId id, std::vector<Effect> effects) {
    Clip* c = clipById(id);
    if (!c || c->isGap() || c->isStoryline()) return EditResult::fail("Select a clip");
    c->effects = std::move(effects);
    return {};
}

EditResult Timeline::setAudioEffects(ObjectId id, std::vector<Effect> effects) {
    Clip* c = clipById(id);
    if (!c || (c->kind != ClipKind::Media && !c->isCompound() && !c->isMulticam())) return EditResult::fail("Select a clip with audio");
    c->audioEffects = std::move(effects);
    return {};
}

EditResult Timeline::setTitle(ObjectId id, const TitleSettings& t) {
    Clip* c = clipById(id);
    if (!c || !c->isTitle()) return EditResult::fail("Not a title");
    // Keep user-given names; only names derived from the text follow it (a "Caption: "
    // style prefix is preserved so caption tools still find the clip).
    auto clip40 = [](const std::string& s) {
        size_t n = std::min<size_t>(s.size(), 40);
        while (n > 0 && n < s.size() && (uint8_t(s[n]) & 0xC0) == 0x80) --n;  // UTF-8 boundary
        return s.substr(0, n);
    };
    const std::string oldDerived = clip40(c->title.text);
    const size_t colon = c->name.find(": ");
    const std::string prefix = colon != std::string::npos && c->name.substr(colon + 2) == oldDerived ? c->name.substr(0, colon + 2) : "";
    if (c->name == oldDerived || !prefix.empty()) c->name = prefix + clip40(t.text);
    c->title = t;
    return {};
}

Clip Timeline::makeTitle(const std::string& text, Ticks duration) {
    Clip c;
    c.id = nextId_++;
    c.kind = ClipKind::Title;
    c.title.text = text;
    c.name = text;
    c.duration = std::max(frameDuration(), seq_.format.frameRate.roundToFrame(duration));
    return c;
}

EditResult Timeline::duplicateAfter(ObjectId id) {
    auto placed = find(id);
    auto loc = locate(id);
    if (!loc || !placed) return EditResult::fail("Clip not found");
    Clip copy = (*loc->container)[loc->index];
    reassignIds(copy, nextId_);
    if (loc->inSpine) {
        loc->container->insert(loc->container->begin() + std::ptrdiff_t(loc->index + 1), std::move(copy));
    } else {
        attachAt(std::move(copy), placed->range.end(), true);
    }
    normalizePrimary();
    return {};
}

// ---------------------------------------------------------------------------------
// Copy / paste
// ---------------------------------------------------------------------------------

std::vector<Clip> Timeline::copyClips(const std::vector<ObjectId>& ids) const {
    const std::set<ObjectId> want(ids.begin(), ids.end());
    std::vector<std::pair<Ticks, Clip>> picked;
    // Absolute start of every clip, and whether an ancestor is picked (it then travels inside).
    std::function<void(const Clip&, Ticks, bool)> walk = [&](const Clip& c, Ticks absStart, bool ancestorPicked) {
        const bool pick = !ancestorPicked && want.count(c.id) && !c.isGap() && !c.isStoryline();
        if (pick) {
            Clip copy = c;
            copy.transitionOut = 0;  // a transition belongs to its edit point
            picked.push_back({absStart, std::move(copy)});
        }
        for (const Clip& a : c.anchored) walk(a, absStart + (a.offset - c.start), ancestorPicked || pick);
        if (c.isStoryline()) {
            Ticks t = absStart;
            for (const Clip& sp : c.spine) {
                walk(sp, t, ancestorPicked || pick);
                t += sp.duration;
            }
        }
    };
    Ticks t = 0;
    for (const Clip& c : seq_.primary) {
        walk(c, t, false);
        t += c.duration;
    }
    std::stable_sort(picked.begin(), picked.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<Clip> out;
    out.reserve(picked.size());
    for (auto& [start, c] : picked) {
        c.offset = start;  // absolute start (relative timing for pasteConnected)
        out.push_back(std::move(c));
    }
    return out;
}

EditResult Timeline::pasteInsert(std::vector<Clip> clips, Ticks at) {
    if (clips.empty()) return EditResult::fail("Nothing to paste");
    at = seq_.format.frameRate.roundToFrame(std::max<Ticks>(0, at));
    for (Clip& c : clips) {
        if (c.isStoryline()) return EditResult::fail("Nothing to paste");
        reassignIds(c, nextId_);
        const Ticks len = c.duration;
        if (EditResult r = insert(std::move(c), at); !r) return r;
        at += len;
    }
    return {};
}

EditResult Timeline::pasteConnected(std::vector<Clip> clips, Ticks at) {
    if (clips.empty()) return EditResult::fail("Nothing to paste");
    at = seq_.format.frameRate.roundToFrame(std::max<Ticks>(0, at));
    const Ticks first = clips.front().offset;
    for (Clip& c : clips) {
        if (c.isStoryline()) return EditResult::fail("Nothing to paste");
        reassignIds(c, nextId_);
        const Ticks where = at + (c.offset - first);
        const int lane = c.lane != 0 ? c.lane : 1;
        if (EditResult r = connect(std::move(c), where, lane); !r) return r;
    }
    return {};
}

// ---------------------------------------------------------------------------------
// Compound clips
// ---------------------------------------------------------------------------------

namespace {

bool containsRec(const CompoundMap& m, ObjectId from, ObjectId target, int depth, std::set<ObjectId>& clean);

bool clipReaches(const CompoundMap& m, const Clip& c, ObjectId target, int depth, std::set<ObjectId>& clean) {
    if (c.isCompound() && containsRec(m, c.compoundId, target, depth + 1, clean)) return true;
    for (const auto& a : c.anchored)
        if (clipReaches(m, a, target, depth, clean)) return true;
    for (const auto& x : c.spine)
        if (clipReaches(m, x, target, depth, clean)) return true;
    return false;
}

bool containsRec(const CompoundMap& m, ObjectId from, ObjectId target, int depth, std::set<ObjectId>& clean) {
    if (from == target) return true;
    if (depth > kMaxCompoundDepth) return true;  // too deep (or a cycle elsewhere): refuse
    if (clean.count(from)) return false;
    auto it = m.find(from);
    if (it == m.end()) return false;
    for (const auto& c : it->second.primary)
        if (clipReaches(m, c, target, depth, clean)) return true;
    clean.insert(from);  // known not to reach the target: shared definitions are visited once
    return false;
}

void collectCompoundRefs(const std::vector<Clip>& v, std::vector<ObjectId>& out) {
    for (const auto& c : v) {
        if (c.isCompound()) out.push_back(c.compoundId);
        collectCompoundRefs(c.anchored, out);
        collectCompoundRefs(c.spine, out);
    }
}

}  // namespace

bool compoundContains(const CompoundMap& compounds, ObjectId from, ObjectId target) {
    std::set<ObjectId> clean;
    return containsRec(compounds, from, target, 0, clean);
}

bool clipContainsCompound(const CompoundMap& compounds, const Clip& c, ObjectId target) {
    std::set<ObjectId> clean;
    return clipReaches(compounds, c, target, 0, clean);
}

bool syncCompoundInstances(Project& p, std::map<ObjectId, Ticks>& known) {
    bool anyChange = false;
    // A definition that changes length changes its instances, which may change the length
    // of the definitions holding them: repeat (bounded by the nesting depth).
    for (int pass = 0; pass <= kMaxCompoundDepth; ++pass) {
        for (auto it = known.begin(); it != known.end();) it = p.compounds.count(it->first) ? std::next(it) : known.erase(it);
        std::map<ObjectId, std::pair<Ticks, Ticks>> changed;  // id -> (old, new) duration
        for (const auto& [id, def] : p.compounds) {
            const Ticks d = compoundDuration(def);
            auto it = known.find(id);
            if (it != known.end() && it->second != d) changed[id] = {it->second, d};
            known[id] = d;
        }
        if (changed.empty()) break;
        bool any = false;
        std::function<void(std::vector<Clip>&)> fix = [&](std::vector<Clip>& v) {
            for (auto& c : v) {
                fix(c.anchored);
                fix(c.spine);
                if (!c.isCompound()) continue;
                auto ch = changed.find(c.compoundId);
                if (ch == changed.end()) continue;
                const auto [oldD, newD] = ch->second;
                Ticks end = c.end();
                if (end == oldD || end > newD) end = newD;  // follow the contents' end / clamp
                if (end > c.start && end != c.end()) {
                    c.duration = end - c.start;
                    any = true;
                }
            }
        };
        for (auto& s : p.sequences) {
            fix(s.primary);
            refreshStorylines(s.primary);
        }
        for (auto& [id, def] : p.compounds) {
            fix(def.primary);
            refreshStorylines(def.primary);
        }
        if (!any) break;
        anyChange = true;
    }
    return anyChange;
}

void pruneUnusedCompounds(Project& p) {
    std::set<ObjectId> used;
    std::vector<ObjectId> todo;
    for (const auto& s : p.sequences) collectCompoundRefs(s.primary, todo);
    while (!todo.empty()) {
        ObjectId id = todo.back();
        todo.pop_back();
        if (!used.insert(id).second) continue;
        if (const Sequence* def = p.findCompound(id)) collectCompoundRefs(def->primary, todo);
    }
    for (auto it = p.compounds.begin(); it != p.compounds.end();) it = used.count(it->first) ? std::next(it) : p.compounds.erase(it);
}

EditResult Timeline::createCompound(const std::vector<ObjectId>& ids, const std::string& name, ObjectId* newClipId) {
    if (!compounds_) return EditResult::fail("Compound clips need a project");
    const std::set<ObjectId> want(ids.begin(), ids.end());
    std::vector<size_t> idx;
    for (size_t i = 0; i < seq_.primary.size(); ++i)
        if (want.count(seq_.primary[i].id)) idx.push_back(i);
    for (size_t k = 1; k < idx.size(); ++k)
        if (idx[k] != idx[0] + k) return EditResult::fail("Select a contiguous range of storyline clips");
    // Without storyline items: the selected clips connected to the primary storyline.
    std::vector<std::pair<Clip, Ticks>> items;
    int lane = 0;
    if (idx.empty()) {
        for (ObjectId id : want) {
            auto pc = find(id);
            if (!pc || pc->depth != 1) continue;
            if (lane == 0 || std::abs(pc->lane) < std::abs(lane)) lane = pc->lane;
            items.emplace_back(*pc->clip, pc->range.start);
        }
        if (items.empty()) return EditResult::fail("Select storyline clips or connected clips");
    }

    Sequence def;
    def.id = nextId_++;
    def.name = name;
    def.format = seq_.format;
    def.audioSampleRate = seq_.audioSampleRate;
    def.audioChannels = seq_.audioChannels;
    Clip cc;
    cc.id = nextId_++;
    cc.kind = ClipKind::Compound;
    cc.compoundId = def.id;
    cc.name = name;
    if (newClipId) *newClipId = cc.id;

    if (!idx.empty()) {
        // The range moves inside unchanged (connected clips included: they are anchored to
        // its items), so positions inside equal the old positions minus the range start.
        const size_t first = idx.front(), last = idx.back();
        Ticks dur = 0;
        for (size_t i = first; i <= last; ++i) {
            dur += seq_.primary[i].duration;
            def.primary.push_back(std::move(seq_.primary[i]));
        }
        def.primary.back().transitionOut = 0;  // the edit after the range stays outside
        cc.duration = dur;
        seq_.primary.erase(seq_.primary.begin() + std::ptrdiff_t(first), seq_.primary.begin() + std::ptrdiff_t(last + 1));
        seq_.primary.insert(seq_.primary.begin() + std::ptrdiff_t(first), std::move(cc));
    } else {
        // Connected clips keep their exact layout: they are connected to a gap spanning them
        // inside the compound; the compound connects where they began, on the lane nearest
        // the primary storyline.
        Ticks t0 = INT64_MAX, t1 = INT64_MIN;
        for (const auto& [c, t] : items) {
            t0 = std::min(t0, t);
            t1 = std::max(t1, t + c.duration);
        }
        for (const auto& [c, t] : items) {
            auto loc = locate(c.id);
            loc->container->erase(loc->container->begin() + std::ptrdiff_t(loc->index));
        }
        Clip gap = makeGap(t1 - t0);
        for (auto& [c, t] : items) {
            c.offset = gap.start + (t - t0);
            c.transitionOut = 0;
            // Lanes relative to the compound's lane: inner lane +1 (-1) is the compound's
            // own lane (the inverse of breakApartCompound's mapping).
            const int sign = c.lane > 0 ? 1 : -1;
            c.lane = (c.lane > 0) == (lane > 0) ? c.lane - lane + sign : c.lane - lane;
            gap.anchored.push_back(std::move(c));
        }
        def.primary.push_back(std::move(gap));
        cc.duration = t1 - t0;
        cc.lane = lane;
        attachAt(std::move(cc), t0, true);
    }
    (*compounds_)[def.id] = std::move(def);
    normalizePrimary();
    return {};
}

EditResult Timeline::breakApartCompound(ObjectId id) {
    auto loc = locate(id);
    if (!loc) return EditResult::fail("Clip not found");
    const Clip cc = (*loc->container)[loc->index];
    if (!cc.isCompound()) return EditResult::fail("Not a compound clip");
    if (!compounds_) return EditResult::fail("Compound clips need a project");
    auto def = compounds_->find(cc.compoundId);
    if (def == compounds_->end()) return EditResult::fail("The compound clip's contents are missing");
    auto placed = find(id);

    // Work on a copy with fresh ids: the definition stays (other instances, undo).
    Sequence inner = def->second;
    for (auto& c : inner.primary) reassignIds(c, nextId_);
    Timeline tmp(inner, nextId_, limits_, compounds_);
    const Ticks w0 = cc.start, w1 = cc.end();
    if (const Ticks len = tmp.duration(); w1 > len) inner.primary.push_back(tmp.makeGap(w1 - len));
    if (w0 > 0) tmp.splitPrimaryAt(w0);
    tmp.splitPrimaryAt(w1);
    // Items inside the clip's window become the pieces; connected clips of items outside it
    // survive if they overlap the window (times below are compound time).
    std::vector<Clip> pieces;
    std::vector<std::pair<Clip, Ticks>> orphans;
    Ticks p = 0;
    for (auto& c : inner.primary) {
        const Ticks d = c.duration;
        if (p >= w0 && p + d <= w1) {
            pieces.push_back(std::move(c));
        } else {
            for (auto& a : c.anchored) {
                const Ticks at = p + (a.offset - c.start);
                if (at < w1 && at + a.duration > w0) orphans.emplace_back(std::move(a), at);
            }
        }
        p += d;
    }
    if (pieces.empty()) return EditResult::fail("The compound clip has no contents");
    pieces.back().transitionOut = cc.transitionOut;
    pieces.back().transitionType = cc.transitionType;
    auto& v = *loc->container;
    const size_t at = loc->index;
    if (loc->inSpine) {
        // The compound's own connected clips are anchored in compound time as well.
        for (const auto& a : cc.anchored) orphans.emplace_back(a, a.offset);
        const bool primary = &v == &seq_.primary;
        const Ticks parentPos = primary ? positionOfPrimary(at) : 0;
        const size_t n = pieces.size();
        v.erase(v.begin() + std::ptrdiff_t(at));
        v.insert(v.begin() + std::ptrdiff_t(at), std::make_move_iterator(pieces.begin()), std::make_move_iterator(pieces.end()));
        if (primary) {
            for (auto& [c, t] : orphans) attachAt(std::move(c), parentPos + (t - w0), true);
        } else {
            // Inside a connected storyline: anchor each to the piece under its first frame.
            for (auto& [c, t] : orphans) {
                const Ticks rel = t - w0;
                size_t k = at;
                Ticks pos = 0;
                for (size_t j = at; j < at + n; ++j) {
                    k = j;
                    if (rel < pos + v[j].duration || j + 1 == at + n) break;
                    pos += v[j].duration;
                }
                c.offset = v[k].start + (rel - pos);
                v[k].anchored.push_back(std::move(c));
            }
        }
    } else {
        // A connected compound: its storyline items become connected clips at their times.
        const Ticks abs0 = placed ? placed->range.start : 0;
        const int baseLane = placed ? placed->lane : cc.lane;
        v.erase(v.begin() + std::ptrdiff_t(at));
        Ticks pos = abs0;
        for (auto& c : pieces) {
            const Ticks d = c.duration;
            if (c.isGap()) {
                for (auto& a : c.anchored) {
                    const Ticks t = w0 + (pos - abs0) + (a.offset - c.start);
                    orphans.emplace_back(std::move(a), t);
                }
            } else {
                c.lane = baseLane;
                c.offset = 0;
                c.transitionOut = 0;
                attachAt(std::move(c), pos, false);
            }
            pos += d;
        }
        // Inner lanes above (below) a gap: lane +1 (-1) inside is the compound's own lane
        // (that is how createCompound stores connected clips), so lanes map back exactly.
        for (auto& [c, t] : orphans) {
            int l = c.lane;
            if ((baseLane > 0) == (l > 0)) l = baseLane + l - (l > 0 ? 1 : -1);
            else l = baseLane + l;
            if (l == 0) l = c.lane < 0 ? -1 : 1;
            c.lane = l;
            attachAt(std::move(c), abs0 + (t - w0), false);
        }
        // Clips connected to the compound itself: lanes relative to it.
        for (const auto& a : cc.anchored) {
            Clip k = a;
            int l = baseLane + k.lane;
            if (l == 0) l = k.lane < 0 ? -1 : 1;
            k.lane = l;
            attachAt(std::move(k), abs0 + (a.offset - w0), false);
        }
    }
    normalizePrimary();
    return {};
}

EditResult Timeline::breakApart(ObjectId id) {
    Clip* c = clipById(id);
    if (!c) return EditResult::fail("Clip not found");
    if (c->isStoryline()) return breakApartStoryline(id);
    if (c->isCompound()) return breakApartCompound(id);
    return EditResult::fail("Select a storyline or a compound clip");
}

EditResult Timeline::referenceNewParentClip(ObjectId id) {
    Clip* c = clipById(id);
    if (!c || !c->isCompound()) return EditResult::fail("Select a compound clip");
    if (!compounds_) return EditResult::fail("Compound clips need a project");
    auto it = compounds_->find(c->compoundId);
    if (it == compounds_->end()) return EditResult::fail("The compound clip's contents are missing");
    Sequence copy = it->second;
    copy.id = nextId_++;
    for (auto& x : copy.primary) reassignIds(x, nextId_);
    for (auto& m : copy.markers) m.id = nextId_++;
    c->compoundId = copy.id;
    (*compounds_)[copy.id] = std::move(copy);
    return {};
}

// ---------------------------------------------------------------------------------
// Multicam clips
// ---------------------------------------------------------------------------------

Multicam buildMulticam(const Project& p, const std::vector<ObjectId>& assets, std::vector<Ticks> offsets,
                       const std::string& name, ObjectId& nextId) {
    Multicam m;
    m.id = nextId++;
    m.name = name;
    offsets.resize(assets.size(), 0);
    Ticks lo = INT64_MAX;
    for (size_t i = 0; i < assets.size(); ++i)
        if (p.findAsset(assets[i])) lo = std::min(lo, offsets[i]);
    bool formatSet = false;
    for (size_t i = 0; i < assets.size(); ++i) {
        const Asset* a = p.findAsset(assets[i]);
        if (!a) continue;
        MulticamAngle g;
        g.id = nextId++;
        g.name = a->name;
        g.assetId = a->id;
        g.offset = offsets[i] - lo;  // the earliest angle starts at multicam time 0
        g.hasVideo = a->info.hasVideo;
        g.hasAudio = a->info.hasAudio;
        m.duration = std::max(m.duration, g.offset + (a->info.isStill ? 0 : a->info.duration));
        if (!formatSet && a->info.hasVideo && !a->info.isStill && a->info.width > 0 && a->info.frameRate.isExact()) {
            m.format = {std::max(16, a->info.width & ~1), std::max(16, a->info.height & ~1), a->info.frameRate};
            formatSet = true;
        }
        m.angles.push_back(std::move(g));
    }
    return m;
}

std::set<ObjectId> referencedMulticams(const Project& p) {
    std::set<ObjectId> used;
    std::function<void(const std::vector<Clip>&)> scan = [&](const std::vector<Clip>& v) {
        for (const auto& c : v) {
            if (c.isMulticam()) used.insert(c.multicamId);
            scan(c.anchored);
            scan(c.spine);
        }
    };
    for (const auto& s : p.sequences) scan(s.primary);
    for (const auto& [id, def] : p.compounds) scan(def.primary);
    return used;
}

void pruneUnusedMulticams(Project& p) {
    const std::set<ObjectId> used = referencedMulticams(p);
    for (auto it = p.multicams.begin(); it != p.multicams.end();) it = used.count(it->first) ? std::next(it) : p.multicams.erase(it);
}

Clip Timeline::makeMulticamClip(const Multicam& def) {
    Clip c;
    c.id = nextId_++;
    c.kind = ClipKind::Multicam;
    c.multicamId = def.id;
    c.name = def.name;
    c.start = 0;
    c.duration = seq_.format.frameRate.floorToFrame(def.duration);  // never past the angles' extent
    for (const auto& a : def.angles)
        if (a.hasVideo && !c.videoAngle) c.videoAngle = a.id;
    for (const auto& a : def.angles)
        if (a.hasAudio && !c.audioAngle) c.audioAngle = a.id;
    return c;
}

EditResult Timeline::createMulticam(Multicam def, Ticks at, ObjectId* newClipId) {
    if (!multicams_) return EditResult::fail("Multicam clips need a project");
    if (def.angles.empty() || def.duration <= 0) return EditResult::fail("A multicam clip needs at least one angle with media");
    if (multicams_->count(def.id)) return EditResult::fail("Duplicate multicam id");
    Clip c = makeMulticamClip(def);
    if (c.duration <= 0) return EditResult::fail("The angles are shorter than one frame");
    const ObjectId defId = def.id;
    const ObjectId clipId = c.id;
    (*multicams_)[defId] = std::move(def);
    if (auto r = insert(std::move(c), at); !r) {
        multicams_->erase(defId);
        return r;
    }
    if (newClipId) *newClipId = clipId;
    return {};
}

namespace {
// Applies an angle switch to a multicam clip (or reports why it cannot).
EditResult applyAngle(const Multicam& def, Clip& c, ObjectId angleId, AngleSwitch which) {
    const MulticamAngle* a = def.findAngle(angleId);
    if (!a) return EditResult::fail("The multicam clip has no such angle");
    if (which == AngleSwitch::Video && !a->hasVideo) return EditResult::fail("That angle has no video");
    if (which == AngleSwitch::Audio && !a->hasAudio) return EditResult::fail("That angle has no audio");
    bool changed = false;
    if (which != AngleSwitch::Audio && a->hasVideo && c.videoAngle != angleId) {
        c.videoAngle = angleId;
        changed = true;
    }
    if (which != AngleSwitch::Video && a->hasAudio && c.audioAngle != angleId) {
        c.audioAngle = angleId;
        changed = true;
    }
    if (!changed) return EditResult::fail("That angle is already active");
    return {};
}
}  // namespace

EditResult Timeline::switchAngle(ObjectId clipId, ObjectId angleId, AngleSwitch which) {
    Clip* c = clipById(clipId);
    if (!c || !c->isMulticam()) return EditResult::fail("Select a multicam clip");
    auto it = multicams_ ? multicams_->find(c->multicamId) : MulticamMap::iterator{};
    if (!multicams_ || it == multicams_->end()) return EditResult::fail("The multicam clip's angles are missing");
    return applyAngle(it->second, *c, angleId, which);
}

EditResult Timeline::cutAndSwitchAngle(ObjectId clipId, Ticks at, ObjectId angleId, AngleSwitch which) {
    // The frame containing `at` (B-034: rounding could cut a frame late, or land on the
    // clip's end and fail).
    at = seq_.format.frameRate.floorToFrame(at);
    auto placed = find(clipId);
    if (!placed || !placed->clip->isMulticam()) return EditResult::fail("Select a multicam clip");
    if (!placed->range.contains(at)) return EditResult::fail("The playhead is not over the multicam clip");
    auto it = multicams_ ? multicams_->find(placed->clip->multicamId) : MulticamMap::iterator{};
    if (!multicams_ || it == multicams_->end()) return EditResult::fail("The multicam clip's angles are missing");
    {
        Clip probe = *placed->clip;  // nothing changes (no blade) if the switch is refused
        if (auto r = applyAngle(it->second, probe, angleId, which); !r) return r;
    }
    if (at == placed->range.start) return switchAngle(clipId, angleId, which);
    if (auto r = bladeClip(clipId, at); !r) return r;
    auto loc = locate(clipId);
    const ObjectId right = (*loc->container)[loc->index + 1].id;  // the part from `at` on
    return switchAngle(right, angleId, which);
}

// ---------------------------------------------------------------------------------
// Markers
// ---------------------------------------------------------------------------------

EditResult Timeline::addMarker(Ticks at, std::string name) {
    Marker m;
    m.id = nextId_++;
    m.time = seq_.format.frameRate.roundToFrame(at);
    m.name = std::move(name);
    auto it = std::lower_bound(seq_.markers.begin(), seq_.markers.end(), m.time,
                               [](const Marker& a, Ticks t) { return a.time < t; });
    seq_.markers.insert(it, std::move(m));
    return {};
}

EditResult Timeline::removeMarker(ObjectId id) {
    auto it = std::find_if(seq_.markers.begin(), seq_.markers.end(), [&](const Marker& m) { return m.id == id; });
    if (it == seq_.markers.end()) return EditResult::fail("Marker not found");
    seq_.markers.erase(it);
    return {};
}

// ---------------------------------------------------------------------------------
// Validation
// ---------------------------------------------------------------------------------

std::string Timeline::validate() const {
    std::set<ObjectId> ids;
    std::string err;
    std::function<void(const std::vector<Clip>&, bool)> walk = [&](const std::vector<Clip>& v, bool spine) {
        for (const auto& c : v) {
            if (!ids.insert(c.id).second) err += "duplicate id " + std::to_string(c.id) + "; ";
            if (c.duration <= 0) err += "non-positive duration on " + std::to_string(c.id) + "; ";
            if (spine && c.lane != 0) err += "storyline item with lane on " + std::to_string(c.id) + "; ";
            if (!spine && c.lane == 0) err += "connected clip without lane " + std::to_string(c.id) + "; ";
            if (c.isStoryline() && c.duration != storylineDuration(c))
                err += "storyline duration mismatch " + std::to_string(c.id) + "; ";
            if ((c.kind == ClipKind::Media || c.isCompound() || c.isMulticam()) && !fitsMedia(c)) err += "clip exceeds media " + std::to_string(c.id) + "; ";
            if (c.isCompound() && compounds_ && !compounds_->count(c.compoundId))
                err += "compound clip without definition " + std::to_string(c.id) + "; ";
            if (c.isMulticam() && multicams_ && !multicams_->count(c.multicamId))
                err += "multicam clip without definition " + std::to_string(c.id) + "; ";
            for (size_t k = 1; k < c.speedRamp.size(); ++k)
                if (c.speedRamp[k].begin <= c.speedRamp[k - 1].begin) err += "unsorted speed ramp on " + std::to_string(c.id) + "; ";
            for (const auto& sgm : c.speedRamp)
                if (sgm.speed.num < 0 || sgm.speed.den <= 0) err += "invalid ramp speed on " + std::to_string(c.id) + "; ";
            walk(c.anchored, false);
            walk(c.spine, true);
        }
    };
    walk(seq_.primary, true);
    return err;
}

// ---------------------------------------------------------------------------------
// History
// ---------------------------------------------------------------------------------

void EditHistory::push(const Sequence& before, std::string label) {
    undo_.emplace_back(before, std::move(label));
    if (undo_.size() > max_) undo_.erase(undo_.begin());
    redo_.clear();
}

bool EditHistory::undo(Sequence& current) {
    if (undo_.empty()) return false;
    auto [state, label] = std::move(undo_.back());
    undo_.pop_back();
    redo_.emplace_back(current, label);
    current = std::move(state);
    return true;
}

bool EditHistory::redo(Sequence& current) {
    if (redo_.empty()) return false;
    auto [state, label] = std::move(redo_.back());
    redo_.pop_back();
    undo_.emplace_back(current, label);
    current = std::move(state);
    return true;
}

}  // namespace vela
