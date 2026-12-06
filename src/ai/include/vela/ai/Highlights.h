// Highlights and vertical "Shorts" (plain signal analysis, no ML).
//
// Scoring: the sequence is cut into fixed windows (default 5 s). Each window gets
//   audio  - speech/audio activity: share of 20 ms windows above -35 dBFS, plus level
//   motion - mean low-resolution frame difference of the rendered timeline (4 fps)
//   scene  - number of scene changes inside the window
// each normalised to the best window, then weighted (0.5 / 0.3 / 0.2).
// The best windows up to the target duration are kept in chronological order.
//
// Reframing: each kept video clip is scaled to fill the vertical frame and its
// horizontal position follows the subject: a motion centroid (frame differencing at
// 96x54) with a saliency fallback (deviation from mean luma) when nothing moves,
// smoothed forward-backward and speed-limited, written as positionX keyframes.
#pragma once

#include "vela/ai/Audio.h"
#include "vela/core/Timeline.h"
#include "vela/media/Media.h"

#include <string>
#include <vector>

namespace vela::ai {

struct ShortOptions {
    double targetSeconds = 30;
    double segmentSeconds = 5;
    int width = 1080;
    int height = 1920;
    bool reframe = true;
    double analysisFps = 4;   // timeline sampling for motion/scene scores
    double trackFps = 5;      // reframing samples (keyframes) per second
    double audioWeight = 0.5, motionWeight = 0.3, sceneWeight = 0.2;
};

struct WindowScore {
    TimeRange range;
    double audio = 0, motion = 0, scene = 0, total = 0;
};

std::vector<WindowScore> scoreSequence(const Project& project, const Sequence& seq, const ShortOptions& opt,
                                       const ProgressFn& progress = {}, bool* cancelled = nullptr);

// Picks the highest-scoring windows up to `target` (the last one is shortened to fit),
// returned in chronological order with touching ranges merged. `frame` aligns the ends.
std::vector<TimeRange> pickHighlights(const std::vector<WindowScore>& windows, Ticks target, Ticks frame);

// ---- subject tracking / reframing -------------------------------------------------
// Horizontal subject centre in 0..1 for `cur` (motion against `prev` when given and
// something moves, else saliency); `fallback` for flat pictures.
double subjectCentroidX(const Image* prev, const Image& cur, double fallback = 0.5);
// Zero-phase exponential smoothing followed by a per-sample speed limit.
std::vector<double> smoothTrack(const std::vector<double>& xs, double alpha = 0.35, double maxStep = 0.04);
// Display aspect (width / height) of a video, honouring pixel aspect and rotation.
double displayAspect(const MediaInfo& info);
// Magnification over "fit" that makes a picture of `srcAspect` fill dstW x dstH.
double fillScale(double srcAspect, int dstW, int dstH);
// positionX (units of output width) that centres source x `cx` (0..1) when the picture is
// fitted and then magnified by `scale`; clamped so the frame stays covered.
double reframePositionX(double cx, double srcAspect, int dstW, int dstH, double scale);

struct TrackSample {
    Ticks local = 0;  // clip-local time
    double x = 0.5;   // smoothed subject centre 0..1
};
// Samples a media clip at `fps` over its local range.
std::vector<TrackSample> trackClip(const Project& project, const Clip& clip, double fps, const ProgressFn& progress = {},
                                   bool* cancelled = nullptr);

struct ShortResult {
    bool ok = false;
    bool cancelled = false;
    std::string error;
    Sequence sequence;                 // ids are placeholders: call assignFreshIds before adding
    std::vector<TimeRange> segments;   // source timeline ranges used
    int reframedClips = 0;
};
// Builds the vertical sequence from `source` (a copy with everything outside the chosen
// segments ripple-deleted, so effects, titles and retiming carry over).
ShortResult createShort(const Project& project, const Sequence& source, const ShortOptions& opt,
                        const ProgressFn& progress = {});

// Gives the sequence, its clips and markers new ids from `project` (call on the thread
// that owns the project, before adding the sequence to it).
void assignFreshIds(Project& project, Sequence& seq);

// Media limits for Timeline edits outside the app (same rule as Document::limitsFor).
LimitsFn limitsFromProject(const Project& project);

}  // namespace vela::ai
