// Magnetic timeline engine: layout resolution and edit operations on a Sequence.
//
// Behavioral spec: docs/research/fcp-behavior.md (sections 1, 2, 4 and test table §12).
// All operations are pure model mutations; undo is provided by EditHistory snapshots.
// Every mutating operation returns an EditResult; on failure the sequence is unchanged.
#pragma once

#include "vela/core/Model.h"

#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace vela {

// A clip resolved to absolute timeline time.
struct PlacedClip {
    const Clip* clip = nullptr;
    TimeRange range;          // absolute timeline range
    int lane = 0;             // absolute lane (primary = 0)
    ObjectId parentId = 0;    // clip it is anchored to (0 for primary storyline items)
    int depth = 0;            // 0 = primary storyline item, 1 = connected, ...
};

struct EditResult {
    bool ok = true;
    std::string error;
    static EditResult fail(std::string msg) { return {false, std::move(msg)}; }
    explicit operator bool() const { return ok; }
};

// Read-only layout helpers usable on const sequences (renderer, export, UI painting).
std::vector<PlacedClip> layoutSequence(const Sequence& seq);
Ticks sequenceDuration(const Sequence& seq);

// Returns the usable source range for a clip: [minStart, maxEnd) in local time.
// Gaps and stills are unbounded.
struct MediaLimits {
    Ticks minStart = INT64_MIN / 4;
    Ticks maxEnd = INT64_MAX / 4;
};
using LimitsFn = std::function<MediaLimits(const Clip&)>;

// ---- Compound clips (fcp-behavior.md §3.2) ------------------------------------------
using CompoundMap = std::map<ObjectId, Sequence>;
// Nesting limit for compound clips (renderer, mixer and the recursion guard).
inline constexpr int kMaxCompoundDepth = 16;
// Duration of a compound definition: the extent of its contents (connected clips included).
inline Ticks compoundDuration(const Sequence& def);
// True if compound `from` is `target` or (transitively) contains an instance of it.
// Nesting deeper than kMaxCompoundDepth counts as containing (treated as a cycle).
bool compoundContains(const CompoundMap& compounds, ObjectId from, ObjectId target);
// True if any compound clip in the tree of `c` (anchored, spine) reaches `target`.
bool clipContainsCompound(const CompoundMap& compounds, const Clip& c, ObjectId target);
// Keeps instances in step with their definitions: when a definition's duration changed
// since the last call (`known` holds the durations seen then), every instance whose end
// was at the old end follows the new end (FCP: the parent clip grows/shrinks with its
// contents) and instances extending past a shorter definition are clamped. Returns true
// if any instance changed. `known` is updated (first call only records durations).
bool syncCompoundInstances(Project& project, std::map<ObjectId, Ticks>& known);
// Removes definitions no sequence (or used definition) refers to. Only safe when no undo
// history can bring such a reference back (e.g. right after loading).
void pruneUnusedCompounds(Project& project);

// ---- Multicam clips (fcp-behavior.md §3.4) --------------------------------------------
using MulticamMap = std::map<ObjectId, Multicam>;
// Builds a multicam definition from assets and their sync offsets (offsets[i] = multicam
// time of asset i's local time 0, any origin: they are shifted so the earliest angle
// starts at 0). Ids come from `nextId`. Angles are named after the assets ("1 name").
Multicam buildMulticam(const Project& project, const std::vector<ObjectId>& assets, std::vector<Ticks> offsets,
                       const std::string& name, ObjectId& nextId);
// Which components an angle switch changes (FCP: video and audio, video only, audio only).
enum class AngleSwitch { Both, Video, Audio };
// Multicam definitions some clip of a sequence or compound definition refers to (definitions
// left behind by an undone "New Multicam Clip" are not in it).
std::set<ObjectId> referencedMulticams(const Project& project);
// Removes multicam definitions no clip refers to (same rules as pruneUnusedCompounds).
void pruneUnusedMulticams(Project& project);

