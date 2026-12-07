// Edit data model (UI-independent, non-destructive).
//
// The model mirrors the FCPXML story structure:
//   Sequence -> primary storyline (ordered, gap-free list of Clips)
//   Clip     -> may carry anchored (connected) Clips with lane != 0 and an
//               offset expressed in the PARENT's local time (parent.start based).
//   Clip of kind Storyline -> a connected storyline holding its own magnetic spine.
//   Clip of kind Compound  -> an instance of a shared compound definition
//               (Project::compounds); its local time is the compound's own time
//               (local 0 = the compound's first frame), like media time for a media clip.
// A connected clip is therefore pinned to a media frame of its parent:
//   timelineStart(child) = timelineStart(parent) + (child.offset - parent.start)
#pragma once

#include "vela/core/Time.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace vela {

using ObjectId = uint64_t;

struct MediaInfo {
    bool hasVideo = false;
    bool hasAudio = false;
    bool isStill = false;           // single image: unlimited duration
    Ticks duration = 0;             // container duration
    int width = 0;
    int height = 0;
    FrameRate frameRate{30, 1};
    bool variableFrameRate = false;
    Rational sampleAspect{1, 1};
    int rotation = 0;               // display rotation in degrees
    std::string videoCodec;
    std::string pixelFormat;
    int64_t videoBitrate = 0;
    int sampleRate = 0;
    int channels = 0;
    std::string audioCodec;
    std::string container;
    int64_t fileSize = 0;
};

struct Asset {
    ObjectId id = 0;
    std::string name;
    std::string path;          // absolute path (UTF-8)
    std::string relativePath;  // relative to the project file, if resolvable
    MediaInfo info;
    bool online = true;        // false if the file is missing (needs relink)
    TimeRange marked{0, 0};    // browser In/Out in source time (duration 0 = whole clip)
    // Optional proxy file (absolute, UTF-8): a lower-resolution copy of the video with the
    // same frame rate, duration and timestamps (local time 0 = the original's first frame).
    // Only the preview renderer uses it, and only when proxy preview is on; export and
    // audio always use `path`. Empty = no proxy. A missing proxy falls back to `path`.
    std::string proxyPath;
};

enum class ClipKind { Media, Gap, Storyline, Title, Compound };

// How a clip's picture combines with what lies below it (separable W3C compositing
// formulas, applied with straight alpha). Stable names are used in project files.
enum class BlendMode { Normal, Multiply, Screen, Overlay, Add, Darken, Lighten, Difference, SoftLight };
inline constexpr BlendMode kBlendModes[] = {BlendMode::Normal,  BlendMode::Multiply, BlendMode::Screen,
                                            BlendMode::Overlay, BlendMode::Add,      BlendMode::Darken,
                                            BlendMode::Lighten, BlendMode::Difference, BlendMode::SoftLight};
const char* blendModeName(BlendMode m);      // "normal", "multiply", ... (file format id)
const char* blendModeLabel(BlendMode m);     // "Normal", "Soft Light", ... (UI)
BlendMode blendModeFromName(const std::string& s);  // unknown -> Normal

// ---- Animation --------------------------------------------------------------------
// Keyframe times are in the clip's *local* time (the same base as Clip::start), so
// trimming a clip never moves its animation relative to the picture.
enum class Interp { Linear, Hold, Ease };
struct Keyframe {
    Ticks t = 0;
    double v = 0;
    Interp interp = Interp::Linear;  // interpolation towards the NEXT keyframe
    bool operator==(const Keyframe&) const = default;
};
// Value of a keyframed parameter at local time t; `base` when there are no keyframes.
double evalKeyframes(const std::vector<Keyframe>& keys, Ticks t, double base);

// Animatable clip properties (keys of ClipSettings::keyframes).
namespace prop {
inline constexpr const char* kOpacity = "opacity";
inline constexpr const char* kScale = "scale";
inline constexpr const char* kPositionX = "positionX";
inline constexpr const char* kPositionY = "positionY";
inline constexpr const char* kRotation = "rotation";
inline constexpr const char* kVolumeDb = "volumeDb";
}  // namespace prop

