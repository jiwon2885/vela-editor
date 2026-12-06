// Edit data model (UI-independent, non-destructive).
//
// The model mirrors the FCPXML story structure:
//   Sequence -> primary storyline (ordered, gap-free list of Clips)
//   Clip     -> may carry anchored (connected) Clips with lane != 0 and an
//               offset expressed in the PARENT's local time (parent.start based).
//   Clip of kind Storyline -> a connected storyline holding its own magnetic spine.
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
};

enum class ClipKind { Media, Gap, Storyline };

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
    bool operator==(const ClipSettings&) const = default;
};

struct Clip {
    ObjectId id = 0;
    ClipKind kind = ClipKind::Media;
    ObjectId assetId = 0;      // Media only
    std::string name;

    int lane = 0;              // 0 = in a storyline; >0 above, <0 below (connected)
    Ticks offset = 0;          // connected: anchor time in the parent's local time
    Ticks start = 0;           // local/source time of the first visible frame
    Ticks duration = 0;

    ClipSettings settings;
    std::vector<Clip> anchored;  // connected clips/storylines (lane != 0)
    std::vector<Clip> spine;     // ClipKind::Storyline only: magnetic items (lane 0)

    bool isGap() const { return kind == ClipKind::Gap; }
    bool isStoryline() const { return kind == ClipKind::Storyline; }
    Ticks end() const { return start + duration; }  // local end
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
    bool operator==(const Sequence&) const = default;
};

struct Project {
    static constexpr int kFormatVersion = 1;
    std::string name = "Untitled Project";
    std::map<ObjectId, Asset> assets;
    std::vector<Sequence> sequences;
    ObjectId nextId = 1;

    ObjectId allocateId() { return nextId++; }
    const Asset* findAsset(ObjectId id) const {
        auto it = assets.find(id);
        return it == assets.end() ? nullptr : &it->second;
    }
};

}  // namespace vela