class Timeline {
public:
    // `compounds` (the project's definitions) is needed for compound clip operations and
    // for the media limits of compound clips (a compound's duration); `multicams` likewise
    // for multicam clips.
    Timeline(Sequence& seq, ObjectId& idCounter, LimitsFn limits = {}, CompoundMap* compounds = nullptr,
             MulticamMap* multicams = nullptr);

    // ---- queries ---------------------------------------------------------------
    Ticks duration() const;
    Ticks frameDuration() const { return seq_.format.frameRate.frameDuration(); }
    Ticks positionOfPrimary(size_t index) const;
    // Index of the primary item covering t (t in [pos, pos+dur)); -1 if none.
    int primaryIndexAt(Ticks t) const;
    // All clips flattened with absolute ranges (primary first, then connected depth-first).
    std::vector<PlacedClip> layout() const;
    // Absolute range of any clip by id; nullopt if not found.
    std::optional<PlacedClip> find(ObjectId id) const;
    // Edit points (clip boundaries) on the primary storyline, including 0 and end.
    std::vector<Ticks> editPoints() const;

    // ---- clip construction -----------------------------------------------------
    Clip makeMediaClip(const Asset& asset, Ticks sourceIn, Ticks duration);
    Clip makeGap(Ticks duration);

    // ---- source-to-timeline edits (§4.1) --------------------------------------
    EditResult append(Clip clip);                        // E
    EditResult insert(Clip clip, Ticks at);              // W: splits mid-clip, ripples
    EditResult overwrite(Clip clip, Ticks at);           // D: no ripple
    EditResult connect(Clip clip, Ticks at, int lane);   // Q: lane>0 video, <0 audio
    EditResult insertGap(Ticks at, Ticks duration);      // Option-W

    // ---- cutting / deleting (§1.5, §4.2) ------------------------------------
    EditResult blade(Ticks at);                          // Cmd-B on primary
    EditResult bladeAll(Ticks at);                       // Shift-Cmd-B (primary + connected)
    EditResult bladeClip(ObjectId id, Ticks at);         // Blade tool click on a specific clip
    EditResult remove(const std::vector<ObjectId>& ids); // Delete (ripple, connected deleted)
    EditResult removeKeepConnected(ObjectId id);         // ` + Delete
    EditResult replaceWithGap(const std::vector<ObjectId>& ids); // Shift-Delete
    EditResult removeRange(TimeRange range);             // range delete on primary
    EditResult joinThroughEdit(ObjectId leftId);         // join left clip with its right neighbour

    // ---- trimming (§4.3) ------------------------------------------------------
    // Ripple trims: delta > 0 moves the edge right.
    EditResult rippleTrimStart(ObjectId id, Ticks delta);
    EditResult rippleTrimEnd(ObjectId id, Ticks delta);
    EditResult roll(ObjectId leftId, Ticks delta);       // edit between left and its right neighbour
    EditResult slip(ObjectId id, Ticks delta);
    EditResult slide(ObjectId id, Ticks delta);

    // ---- moving ---------------------------------------------------------------
    // Select-tool reorder: remove primary item and re-insert at edit point nearest `at`.
    EditResult movePrimary(ObjectId id, Ticks at);
    // Move a connected clip to absolute time / lane; re-anchors to the primary item under it.
    EditResult moveConnected(ObjectId id, Ticks newStart, int lane);
    EditResult setClipSettings(ObjectId id, const ClipSettings& s);

    // ---- storylines and audio (§1.4, §3.1) ---------------------------------------
    // Groups connected clips into one connected storyline (gaps fill the holes).
    EditResult createStoryline(const std::vector<ObjectId>& connectedIds);
    // Replaces a connected storyline by its clips, each connected at its current time.
    EditResult breakApartStoryline(ObjectId storylineId);
    // Option-Cmd-Up: primary clips become connected clips over gaps (no ripple).
    EditResult liftFromStoryline(const std::vector<ObjectId>& primaryIds);
    // Option-Cmd-Down: a connected clip overwrites the primary storyline at its position.
    EditResult overwriteToPrimary(ObjectId connectedId);
    // Splits a clip's audio into its own connected clip below (enables J/L split edits).
    EditResult detachAudio(ObjectId id);

