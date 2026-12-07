// What the playback transport plays at a given rate (J/K/L shuttle, setRate). No Qt.
//
// Output sample j (counted from start()) plays the timeline around sample
// timelineSampleAt(j) = start + rate * j, so a player that knows how many output samples
// have been heard knows the timeline position being heard (A/V clock).
//
//  rate == 1          Normal: the timeline mix itself (AudioMixer::mix, sequential).
//  0 < rate <= 4      Stretch: the sequential timeline mix, time-stretched by WSOLA
//                     (TimeStretcher) to the rate: normal pitch, speech intelligible.
//  rate > 4           Scrub: 70 ms Hann-windowed grains (50 % overlap), each mixed at the
//                     current position and played at 1x: pitch-correct "where am I" audio.
//  rate < 0           Reverse: the same grains with their content reversed. At -1x this
//                     is exactly the reversed timeline audio (windows sum to 1); up to -4x
//                     the grains come from a cache filled backwards in 1 s blocks, faster
//                     reverse mixes each grain on its own.
// Scrub grains and reverse blocks are random-access mixes: clip effect chains are primed
// with at most kScrubPreroll samples there (AudioMixer::setPrerollLimit), so a heavy
// effect chain does not cost seconds of processing per grain.
#pragma once

#include "vela/media/Render.h"
#include "vela/media/TimeStretch.h"

#include <cstdint>
#include <vector>

namespace vela {

class TransportAudio {
public:
    enum class Mode { Normal, Stretch, Scrub, Reverse };
    static constexpr double kMaxStretchRate = 4.0;

    explicit TransportAudio(int sampleRate = 48000, int channels = 2);

    // Starts a play session at timeline sample `startSample` (rate != 0; negative = reverse).
    void start(int64_t startSample, double rate);
    // The timeline was edited: cached mixed audio (reverse blocks) is dropped.
    void invalidate();
    // Renders the next `frames` output samples (interleaved).
    void render(AudioMixer& mixer, const Project& project, const Sequence& seq, int frames, float* out);

    Mode mode() const { return mode_; }
    double rate() const { return rate_; }
    int64_t produced() const { return produced_; }
    int64_t timelineSampleAt(int64_t outSample) const;
    int grainLength() const { return 2 * grainHop_; }
    // Effect pre-roll (samples) for random-access grain/block mixes.
    int scrubPreroll() const { return rateHz_ / 20; }

    static Mode modeFor(double rate);

private:
    void grain(AudioMixer& mixer, const Project& project, const Sequence& seq);
    void fetchCached(AudioMixer& mixer, const Project& project, const Sequence& seq, int64_t pos, int n, float* out);

    int rateHz_, ch_;
    Mode mode_ = Mode::Normal;
    double rate_ = 1.0;
    int64_t start_ = 0;
    int64_t produced_ = 0;
    TimeStretcher stretch_;
    // Grains: grain k covers output [k*hop - hop, k*hop + hop), centred on output k*hop.
    int grainHop_;
    std::vector<float> window_, grainBuf_, tail_, ready_;
    size_t readyPos_ = 0;
    int64_t nextGrain_ = 0;
    // Reverse cache: mixed timeline samples [cacheLo_, cacheHi_).
    std::vector<float> cache_;
    int64_t cacheLo_ = 0, cacheHi_ = 0;
    bool cacheValid_ = false;
};

}  // namespace vela
