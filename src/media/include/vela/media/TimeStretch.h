// Pitch-preserving time stretching (WSOLA: waveform-similarity overlap-add). No Qt.
//
// Output is built from overlapping frames of the source (periodic Hann window, 50 %
// overlap, so the windows sum to exactly 1). Frame k covers output samples
// [k*H, k*H + N) and is centred on output sample c = k*H + H; its nominal source start is
// map(c) - H, so the output stays centred on the mapped source position (no content
// latency). Each frame may move by up to +/-D samples from its nominal start: the shift
// that best continues the previous frame (normalised cross-correlation of the overlap
// with the previous frame's natural continuation, channels summed so every channel
// splices at the same point) wins, with a tiny preference for small shifts. A shift that
// would leave source samples unused beyond the nominal frame advance is penalised when
// the skipped samples are louder than the overlap (so short transients, e.g. a plosive or
// a drum hit, are not jumped over at speeds up to 2x).
//
// Position bound (no drift): the shift is bounded, so output sample j carries source
// content from within |1 - speed| * H + D source samples of map(j), i.e. within
// |1/speed - 1| * H + D/speed output samples, the worst case occurring at frame edges
// where the window weight is small. Nothing accumulates.
//
// At 48 kHz: N = 1024 (21.3 ms), H = 512, D = 384 (8 ms); other rates scale.
// Above ~4x the frames no longer overlap in the source: the result is grain skipping
// (still pitch-correct, increasingly choppy), with no separate algorithm.
//
// Determinism: every decision depends only on the frame index, the mapping and the
// source samples, so the output does not depend on how render() calls are chunked.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace vela {

class TimeStretcher {
public:
    // Fills `out` (interleaved, channels wide) with source samples [pos, pos + frames).
    // While the mapping moves forward, requests are contiguous and increasing (each one
    // starts where the previous ended), so a decoder or a mixer can stream. After a
    // jump backwards or more than one second forwards, a request starts elsewhere.
    using Source = std::function<void(int64_t pos, int frames, float* out)>;
    // Source position (whole samples) of output sample j, counted from the anchor (j may
    // be negative for the first frame). Must be non-decreasing in j.
    using Map = std::function<int64_t(int64_t j)>;

    TimeStretcher(int sampleRate, int channels);

    int frameLength() const { return n_; }   // N
    int hop() const { return h_; }           // H = N / 2
    int searchRadius() const { return d_; }  // D
    int channels() const { return ch_; }

    // Re-anchors: the next render() produces output sample 0 (centred on map(0)).
    void reset();
    // Renders the next `frames` output samples (interleaved).
    void render(const Map& map, const Source& source, int frames, float* out);
    // Output samples produced since the anchor.
    int64_t position() const { return pos_; }
    // End of the source samples requested so far (after reset: nothing requested yet).
    int64_t sourceEnd() const { return srcHi_; }
    // Shift (samples) chosen for the most recent frame (diagnostics and tests).
    int lastShift() const { return lastShift_; }

private:
    void synthesizeFrame(const Map& map, const Source& source);
    void ensureSource(int64_t r0, int64_t r1, const Source& source);
    int bestShift(int64_t nominal, int64_t target, int64_t gapStart);

    int rate_, ch_, n_, h_, d_;
    std::vector<float> window_;
    int64_t nextFrame_ = -1;
    int64_t prevStart_ = 0;
    int64_t prevNominal_ = 0;
    bool havePrev_ = false;
    std::vector<float> tail_;          // second half of the previous frame, windowed
    std::vector<float> ready_;         // finished output samples not yet returned
    size_t readyPos_ = 0;              // first unread frame in ready_
    int64_t pos_ = 0;
    int lastShift_ = 0;
    // Source window [srcLo_, srcHi_) (interleaved) and its channel sum.
    std::vector<float> src_, mono_;
    std::vector<double> energy_;       // prefix sums of mono_ squared (per frame)
    int64_t srcLo_ = 0, srcHi_ = 0;
    bool srcValid_ = false;
    std::vector<float> fetch_;
};

// Push-mode stretcher for a constant speed (input samples per output sample), e.g. 2.0
// plays twice as fast at the same pitch. Output sample j is centred on input sample
// speed * j: the content latency is zero (compensated internally); output is held back
// until inputLookahead() input samples beyond that position have arrived. In total
// round(inputFrames / speed) output frames are produced (after flush()). The output is
// identical however the input is chunked.
class StreamingTimeStretch {
public:
    StreamingTimeStretch(int sampleRate, int channels, double speed);
    // Appends the output that this input makes available.
    void process(const float* in, int frames, std::vector<float>& out);
    // End of input: appends the remaining output.
    void flush(std::vector<float>& out);
    int64_t inputLookahead() const;
    double speed() const { return speed_; }

private:
    int64_t mapOut(int64_t j) const;
    int64_t renderable() const;  // output samples that can be finished with the input so far
    void produce(int64_t upTo, std::vector<float>& out);

    TimeStretcher st_;
    double speed_;
    int ch_;
    std::vector<float> in_;  // input samples [inLo_, inHi_)
    int64_t inLo_ = 0, inHi_ = 0;
    bool ended_ = false;
};

}  // namespace vela
