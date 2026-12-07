// Multicam angle synchronisation (fcp-behavior.md §3.4): by clip start, by start timecode,
// or by audio (normalised cross-correlation computed with an FFT). No Qt.
#pragma once

#include "vela/core/Model.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace vela {

struct LagEstimate {
    bool ok = false;
    int64_t lag = 0;     // samples: b[n] ~ a[n - lag] (b is a delayed by `lag`)
    double score = 0;    // normalised correlation at the peak (-1..1; ~1 = identical)
    double runnerUp = 0; // best score at least 0.1 s (or 50 samples) away from the peak
};

// Normalised cross-correlation of b against a (both mean-removed), evaluated for every
// lag in [-maxLag, maxLag] whose overlap is at least `minOverlap` samples:
//   r(L) = sum_n b[n] a[n-L] / sqrt(sum b[n]^2 * sum a[n-L]^2)   (sums over the overlap)
// The numerator for all lags comes from one zero-padded radix-2 FFT product; the overlap
// energies from prefix sums. Returns the lag with the highest r.
LagEstimate estimateLag(const std::vector<float>& a, const std::vector<float>& b, int64_t maxLag, int64_t minOverlap);

struct SyncOptions {
    int sampleRate = 4000;         // analysis rate (mono); 0.25 ms resolution
    double maxLagSeconds = 60;     // search window: angles start within +-this of each other
    double windowSeconds = 120;    // audio compared after the lag window (from each file's start)
    double minOverlapSeconds = 2;  // lags with less common audio are ignored
};

struct SyncResult {
    bool ok = false;
    bool cancelled = false;
    std::string error;
    // offsets[i]: multicam time of asset i's local 0 relative to asset 0 (asset 0 = 0; may
    // be negative). buildMulticam normalises them.
    std::vector<Ticks> offsets;
    std::vector<double> confidence;  // per asset: peak score (1 for the reference, 0 = not synced)
    std::vector<std::string> notes;  // e.g. angles without audio, weak matches
};

// Each angle's audio is decoded at `sampleRate` (mono) and correlated with the first
// angle's. Angles without audio (or without a clear match) keep offset 0 and get a note.
SyncResult syncByAudio(const std::vector<const Asset*>& assets, const SyncOptions& opt = {},
                       const std::function<bool(double)>& progress = {});
// Start timecodes (MediaInfo::timecode at each asset's own frame rate): offset = timecode
// difference. Assets without a readable timecode keep 0 and get a note.
SyncResult syncByTimecode(const std::vector<const Asset*>& assets);

}  // namespace vela