// A video/audio effect instance: `type` names a registered effect (see media/Effects.h);
// parameters are animatable scalars.
struct EffectParam {
    double value = 0;
    std::vector<Keyframe> keys;
    double at(Ticks t) const { return evalKeyframes(keys, t, value); }
    bool operator==(const EffectParam&) const = default;
};
struct Effect {
    std::string type;
    bool enabled = true;
    std::map<std::string, EffectParam> params;
    std::string data;  // non-numeric payload (e.g. LUT file path)
    double param(const std::string& name, Ticks t, double fallback) const {
        auto it = params.find(name);
        return it == params.end() ? fallback : it->second.at(t);
    }
    bool operator==(const Effect&) const = default;
};

// Title in/out animation presets, applied at render time from the clip-local time (see
// media/Render.h titleAnimationAt). Stable names are used in project files.
enum class TextAnimation { None, Fade, SlideUp, SlideLeft, Scale, Typewriter };
inline constexpr TextAnimation kTextAnimations[] = {TextAnimation::None,      TextAnimation::Fade,
                                                    TextAnimation::SlideUp,   TextAnimation::SlideLeft,
                                                    TextAnimation::Scale,     TextAnimation::Typewriter};
const char* textAnimationName(TextAnimation a);   // "none", "fade", "slide-up", ... (file format id)
const char* textAnimationLabel(TextAnimation a);  // "None", "Slide Up", ... (UI)
TextAnimation textAnimationFromName(const std::string& s);  // unknown -> None

struct TitleSettings {
    std::string text = "Title";
    std::string font = "";       // family; empty = default sans-serif
    double size = 0.08;          // font size relative to frame height
    uint32_t color = 0xFFFFFFFF; // ARGB
    double outline = 0;          // outline width relative to font size (0..0.3)
    uint32_t outlineColor = 0xFF000000;
    bool shadow = true;
    bool bold = true;
    int align = 1;               // 0 left, 1 centre, 2 right
    double x = 0.0, y = -0.35;   // anchor in normalised frame units (centre = 0,0; +y up)
    // Animation at the start (in) and end (out) of the clip; durations are clamped to the
    // clip duration at render time.
    TextAnimation animIn = TextAnimation::None;
    TextAnimation animOut = TextAnimation::None;
    Ticks animInDuration = kTicksPerSecond / 2;
    Ticks animOutDuration = kTicksPerSecond / 2;
    bool operator==(const TitleSettings&) const = default;
};

struct ClipSettings {
    bool enabled = true;
    bool videoEnabled = true;
    bool audioEnabled = true;
    double volumeDb = 0.0;     // audio gain
    double opacity = 1.0;      // 0..1
    // Transform (applied when compositing). Position in normalized frame units.
    double scale = 1.0;
    double positionX = 0.0;
    double positionY = 0.0;
    double rotationDeg = 0.0;
    // Audio fades at the clip edges (equal-power), in ticks.
    Ticks fadeIn = 0;
    Ticks fadeOut = 0;
    BlendMode blendMode = BlendMode::Normal;
    // Keyframes for the properties above (prop::k*); absent = constant value.
    std::map<std::string, std::vector<Keyframe>> keyframes;
    double animated(const char* name, double base, Ticks localT) const {
        auto it = keyframes.find(name);
        return it == keyframes.end() ? base : evalKeyframes(it->second, localT, base);
    }
    bool operator==(const ClipSettings&) const = default;
};

struct Clip {
    ObjectId id = 0;
    ClipKind kind = ClipKind::Media;
    ObjectId assetId = 0;      // Media only
    ObjectId compoundId = 0;   // Compound only: key of Project::compounds (shared definition)
    std::string name;

    int lane = 0;              // 0 = in a storyline; >0 above, <0 below (connected)
    Ticks offset = 0;          // connected: anchor time in the parent's local time
    Ticks start = 0;           // local/source time of the first visible frame
    Ticks duration = 0;