    // ---- retiming, transitions, effects, titles (Phase 2) -------------------------
    // Constant speed (1 = 100 %, 1/2 = 50 %, 0 = freeze, -1 = reverse). Keeps the clip's
    // media range; the timeline duration scales (ripple). Removes a speed ramp.
    EditResult setSpeed(ObjectId id, Rational speed);
    // Preserve Pitch for a media clip's retimed audio (Clip::preservePitch).
    EditResult setPreservePitch(ObjectId id, bool on);
    // ---- speed ramps (variable speed) ----
    // Splits the speed segment under clip-local time `localAt` in two (same speed, so the
    // picture is unchanged). A constant-speed clip first becomes a one-segment ramp.
    // Reverse clips cannot be ramped.
    EditResult addSpeedSegment(ObjectId id, Ticks localAt);
    // Sets the speed (>= 0, <= 20) of segment `index` (counted among the segments visible
    // in the clip, which is how speedSegments() lists them). Forward -> forward keeps the
    // segment's media: its length scales by old/new speed, rounded to whole timeline
    // frames, and later segments and the clip end move (ripple). To or from a hold (0) the
    // segment keeps its length; the media after it shifts, and the clip end is trimmed
    // back if it would run past the media.
    EditResult setSegmentSpeed(ObjectId id, size_t index, Rational speed);
    // Speed Ramp to `target` (0 = to a stop, 1/2, 2, ...): the clip's media is divided into
    // `steps` equal parts played at speeds stepping from 100 % towards the target (the
    // midpoints 1 + (target - 1)(2k + 1) / (2 steps)), each a whole number of frames.
    EditResult speedRampTo(ObjectId id, Rational target, int steps = 4);
    // The speed segments covering the clip's visible range [start, end): local begin/end
    // (clamped to the clip) and speed. A constant-speed clip has one.
    struct SegmentView {
        Ticks begin = 0, end = 0;
        Rational speed{1, 1};
    };
    static std::vector<SegmentView> speedSegments(const Clip& c);
    // Transition of duration d on the edit after `leftId` (0 removes it). Needs handles.
    EditResult setTransition(ObjectId leftId, Ticks d, const std::string& type = "cross-dissolve");
    EditResult setEffects(ObjectId id, std::vector<Effect> effects);
    EditResult setAudioEffects(ObjectId id, std::vector<Effect> effects);  // media clips only
    EditResult setTitle(ObjectId id, const TitleSettings& t);
    Clip makeTitle(const std::string& text, Ticks duration);
    EditResult duplicateAfter(ObjectId id);              // copy placed right after original
    // Copy / paste (Cmd+C / Cmd+V / Option+V). copyClips returns copies of the clips in
    // timeline order; clips connected to a copied clip travel with it (and are not listed
    // again). pasteInsert inserts them one after another into the primary storyline at `at`
    // (Cmd+V); pasteConnected connects them at `at`, keeping their relative timing (Option+V).
    // Pasted clips get new ids. Gaps are not copied.
    std::vector<Clip> copyClips(const std::vector<ObjectId>& ids) const;
    EditResult pasteInsert(std::vector<Clip> clips, Ticks at);
    EditResult pasteConnected(std::vector<Clip> clips, Ticks at);

    // ---- compound clips (§3.2) ----------------------------------------------------
    // Option-G. From a contiguous range of storyline items of this sequence's primary
    // storyline (their connected clips go inside), or else from connected clips (kept at
    // their exact positions and lanes above a gap inside). Adds a definition to the
    // project; the new compound clip has the id returned in *newClipId (optional).
    EditResult createCompound(const std::vector<ObjectId>& ids, const std::string& name = "Compound Clip",
                              ObjectId* newClipId = nullptr);
    // Shift-Cmd-G on a compound clip: replaces it by the visible part of its contents (the
    // clip's start/duration window) at the same position. The definition is kept.
    EditResult breakApartCompound(ObjectId id);
    // Shift-Cmd-G for whatever is selected: storyline or compound clip.
    EditResult breakApart(ObjectId id);
    // Gives this instance its own copy of the definition (further edits affect only it).
    EditResult referenceNewParentClip(ObjectId id);

