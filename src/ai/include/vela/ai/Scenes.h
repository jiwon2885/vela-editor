// Scene-cut detection (plain image analysis, no ML).
//
// Frames are decoded sequentially at a small size (default 64x36). The difference between
// consecutive frames combines the mean absolute RGB difference with a luma-histogram
// chi-square distance (robust to motion), both in 0..1. A frame starts a new scene when
//   - its difference exceeds an absolute minimum (default 0.12), and
//   - it is `adaptiveFactor` times above the median difference around it (adapts to
//     shaky or noisy footage), and
//   - the change persists: the frame after it also differs from the frame before it
//     (rejects single-frame flashes), and
//   - at least `minSceneSeconds` passed since the previous cut.
#pragma once

#include "vela/ai/Audio.h"
#include "vela/core/Timeline.h"
#include "vela/media/Media.h"

#include <string>
#include <vector>

namespace vela::ai {

struct SceneOptions {
    int analysisWidth = 64;
    int analysisHeight = 36;
    double minDifference = 0.12;
    double adaptiveFactor = 3.0;
    int medianWindow = 15;         // frames on each side for the adaptive median
    double minSceneSeconds = 0.5;
};

// Difference of two equally sized RGBA images in 0..1 (0 = identical).
double frameDifference(const Image& a, const Image& b);

// Pure core. diffs[i] = difference between frame i-1 and frame i (diffs[0] unused);
// skipDiffs[i] = difference between frame i-1 and frame i+1 (persistence check; use a
// value >= diffs[i] when unknown). Returns the indices of frames that start a new scene.
std::vector<size_t> pickSceneCuts(const std::vector<double>& diffs, const std::vector<double>& skipDiffs,
                                  double fps, const SceneOptions& opt);

struct SceneResult {
    bool ok = false;
    bool cancelled = false;
    std::string error;
    std::vector<Ticks> cuts;      // source-local times of the first frame of each new scene
    std::vector<double> scores;   // per analysed frame difference (diagnostics, CLI)
    int64_t framesAnalysed = 0;
};

// Analyses `range` of a media file (source-local; duration 0 = whole file).
SceneResult detectSceneCuts(const std::string& utf8Path, const SceneOptions& opt = {}, TimeRange range = {0, 0},
                            const ProgressFn& progress = {});

// Timeline time at which media time `media` of clip `id` appears; nullopt when the clip
// does not show that media time (outside its range, freeze frame).
std::optional<Ticks> timelineTimeForMedia(const Timeline& tl, ObjectId id, Ticks media);

// Blades clip `id` at every cut (media times) that falls strictly inside it. Call inside
// one Document::edit. `applied` receives the number of cuts made.
EditResult applySceneCuts(Timeline& tl, ObjectId id, const std::vector<Ticks>& mediaCuts, int* applied = nullptr);

}  // namespace vela::ai