    ClipSettings settings;
    std::vector<Effect> effects;   // video effects, applied in order
    // Audio effects (media/AudioEffects.h), applied in order to the clip's decoded and
    // retimed audio before volume, fades and crossfades. Parameters use clip-local time.
    std::vector<Effect> audioEffects;
    TitleSettings title;           // ClipKind::Title only
    // Transition on the edit point AFTER this clip (to the next clip in its storyline),
    // centred on the cut; uses handle media from both clips. 0 = cut.
    Ticks transitionOut = 0;
    std::string transitionType = "cross-dissolve";
    // Retiming: media time = mediaAnchor + (local - retimeAnchor) * speed.
    // speed 1 = normal, 1/2 = 50 %, 0 = freeze frame, negative = reverse.
    // Identity (no retime) is speed 1 with mediaAnchor == retimeAnchor.
    Rational speed{1, 1};
    Ticks retimeAnchor = 0;
    Ticks mediaAnchor = 0;
    std::vector<Clip> anchored;  // connected clips/storylines (lane != 0)
    std::vector<Clip> spine;     // ClipKind::Storyline only: magnetic items (lane 0)

    bool isGap() const { return kind == ClipKind::Gap; }
    bool isStoryline() const { return kind == ClipKind::Storyline; }
    bool isTitle() const { return kind == ClipKind::Title; }
    bool isCompound() const { return kind == ClipKind::Compound; }
    bool isRetimed() const { return speed.num != speed.den || mediaAnchor != retimeAnchor; }
    Ticks end() const { return start + duration; }  // local end
    // Source media time shown at local time t (honours speed/reverse/freeze).
    Ticks mediaTime(Ticks local) const {
        if (speed.num == speed.den) return mediaAnchor + (local - retimeAnchor);
        return mediaAnchor + mulDivRound(local - retimeAnchor, speed.num, speed.den);
    }
    // Media range consumed by local range [start, end) (min/max over the mapping).
    TimeRange mediaSpan() const {
        Ticks a = mediaTime(start), b = mediaTime(end());
        return a <= b ? TimeRange{a, b - a} : TimeRange{b, a - b};
    }
    bool operator==(const Clip&) const = default;
};

struct VideoFormat {
    int width = 1920;
    int height = 1080;
    FrameRate frameRate{30, 1};
    bool operator==(const VideoFormat&) const = default;
};

struct Marker {
    ObjectId id = 0;
    Ticks time = 0;
    std::string name;
    bool operator==(const Marker&) const = default;
};

struct Sequence {
    ObjectId id = 0;
    std::string name = "Untitled";
    VideoFormat format;
    int audioSampleRate = 48000;
    int audioChannels = 2;
    std::vector<Clip> primary;  // primary storyline
    std::vector<Marker> markers;
    // Master bus: a peak limiter at -1 dBFS before the final hard clip (preview and export).
    bool masterLimiter = true;
    bool operator==(const Sequence&) const = default;
};

struct Project {
    // 2: effects, keyframes, titles, transitions, retime. 3: compound clips (written only
    // when the project has compound definitions, so other projects stay readable by v2 builds).
    static constexpr int kFormatVersion = 3;
    std::string name = "Untitled Project";
    std::map<ObjectId, Asset> assets;
    std::vector<Sequence> sequences;
    // Compound clip definitions, shared by every instance (ClipKind::Compound clips refer
    // to them by key). A definition is a Sequence whose id equals its key and whose name
    // is the compound's name; its primary storyline holds the contents in compound time.
    std::map<ObjectId, Sequence> compounds;
    ObjectId nextId = 1;

    ObjectId allocateId() { return nextId++; }
    const Asset* findAsset(ObjectId id) const {
        auto it = assets.find(id);
        return it == assets.end() ? nullptr : &it->second;
    }
    const Sequence* findCompound(ObjectId id) const {
        auto it = compounds.find(id);
        return it == compounds.end() ? nullptr : &it->second;
    }
};

}  // namespace vela
