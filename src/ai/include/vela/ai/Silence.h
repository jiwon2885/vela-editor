// Silence detection and "Remove Silence" (plain DSP, no ML).
//
// The audio is cut into short windows (default 20 ms); a window is silent when its RMS
// level is below the threshold (default -40 dBFS). Runs of silent windows of at least
// `minDuration` become removal candidates, shrunk by `padding` on each side so speech
// edges are kept (no padding is kept at the very start/end of the analysed range).
#pragma once

#include "vela/ai/Audio.h"
#include "vela/core/Timeline.h"

#include <string>
#include <vector>

namespace vela::ai {

struct SilenceOptions {
    double thresholdDb = -40.0;  // RMS level below which a window counts as silent
    double minDuration = 0.6;    // seconds of continuous silence required
    double padding = 0.1;        // seconds kept at each side of a removed range
    double window = 0.02;        // analysis window, seconds
    int sampleRate = 16000;      // analysis rate (mono)
};

// RMS level in dBFS of each consecutive window of `windowSamples` mono samples
// (the last partial window is included). Digital silence reports -120 dB.
std::vector<double> windowLevelsDb(const float* mono, size_t n, int windowSamples);

// Pure core: given per-window levels, returns the ranges to remove relative to
// `origin` (ticks of window 0), before frame alignment. `totalTicks` bounds the result
// and marks the end of the analysed range (no padding is kept at either end).
std::vector<TimeRange> silentRangesFromLevels(const std::vector<double>& levelsDb, Ticks windowTicks, Ticks origin,
                                              Ticks totalTicks, const SilenceOptions& opt);

// Snaps ranges inward to whole frames (start rounded up, end rounded down) and drops
// ranges shorter than one frame.
std::vector<TimeRange> alignToFrames(const std::vector<TimeRange>& ranges, const FrameRate& rate);

// Mono samples at `rate` (sample 0 = time 0).
std::vector<TimeRange> detectSilenceInSamples(const float* mono, size_t n, int rate, const SilenceOptions& opt);

// Timeline audio of the whole sequence (rendered with AudioMixer). Ranges are in
// timeline time and frame-aligned to the sequence rate. `cancelled` is set when the
// progress callback stopped the job.
std::vector<TimeRange> detectSilence(const Project& project, const Sequence& seq, const SilenceOptions& opt,
                                     const ProgressFn& progress = {}, bool* cancelled = nullptr);

// One media file (source-local time, aligned to the file's frame rate).
std::vector<TimeRange> detectSilenceInFile(const std::string& utf8Path, const SilenceOptions& opt,
                                           std::string* error = nullptr, const ProgressFn& progress = {});

struct RangeSummary {
    int count = 0;
    Ticks total = 0;
};
RangeSummary summarizeRanges(const std::vector<TimeRange>& ranges);

// Ripple-deletes the ranges from the primary storyline, last to first, so earlier
// ranges keep their positions. Call inside one Document::edit for a single undo step.
EditResult removeRanges(Timeline& tl, std::vector<TimeRange> ranges, RangeSummary* removed = nullptr);

}  // namespace vela::ai
