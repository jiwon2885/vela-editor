// Video stabilization ("stabilize" effect): an analysis pass estimates the global motion
// between consecutive frames of a clip's media; rendering smooths the resulting camera
// path and moves each frame by the difference (translate + rotate, zoom to hide borders).
//
// Own implementation (no FFmpeg vidstab/deshake): phase correlation (FFT cross-power
// spectrum, sub-pixel parabolic peak) on a low-resolution grey copy, first globally on a
// centre square, then on a grid of blocks around the global shift; a weighted least-squares
// fit of translation + small rotation to the block displacements (outliers rejected).
//
// Units: translations are fractions of the frame HEIGHT on both axes (+x right, +y down,
// image coordinates), so data does not depend on the decode resolution; angles are radians
// (positive = clockwise on screen, i.e. counter-clockwise in y-down image coordinates).
//
// The per-frame motion is stored in Effect::data (compact JSON with base64 int16 values,
// ~8 characters per frame), indexed by media time: data frame n is the media frame shown
// at `start + n / rate`. Frames outside the analysed range are not corrected (identity).
#pragma once

#include "vela/core/Model.h"
#include "vela/media/Media.h"

#include <functional>
#include <string>
#include <vector>

namespace vela {

// Motion of frame n relative to frame n-1: content at p in frame n-1 is at
// c + R(da) (p - c) + (dx, dy) in frame n (c = frame centre). motion[0] is zero.
struct FrameMotion {
    double dx = 0, dy = 0, da = 0;
};

struct StabilizeData {
    ObjectId assetId = 0;     // asset the analysis was made for
    FrameRate rate{30, 1};    // media frame rate used for indexing
    Ticks start = 0;          // media time of data frame 0 (frame-aligned)
    double aspect = 16.0 / 9.0;  // analysed picture width / height
    std::vector<FrameMotion> motion;
    Ticks end() const { return start + rate.frameToTicks(int64_t(motion.size())); }
    // Data frame shown at media time t, or -1 outside the analysed range.
    int64_t frameAt(Ticks mediaTime) const;
};

// Quantised to the stored precision (1/8192 frame height, 1e-5 rad), so a parsed copy
// renders exactly like the original.
std::string stabilizeDataToString(const StabilizeData& d);
bool parseStabilizeData(const std::string& s, StabilizeData& out);

// ---- Analysis ---------------------------------------------------------------------------
struct GrayImage {
    int width = 0, height = 0;
    std::vector<float> px;  // luma 0..1, row-major
};
GrayImage toGray(const Image& rgba);
// Motion of `cur` relative to `prev` (same size). `confidence` (0..1) is the normalised
// phase-correlation peak; below ~0.03 the frames share no usable texture (motion 0).
FrameMotion estimateMotion(const GrayImage& prev, const GrayImage& cur, bool rotation = true, double* confidence = nullptr);

// Analysis frames fit inside this box (keeps the cost per frame small and fixed).
inline constexpr int kStabilizeAnalysisSize = 256;

// Analyses consecutive in-memory frames (all the same size) at `rate` from media time
// `start` (tests and callers that already have frames).
StabilizeData analyzeFrames(const std::vector<Image>& frames, FrameRate rate, Ticks start, ObjectId assetId = 0);

struct StabilizeAnalysisResult {
    bool ok = false;
    bool cancelled = false;
    std::string error;
    StabilizeData data;
    std::string encoded;  // stabilizeDataToString(data)
};
// Decodes `utf8Path` (own decoder, software) over the media range at low resolution and
// estimates the per-frame motion. progress(0..1) after every frame; returning false
// cancels. The range is clamped to the media and aligned to frames.
StabilizeAnalysisResult analyzeStabilization(const std::string& utf8Path, ObjectId assetId, TimeRange mediaRange,
                                             const std::function<bool(double)>& progress = {});

// ---- Rendering --------------------------------------------------------------------------
struct StabilizeParams {
    double smoothness = 0.5;  // 0..1: Gaussian path smoothing, sigma = smoothness * 2 s
    double zoom = 0;          // extra zoom (0..1 = +0..100 %)
    bool autoZoom = true;     // zoom just enough that no frame shows a border
    bool rotation = true;     // also correct rotation
};
// Correction for one frame: the picture is moved by (dx, dy) (frame heights), rotated by
// da about the centre and scaled by `zoom` (output = c + zoom * (R(da)(p - c) + d)).
struct StabilizeCorrection {
    double dx = 0, dy = 0, da = 0, zoom = 1;
    bool identity() const { return dx == 0 && dy == 0 && da == 0 && zoom == 1; }
};
// Correction at media time t for a picture of the given aspect (width / height); identity
// outside the analysed range or for unreadable data. Cached per (data, parameters).
StabilizeCorrection stabilizeCorrectionAt(const std::string& data, const StabilizeParams& p, Ticks mediaTime,
                                          double aspect);
// Warps `img` in place (bilinear; uncovered pixels become transparent).
void applyStabilization(Image& img, const std::string& data, const StabilizeParams& p, Ticks mediaTime);

}  // namespace vela
