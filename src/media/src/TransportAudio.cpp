#include "vela/media/TransportAudio.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace vela {

TransportAudio::TransportAudio(int sampleRate, int channels)
    : rateHz_(std::max(1000, sampleRate)), ch_(std::max(1, channels)), stretch_(sampleRate, channels) {
    grainHop_ = std::max(64, int(std::lround(rateHz_ * 0.035)));  // 35 ms hop: 70 ms grains
    const int g = 2 * grainHop_;
    window_.resize(size_t(g));
    for (int i = 0; i < g; ++i) window_[size_t(i)] = float(0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / g));
    start(0, 1.0);
}

TransportAudio::Mode TransportAudio::modeFor(double rate) {
    if (rate == 1.0) return Mode::Normal;
    if (rate > 0 && rate <= kMaxStretchRate) return Mode::Stretch;
    if (rate > 0) return Mode::Scrub;
    return Mode::Reverse;
}

void TransportAudio::start(int64_t startSample, double rate) {
    if (!(rate != 0) || !std::isfinite(rate)) rate = 1.0;
    start_ = startSample;
    rate_ = rate;
    mode_ = modeFor(rate);
    produced_ = 0;
    stretch_.reset();
    tail_.assign(size_t(grainHop_) * size_t(ch_), 0.0f);
    ready_.clear();
    readyPos_ = 0;
    nextGrain_ = 0;
    cacheValid_ = false;
    cache_.clear();
}

void TransportAudio::invalidate() {
    cacheValid_ = false;
    cache_.clear();
}

int64_t TransportAudio::timelineSampleAt(int64_t j) const {
    return start_ + (rate_ == 1.0 ? j : std::llround(rate_ * double(j)));
}

// Timeline samples [pos, pos + n) from a cache that is filled backwards in 1 s blocks
// (reverse playback): each block is one mix call ending where the previous began.
void TransportAudio::fetchCached(AudioMixer& mixer, const Project& project, const Sequence& seq, int64_t pos, int n,
                                 float* out) {
    const int64_t block = rateHz_;
    const size_t ch = size_t(ch_);
    if (!(cacheValid_ && pos >= cacheLo_ && pos + n <= cacheHi_)) {
        if (cacheValid_ && pos < cacheLo_ && pos + n >= cacheLo_ && pos + n <= cacheHi_) {
            const int64_t lo = std::min(pos, cacheLo_ - block);
            std::vector<float> head(size_t(cacheLo_ - lo) * ch);
            mixer.mix(project, seq, lo, int(cacheLo_ - lo), head.data());
            cache_.insert(cache_.begin(), head.begin(), head.end());
            cacheLo_ = lo;
            const int64_t keepHi = pos + n + block;  // bounded: drop what lies far behind
            if (cacheHi_ > keepHi) {
                cache_.resize(size_t(keepHi - cacheLo_) * ch);
                cacheHi_ = keepHi;
            }
        } else {
            cacheLo_ = std::min(pos, pos + n - block);
            cacheHi_ = pos + n;
            cache_.assign(size_t(cacheHi_ - cacheLo_) * ch, 0.0f);
            mixer.mix(project, seq, cacheLo_, int(cacheHi_ - cacheLo_), cache_.data());
            cacheValid_ = true;
        }
    }
    std::copy_n(cache_.begin() + std::ptrdiff_t(size_t(pos - cacheLo_) * ch), size_t(n) * ch, out);
}

void TransportAudio::grain(AudioMixer& mixer, const Project& project, const Sequence& seq) {
    const int hop = grainHop_, g = 2 * hop;
    const size_t ch = size_t(ch_);
    const int64_t k = nextGrain_;
    const int64_t p = timelineSampleAt(k * hop) - hop;  // grain centred on the mapped position
    grainBuf_.assign(size_t(g) * ch, 0.0f);
    if (mode_ == Mode::Reverse && std::abs(rate_) <= kMaxStretchRate) fetchCached(mixer, project, seq, p, g, grainBuf_.data());
    else mixer.mix(project, seq, p, g, grainBuf_.data());
    if (mode_ == Mode::Reverse)
        for (int i = 0, j = g - 1; i < j; ++i, --j)
            std::swap_ranges(grainBuf_.begin() + std::ptrdiff_t(size_t(i) * ch),
                             grainBuf_.begin() + std::ptrdiff_t(size_t(i + 1) * ch),
                             grainBuf_.begin() + std::ptrdiff_t(size_t(j) * ch));
    // Output [k*hop - hop, k*hop) = previous grain's second half + this grain's first half.
    if (k >= 1) {
        const size_t at = ready_.size();
        ready_.resize(at + size_t(hop) * ch);
        for (int i = 0; i < hop; ++i)
            for (size_t c = 0; c < ch; ++c)
                ready_[at + size_t(i) * ch + c] = tail_[size_t(i) * ch + c] + window_[size_t(i)] * grainBuf_[size_t(i) * ch + c];
    }
    for (int i = 0; i < hop; ++i)
        for (size_t c = 0; c < ch; ++c)
            tail_[size_t(i) * ch + c] = window_[size_t(i + hop)] * grainBuf_[size_t(i + hop) * ch + c];
    ++nextGrain_;
}

void TransportAudio::render(AudioMixer& mixer, const Project& project, const Sequence& seq, int frames, float* out) {
    if (frames <= 0) return;
    const size_t ch = size_t(ch_);
    switch (mode_) {
        case Mode::Normal:
            mixer.setPrerollLimit(-1);
            mixer.mix(project, seq, start_ + produced_, frames, out);
            break;
        case Mode::Stretch: {
            mixer.setPrerollLimit(-1);
            auto map = [this](int64_t j) { return timelineSampleAt(j); };
            // The stretcher reads the timeline as one continuous stream (mix() continues
            // its effect state across these calls).
            auto source = [&](int64_t p, int m, float* o) { mixer.mix(project, seq, p, m, o); };
            stretch_.render(map, source, frames, out);
            break;
        }
        case Mode::Scrub:
        case Mode::Reverse: {
            mixer.setPrerollLimit(scrubPreroll());
            while (ready_.size() / ch - readyPos_ < size_t(frames)) grain(mixer, project, seq);
            std::copy_n(ready_.begin() + std::ptrdiff_t(readyPos_ * ch), size_t(frames) * ch, out);
            readyPos_ += size_t(frames);
            if (readyPos_ * 2 > ready_.size() / ch) {
                ready_.erase(ready_.begin(), ready_.begin() + std::ptrdiff_t(readyPos_ * ch));
                readyPos_ = 0;
            }
            break;
        }
    }
    produced_ += frames;
}

}  // namespace vela
