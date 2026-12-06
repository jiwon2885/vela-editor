// Loudness measurement (EBU R128 / ITU-R BS.1770 via libebur128) and normalization.
//
// Integrated loudness is gated (absolute -70 LUFS, relative -10 LU). The peak used for
// the ceiling is the sample peak of the rendered mix (not an oversampled true peak), so
// the ceiling (default -1 dBFS) is approximate for intersample peaks.
#pragma once

#include "vela/ai/Audio.h"
#include "vela/core/Timeline.h"

#include <cmath>
#include <set>
#include <string>
#include <vector>

namespace vela::ai {

struct LoudnessResult {
    bool ok = false;
    bool cancelled = false;
    std::string error;
    double integratedLufs = -HUGE_VAL;  // -inf for silence
    double loudnessRangeLu = 0;
    double samplePeakDb = -HUGE_VAL;    // max over channels, dBFS
    double seconds = 0;                 // analysed duration
    bool silent() const { return !(integratedLufs > -70.0); }
};

// Interleaved float samples.
LoudnessResult measureLoudness(const float* interleaved, size_t frames, int channels, int sampleRate);

// The rendered mix of `seq` at 48 kHz in its channel count (at most 2). When `only` is
// given, only those clips are audible (the rest are muted for the measurement).
LoudnessResult measureSequenceLoudness(const Project& project, const Sequence& seq,
                                       const std::set<ObjectId>* only = nullptr, const ProgressFn& progress = {});

// A media file's audio (48 kHz stereo, like the mixer).
LoudnessResult measureFileLoudness(const std::string& utf8Path, const ProgressFn& progress = {});

struct GainPlan {
    double gainDb = 0;        // gain to apply
    bool peakLimited = false; // the peak ceiling reduced the gain below the loudness target
    double expectedLufs = 0;  // loudness after applying the gain
};
// Gain that moves `measured` to `targetLufs` without pushing the sample peak above
// `peakCeilingDb`.
GainPlan normalizationGain(const LoudnessResult& measured, double targetLufs, double peakCeilingDb = -1.0);

// Adds `gainDb` to the volume of each clip (static volume and every volume keyframe).
// Call inside one Document::edit.
EditResult applyGainDb(Timeline& tl, const std::vector<ObjectId>& ids, double gainDb);

}  // namespace vela::ai