    // ---- multicam clips (§3.4) ------------------------------------------------------
    // Adds `def` to the project's multicam definitions and inserts a multicam clip of its
    // whole duration at `at` (like Insert, W). The clip shows the first angle with video
    // and plays the first angle with audio.
    EditResult createMulticam(Multicam def, Ticks at, ObjectId* newClipId = nullptr);
    Clip makeMulticamClip(const Multicam& def);
    // Switches the active angle(s) of a whole multicam clip (FCP: Option-click / Option-1..9).
    EditResult switchAngle(ObjectId clipId, ObjectId angleId, AngleSwitch which = AngleSwitch::Both);
    // Cut and switch (FCP: click / 1..9 while the playhead is over the clip): blades the
    // clip at the start of the frame containing timeline time `at` and switches the part from
    // there on. At the clip's first frame it only switches. Fails if the angle is already the
    // active one.
    EditResult cutAndSwitchAngle(ObjectId clipId, Ticks at, ObjectId angleId, AngleSwitch which = AngleSwitch::Both);

    // ---- markers ---------------------------------------------------------------
    EditResult addMarker(Ticks at, std::string name);
    EditResult removeMarker(ObjectId id);

    // Re-validates derived state after any edit (transitions shortened/removed when their
    // clips or handles changed). Document::edit calls this after every operation.
    void finish() { sanitizeTransitions(seq_.primary); }

    // Verifies structural invariants (used by tests and debug builds).
    std::string validate() const;

private:
    struct Located {
        std::vector<Clip>* container = nullptr;  // vector holding the clip
        size_t index = 0;
        Clip* parent = nullptr;                  // owner clip if anchored / spine item
        bool inSpine = false;                    // part of a magnetic storyline container
    };
    std::optional<Located> locate(ObjectId id);
    Clip* clipById(ObjectId id);

    void normalizePrimary();                     // merge/remove zero gaps, trailing gaps
    void sanitizeTransitions(std::vector<Clip>& v);
    // Split primary item at absolute time t (t strictly inside). Returns index of right half.
    int splitPrimaryAt(Ticks t);
    // Split a clip into two at local time `localT`, distributing anchored clips.
    std::pair<Clip, Clip> splitClip(const Clip& c, Ticks localT);
    // Attach a connected clip so its first frame lands at absolute time t.
    void attachAt(Clip child, Ticks t, bool avoidCollisions);
    int freeLane(Ticks absStart, Ticks dur, int desiredLane, ObjectId ignoreId) const;
    MediaLimits limitsOf(const Clip& c) const;
    bool fitsMedia(const Clip& c) const;  // media span (incl. retiming) within the source
    void collectAbsolute(const Clip& c, Ticks absStart, std::vector<std::pair<Clip, Ticks>>& out) const;
    // Refuses clips whose compound instances would make this compound contain itself.
    EditResult checkNesting(const Clip& c) const;

    // Speed ramp of a clip trimmed to its visible range (first segment begins at start).
    void normalizeRamp(Clip& c) const;

    Sequence& seq_;
    ObjectId& nextId_;
    LimitsFn limits_;
    CompoundMap* compounds_ = nullptr;
    MulticamMap* multicams_ = nullptr;
};

inline Ticks compoundDuration(const Sequence& def) { return sequenceDuration(def); }

// Snapshot-based undo/redo for a Sequence.
class EditHistory {
public:
    explicit EditHistory(size_t maxDepth = 200) : max_(maxDepth) {}
    // Record the state BEFORE a mutation.
    void push(const Sequence& before, std::string label);
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    std::string undoLabel() const { return undo_.empty() ? "" : undo_.back().second; }
    std::string redoLabel() const { return redo_.empty() ? "" : redo_.back().second; }
    bool undo(Sequence& current);
    bool redo(Sequence& current);
    void clear() { undo_.clear(); redo_.clear(); }

private:
    size_t max_;
    std::vector<std::pair<Sequence, std::string>> undo_, redo_;
};

}  // namespace vela
