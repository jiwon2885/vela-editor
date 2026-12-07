#include "vela/media/TimeStretch.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <numbers>

namespace vela {

namespace {

// Dot product with eight partial sums (vectorises without fast-math; the order is fixed,
// so the result is deterministic for a given build).
double dot(const float* a, const float* b, int n) {
    float s[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    int i = 0;
    for (; i + 8 <= n; i += 8)
        for (int k = 0; k < 8; ++k) s[k] += a[i + k] * b[i + k];
    double t = 0;
    for (float v : s) t += v;
    for (; i < n; ++i) t += double(a[i]) * b[i];
    return t;
}

}  // namespace

TimeStretcher::TimeStretcher(int sampleRate, int channels)
    : rate_(std::max(1000, sampleRate)), ch_(std::max(1, channels)) {
    h_ = std::max(16, int(std::lround(rate_ * 512.0 / 48000.0)));
    n_ = 2 * h_;
    d_ = std::max(4, int(std::lround(rate_ * 384.0 / 48000.0)));
    window_.resize(size_t(n_));
    for (int i = 0; i < n_; ++i) window_[size_t(i)] = float(0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / n_));
    reset();
}

void TimeStretcher::reset() {
    nextFrame_ = -1;
    havePrev_ = false;
    prevStart_ = 0;
    tail_.assign(size_t(h_) * size_t(ch_), 0.0f);
    ready_.clear();
    readyPos_ = 0;
    pos_ = 0;
    lastShift_ = 0;
    src_.clear();
    mono_.clear();
    srcLo_ = srcHi_ = 0;
    srcValid_ = false;
}

void TimeStretcher::ensureSource(int64_t r0, int64_t r1, const Source& source) {
    // A jump backwards or far ahead starts a new window (the mapping jumped); otherwise
    // the window grows contiguously, so the source is read as one continuous stream.
    if (!srcValid_ || r0 < srcLo_ || r0 > srcHi_ + rate_) {
        srcValid_ = true;
        srcLo_ = srcHi_ = r0;
        src_.clear();
        mono_.clear();
    }
    if (r1 > srcHi_) {
        const int m = int(r1 - srcHi_);
        fetch_.assign(size_t(m) * size_t(ch_), 0.0f);
        source(srcHi_, m, fetch_.data());
        src_.insert(src_.end(), fetch_.begin(), fetch_.end());
        for (int i = 0; i < m; ++i) {
            float s = 0;
            for (int c = 0; c < ch_; ++c) s += fetch_[size_t(i) * size_t(ch_) + size_t(c)];
            mono_.push_back(s);
        }
        srcHi_ = r1;
    }
    // Later frames never reach below r0 while the mapping is non-decreasing.
    if (r0 > srcLo_) {
        const int64_t drop = std::min<int64_t>(r0 - srcLo_, int64_t(mono_.size()));
        src_.erase(src_.begin(), src_.begin() + std::ptrdiff_t(drop * ch_));
        mono_.erase(mono_.begin(), mono_.begin() + std::ptrdiff_t(drop));
        srcLo_ += drop;
    }
}

// `gapStart`: the first source sample after the previous frame plus the nominal advance
// (max(N, nominal - previous nominal)); starting later than it skips source samples.
int TimeStretcher::bestShift(int64_t nominal, int64_t target, int64_t gapStart) {
    const int L = h_;  // the overlap of two consecutive frames
    const float* tgt = mono_.data() + (target - srcLo_);
    const double et = dot(tgt, tgt, L);
    // Silence: nothing to align; keep the nominal position unless that skips samples.
    if (et < 1e-12) return int(std::min<int64_t>(0, std::max<int64_t>(-d_, gapStart - nominal)));
    const int64_t base = nominal - d_ - srcLo_;
    const int span = 2 * d_ + L;
    // Candidate energies from prefix sums (double; tiny energies are treated as silence).
    std::vector<double>& e = energy_;
    e.resize(size_t(span) + 1);
    e[0] = 0;
    for (int i = 0; i < span; ++i) {
        const double v = mono_[size_t(base + i)];
        e[size_t(i) + 1] = e[size_t(i)] + v * v;
    }
    int best = 0;
    double bestScore = -std::numeric_limits<double>::infinity();
    for (int s = -d_; s <= d_; ++s) {
        const int off = s + d_;
        const double ec = e[size_t(off + L)] - e[size_t(off)];
        double r = 0;
        if (ec > 1e-9 * et + 1e-18) r = dot(tgt, mono_.data() + base + off, L) / std::sqrt(ec * et);
        // Equal similarity (periodic signals): prefer the smaller shift (bounded drift).
        double score = r - 1e-3 * std::abs(s) / d_;
        // Skipping source louder than the overlap (a transient) costs up to 2 (more than
        // any similarity difference); skipping material at the overlap's level is free.
        const int64_t gap = nominal + s - gapStart;
        if (gap > 0) {
            const int64_t g0 = gapStart - (nominal - d_);  // >= 0 (see synthesizeFrame)
            const double skipped = (e[size_t(off)] - e[size_t(g0)]) / double(gap);
            const double ratio = skipped / (et / L);
            if (ratio > 2) score -= std::min(2.0, 0.25 * (ratio - 2) * double(gap) / L);
        }
        if (score > bestScore) {
            bestScore = score;
            best = s;
        }
    }
    return best;
}

void TimeStretcher::synthesizeFrame(const Map& map, const Source& source) {
    const int64_t k = nextFrame_;
    const int64_t nominal = map(k * h_ + h_) - h_;  // frame centred on the mapped position
    int64_t start = nominal;
    // The mapping jumped (an edit while playing): start over without continuing.
    if (havePrev_ && std::abs(nominal - prevNominal_) > rate_) havePrev_ = false;
    if (!havePrev_) {
        // First frame after an anchor: no predecessor to continue. Read from D below so
        // the next frame's search window is already present (contiguous reads).
        ensureSource(nominal - d_, nominal + n_, source);
    } else {
        const int64_t target = prevStart_ + h_;  // natural continuation of the previous frame
        ensureSource(std::min(nominal - d_, target), std::max(nominal + d_ + n_, target + h_), source);
        // prevStart_ >= prevNominal_ - D, so gapStart >= nominal - D (inside the search span).
        const int64_t gapStart = prevStart_ + std::max<int64_t>(n_, nominal - prevNominal_);
        start = nominal + bestShift(nominal, target, gapStart);
    }
    lastShift_ = int(start - nominal);
    const float* x = src_.data() + size_t(start - srcLo_) * size_t(ch_);
    if (k >= 0) {  // output block [k*H, (k+1)*H) = previous frame's second half + this first half
        const size_t at = ready_.size();
        ready_.resize(at + size_t(h_) * size_t(ch_));
        for (int i = 0; i < h_; ++i)
            for (int c = 0; c < ch_; ++c) {
                const size_t j = size_t(i) * size_t(ch_) + size_t(c);
                ready_[at + j] = tail_[j] + window_[size_t(i)] * x[j];
            }
    }
    for (int i = 0; i < h_; ++i)
        for (int c = 0; c < ch_; ++c) {
            const size_t j = size_t(i) * size_t(ch_) + size_t(c);
            tail_[j] = window_[size_t(i + h_)] * x[size_t(i + h_) * size_t(ch_) + size_t(c)];
        }
    prevStart_ = start;
    prevNominal_ = nominal;
    havePrev_ = true;
    ++nextFrame_;
}

void TimeStretcher::render(const Map& map, const Source& source, int frames, float* out) {
    if (frames <= 0) return;
    auto available = [&] { return ready_.size() / size_t(ch_) - readyPos_; };
    while (available() < size_t(frames)) synthesizeFrame(map, source);
    std::copy_n(ready_.begin() + std::ptrdiff_t(readyPos_ * size_t(ch_)), size_t(frames) * size_t(ch_), out);
    readyPos_ += size_t(frames);
    pos_ += frames;
    if (readyPos_ * 2 > ready_.size() / size_t(ch_)) {  // compact (amortised)
        ready_.erase(ready_.begin(), ready_.begin() + std::ptrdiff_t(readyPos_ * size_t(ch_)));
        readyPos_ = 0;
    }
}

// ---- StreamingTimeStretch ---------------------------------------------------------------

StreamingTimeStretch::StreamingTimeStretch(int sampleRate, int channels, double speed)
    : st_(sampleRate, channels), speed_(speed > 0 && std::isfinite(speed) ? speed : 1.0), ch_(std::max(1, channels)) {}

int64_t StreamingTimeStretch::mapOut(int64_t j) const { return std::llround(speed_ * double(j)); }

int64_t StreamingTimeStretch::inputLookahead() const { return st_.searchRadius() + st_.frameLength(); }

int64_t StreamingTimeStretch::renderable() const {
    if (ended_) return std::llround(double(inHi_) / speed_);
    const int64_t h = st_.hop();
    // Frame k (output [k*H, k*H + N)) needs input up to map(k*H + H) - H + D + N; output
    // [0, k*H) is final once frames -1 .. k-1 exist.
    int64_t k = std::max<int64_t>(0, st_.position() / h);
    while (mapOut(k * h + h) - h + st_.searchRadius() + st_.frameLength() <= inHi_) ++k;
    return std::max(st_.position(), k * h);
}

void StreamingTimeStretch::produce(int64_t upTo, std::vector<float>& out) {
    const int64_t n = upTo - st_.position();
    if (n <= 0) return;
    auto source = [this](int64_t p, int m, float* o) {
        for (int i = 0; i < m; ++i) {
            const int64_t s = p + i;
            if (s < inLo_ || s >= inHi_) continue;  // before the start / after the end: silence
            std::copy_n(in_.begin() + std::ptrdiff_t((s - inLo_) * ch_), ch_, o + size_t(i) * size_t(ch_));
        }
    };
    auto map = [this](int64_t j) { return mapOut(j); };
    const size_t at = out.size();
    out.resize(at + size_t(n) * size_t(ch_));
    st_.render(map, source, int(n), out.data() + at);
    // Input before what the stretcher has already read is never requested again.
    const int64_t keep = std::clamp<int64_t>(st_.sourceEnd(), inLo_, inHi_);
    if (keep > inLo_) {
        in_.erase(in_.begin(), in_.begin() + std::ptrdiff_t((keep - inLo_) * ch_));
        inLo_ = keep;
    }
}

void StreamingTimeStretch::process(const float* in, int frames, std::vector<float>& out) {
    if (frames <= 0 || ended_) return;
    in_.insert(in_.end(), in, in + size_t(frames) * size_t(ch_));
    inHi_ += frames;
    produce(renderable(), out);
}

void StreamingTimeStretch::flush(std::vector<float>& out) {
    ended_ = true;
    produce(renderable(), out);
}

}  // namespace vela
