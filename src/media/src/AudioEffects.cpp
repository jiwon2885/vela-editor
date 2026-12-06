#include "vela/media/AudioEffects.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>
#include <limits>
#include <numbers>

namespace vela {

// =====================================================================================
// Registry
// =====================================================================================

const std::vector<AudioEffectSpec>& audioEffectSpecs() {
    static const std::vector<AudioEffectSpec> specs = [] {
        std::vector<AudioEffectSpec> s;
        s.push_back({"eq", "Channel EQ", "EQ",
                     {{"lowFreq", "Low Freq (Hz)", 20, 500, 100},
                      {"lowGain", "Low Gain (dB)", -24, 24, 0},
                      {"midFreq", "Mid Freq (Hz)", 200, 8000, 1000},
                      {"midGain", "Mid Gain (dB)", -24, 24, 0},
                      {"midQ", "Mid Q", 0.3, 8, 1},
                      {"highFreq", "High Freq (Hz)", 2000, 16000, 8000},
                      {"highGain", "High Gain (dB)", -24, 24, 0}}});
        s.push_back({"highpass", "High Pass", "EQ", {{"cutoff", "Cutoff (Hz)", 20, 2000, 80}}});
        s.push_back({"lowpass", "Low Pass", "EQ", {{"cutoff", "Cutoff (Hz)", 200, 20000, 8000}}});
        s.push_back({"compressor", "Compressor", "Dynamics",
                     {{"threshold", "Threshold (dB)", -60, 0, -20},
                      {"ratio", "Ratio", 1, 20, 4},
                      {"attack", "Attack (ms)", 1, 100, 10},
                      {"release", "Release (ms)", 10, 1000, 100},
                      {"makeup", "Makeup (dB)", 0, 24, 0}}});
        s.push_back({"limiter", "Limiter", "Dynamics",
                     {{"ceiling", "Ceiling (dBFS)", -12, 0, -1}, {"release", "Release (ms)", 1, 1000, 50}}});
        s.push_back({"noise-reduction", "Noise Reduction", "Restoration",
                     {{"amount", "Amount", 0, 1, 0.8}, {"sensitivity", "Sensitivity", 0, 1, 0.5}}});
        s.push_back({"gain", "Gain", "Utility", {{"gain", "Gain (dB)", -24, 24, 0}}});
        s.push_back({"pan", "Pan", "Utility", {{"pan", "Pan (L–R)", -1, 1, 0}}});
        return s;
    }();
    return specs;
}

const AudioEffectSpec* findAudioEffect(const std::string& type) {
    for (const auto& s : audioEffectSpecs())
        if (s.type == type) return &s;
    return nullptr;
}

Effect makeAudioEffect(const std::string& type) {
    Effect e;
    e.type = type;
    if (const AudioEffectSpec* s = findAudioEffect(type))
        for (const auto& p : s->params) e.params[p.name] = EffectParam{p.def, {}};
    return e;
}

std::string audioFxSignature(const std::vector<Effect>& effects) {
    std::string sig;
    for (const auto& e : effects)
        if (e.enabled && findAudioEffect(e.type)) {
            sig += e.type;
            sig += '|';
        }
    return sig;
}

bool hasActiveAudioEffects(const std::vector<Effect>& effects) {
    return std::any_of(effects.begin(), effects.end(), [](const Effect& e) { return e.enabled && findAudioEffect(e.type); });
}

// =====================================================================================
// Processors
// =====================================================================================

class AudioFxProcessor {
public:
    AudioFxProcessor(int rate, int ch) : rate_(rate), ch_(ch) {}
    virtual ~AudioFxProcessor() = default;
    void reset() {
        pos_ = 0;
        clear();
    }
    virtual int latency() const { return 0; }
    virtual double prerollSeconds() const { return 0.05; }
    // Parameters are evaluated at absolute control points (every kAudioControlBlock samples
    // since reset), so the result does not depend on how the stream is chunked.
    void process(const Effect& e, float* buf, int n, Ticks t0) {
        int i = 0;
        while (i < n) {
            const int phase = int(pos_ % kAudioControlBlock);
            if (phase == 0) control(e, t0 + samplesToTicks(i, rate_));
            const int m = std::min(n - i, kAudioControlBlock - phase);
            run(buf + size_t(i) * size_t(ch_), m);
            i += m;
            pos_ += m;
        }
    }

protected:
    virtual void clear() = 0;
    virtual void control(const Effect& e, Ticks t) = 0;
    virtual void run(float* buf, int n) = 0;
    static double param(const Effect& e, const char* name, Ticks t, double def, double lo, double hi) {
        auto it = e.params.find(name);
        double v = it == e.params.end() ? def : it->second.at(t);
        if (!std::isfinite(v)) v = def;
        return std::clamp(v, lo, hi);
    }
    double coefForMs(double ms) const { return std::exp(-1.0 / (std::max(0.01, ms) * 1e-3 * rate_)); }

    int rate_, ch_;
    int64_t pos_ = 0;
};

namespace {

constexpr double kPi = std::numbers::pi;

// ---- Biquads (RBJ Audio EQ Cookbook), transposed direct form II in double -----------

struct BiquadCoef {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
};
struct BiquadState {
    double z1 = 0, z2 = 0;
};
inline double biquad(const BiquadCoef& q, BiquadState& s, double x) {
    const double y = q.b0 * x + s.z1;
    s.z1 = q.b1 * x - q.a1 * y + s.z2;
    s.z2 = q.b2 * x - q.a2 * y;
    return y;
}
inline void flushDenormals(BiquadState& s) {
    if (std::abs(s.z1) < 1e-25) s.z1 = 0;
    if (std::abs(s.z2) < 1e-25) s.z2 = 0;
}

enum class BqType { LowShelf, HighShelf, Peak, LowPass, HighPass };

BiquadCoef designBiquad(BqType type, double fs, double f, double gainDb, double q) {
    f = std::clamp(f, 1.0, 0.45 * fs);  // stay below Nyquist at low rates (e.g. 16 kHz analysis mixes)
    const double w0 = 2 * kPi * f / fs, cw = std::cos(w0), sw = std::sin(w0);
    const double A = std::pow(10.0, gainDb / 40.0);
    double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    switch (type) {
        case BqType::LowShelf:
        case BqType::HighShelf: {
            const double alpha = sw / 2 * std::sqrt(2.0);  // shelf slope S = 1
            const double k = 2 * std::sqrt(A) * alpha;
            if (type == BqType::LowShelf) {
                b0 = A * ((A + 1) - (A - 1) * cw + k);
                b1 = 2 * A * ((A - 1) - (A + 1) * cw);
                b2 = A * ((A + 1) - (A - 1) * cw - k);
                a0 = (A + 1) + (A - 1) * cw + k;
                a1 = -2 * ((A - 1) + (A + 1) * cw);
                a2 = (A + 1) + (A - 1) * cw - k;
            } else {
                b0 = A * ((A + 1) + (A - 1) * cw + k);
                b1 = -2 * A * ((A - 1) + (A + 1) * cw);
                b2 = A * ((A + 1) + (A - 1) * cw - k);
                a0 = (A + 1) - (A - 1) * cw + k;
                a1 = 2 * ((A - 1) - (A + 1) * cw);
                a2 = (A + 1) - (A - 1) * cw - k;
            }
            break;
        }
        case BqType::Peak: {
            const double alpha = sw / (2 * std::max(0.05, q));
            b0 = 1 + alpha * A;
            b1 = -2 * cw;
            b2 = 1 - alpha * A;
            a0 = 1 + alpha / A;
            a1 = -2 * cw;
            a2 = 1 - alpha / A;
            break;
        }
        case BqType::LowPass:
        case BqType::HighPass: {
            const double alpha = sw / (2 * std::max(0.05, q));
            const bool lp = type == BqType::LowPass;
            b0 = lp ? (1 - cw) / 2 : (1 + cw) / 2;
            b1 = lp ? 1 - cw : -(1 + cw);
            b2 = b0;
            a0 = 1 + alpha;
            a1 = -2 * cw;
            a2 = 1 - alpha;
            break;
        }
    }
    return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

// 3-band parametric EQ: low shelf, peak, high shelf.
class EqProcessor final : public AudioFxProcessor {
public:
    EqProcessor(int rate, int ch) : AudioFxProcessor(rate, ch), st_(size_t(3) * size_t(ch)) {}

protected:
    void clear() override {
        std::fill(st_.begin(), st_.end(), BiquadState{});
        std::fill(std::begin(last_), std::end(last_), std::numeric_limits<double>::quiet_NaN());
    }
    void control(const Effect& e, Ticks t) override {
        const double v[7] = {param(e, "lowFreq", t, 100, 20, 500),    param(e, "lowGain", t, 0, -24, 24),
                             param(e, "midFreq", t, 1000, 200, 8000), param(e, "midGain", t, 0, -24, 24),
                             param(e, "midQ", t, 1, 0.3, 8),          param(e, "highFreq", t, 8000, 2000, 16000),
                             param(e, "highGain", t, 0, -24, 24)};
        if (std::equal(std::begin(v), std::end(v), std::begin(last_))) return;
        std::copy(std::begin(v), std::end(v), std::begin(last_));
        c_[0] = designBiquad(BqType::LowShelf, rate_, v[0], v[1], 0.7071);
        c_[1] = designBiquad(BqType::Peak, rate_, v[2], v[3], v[4]);
        c_[2] = designBiquad(BqType::HighShelf, rate_, v[5], v[6], 0.7071);
        for (auto& s : st_) flushDenormals(s);
    }
    void run(float* buf, int n) override {
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < ch_; ++c) {
                float& x = buf[size_t(i) * size_t(ch_) + size_t(c)];
                double y = x;
                for (int b = 0; b < 3; ++b) y = biquad(c_[b], st_[size_t(c) * 3 + size_t(b)], y);
                x = float(y);
            }
    }

private:
    BiquadCoef c_[3];
    std::vector<BiquadState> st_;
    double last_[7] = {};
};

// 12 dB/octave Butterworth high-pass or low-pass.
class PassProcessor final : public AudioFxProcessor {
public:
    PassProcessor(int rate, int ch, bool high) : AudioFxProcessor(rate, ch), high_(high), st_(size_t(ch)) {}

protected:
    void clear() override {
        std::fill(st_.begin(), st_.end(), BiquadState{});
        last_ = -1;
    }
    void control(const Effect& e, Ticks t) override {
        const double f = high_ ? param(e, "cutoff", t, 80, 20, 2000) : param(e, "cutoff", t, 8000, 200, 20000);
        if (f == last_) return;
        last_ = f;
        c_ = designBiquad(high_ ? BqType::HighPass : BqType::LowPass, rate_, f, 0, std::numbers::sqrt2 / 2);
        for (auto& s : st_) flushDenormals(s);
    }
    void run(float* buf, int n) override {
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < ch_; ++c) {
                float& x = buf[size_t(i) * size_t(ch_) + size_t(c)];
                x = float(biquad(c_, st_[size_t(c)], x));
            }
    }

private:
    bool high_;
    BiquadCoef c_;
    std::vector<BiquadState> st_;
    double last_ = -1;
};

// Feed-forward compressor, stereo-linked. Peak detector with instantaneous attack and the
// release time constant; static curve with a 6 dB soft knee; the attack time smooths the
// onset of gain reduction (gain smoothing in dB).
class CompressorProcessor final : public AudioFxProcessor {
public:
    using AudioFxProcessor::AudioFxProcessor;
    double prerollSeconds() const override { return 1.0; }

protected:
    static constexpr double kKnee = 6.0;
    void clear() override {
        env_ = 0;
        gs_ = 0;
    }
    void control(const Effect& e, Ticks t) override {
        thr_ = param(e, "threshold", t, -20, -60, 0);
        slope_ = 1.0 / param(e, "ratio", t, 4, 1, 20) - 1.0;  // <= 0
        aA_ = coefForMs(param(e, "attack", t, 10, 1, 100));
        aR_ = coefForMs(param(e, "release", t, 100, 10, 1000));
        makeup_ = std::pow(10.0, param(e, "makeup", t, 0, 0, 24) / 20.0);
        kneeLo_ = std::pow(10.0, (thr_ - kKnee / 2) / 20.0);
    }
    void run(float* buf, int n) override {
        for (int i = 0; i < n; ++i) {
            float* f = buf + size_t(i) * size_t(ch_);
            double peak = 0;
            for (int c = 0; c < ch_; ++c) peak = std::max(peak, double(std::abs(f[c])));
            env_ = std::max(peak, env_ * aR_);
            double gr = 0;
            if (env_ > kneeLo_) {
                const double over = 20.0 * std::log10(env_) - thr_;
                gr = over >= kKnee / 2 ? slope_ * over : slope_ * (over + kKnee / 2) * (over + kKnee / 2) / (2 * kKnee);
            }
            gs_ = gr < gs_ ? aA_ * gs_ + (1 - aA_) * gr : gr;
            const double g = makeup_ * (gs_ < -1e-9 ? std::pow(10.0, gs_ / 20.0) : 1.0);
            for (int c = 0; c < ch_; ++c) f[c] = float(f[c] * g);
        }
        if (env_ < 1e-30) env_ = 0;
    }

private:
    double env_ = 0, gs_ = 0;
    double thr_ = -20, slope_ = -0.75, aA_ = 0, aR_ = 0, makeup_ = 1, kneeLo_ = 0;
};

// Brick-wall peak limiter without look-ahead: the detector follows peaks instantly
// (so no sample exceeds the ceiling) and releases exponentially. Stereo-linked.
class LimiterProcessor final : public AudioFxProcessor {
public:
    using AudioFxProcessor::AudioFxProcessor;
    double prerollSeconds() const override { return 1.0; }

protected:
    void clear() override { env_ = 0; }
    void control(const Effect& e, Ticks t) override {
        ceiling_ = float(std::pow(10.0, param(e, "ceiling", t, -1, -12, 0) / 20.0));
        aR_ = coefForMs(param(e, "release", t, 50, 1, 1000));
    }
    void run(float* buf, int n) override {
        for (int i = 0; i < n; ++i) {
            float* f = buf + size_t(i) * size_t(ch_);
            double peak = 0;
            for (int c = 0; c < ch_; ++c) peak = std::max(peak, double(std::abs(f[c])));
            env_ = std::max(peak, env_ * aR_);
            if (env_ <= ceiling_) continue;
            const double g = ceiling_ / env_;
            for (int c = 0; c < ch_; ++c) f[c] = std::clamp(float(f[c] * g), -ceiling_, ceiling_);
        }
        if (env_ < 1e-30) env_ = 0;
    }

private:
    double env_ = 0, aR_ = 0;
    float ceiling_ = 1;
};

// Smoothed gain (dB) and equal-power pan.
class GainPanProcessor final : public AudioFxProcessor {
public:
    GainPanProcessor(int rate, int ch, bool pan) : AudioFxProcessor(rate, ch), pan_(pan), k_(coefForMs(5.0)) {}

protected:
    void clear() override { init_ = false; }
    void control(const Effect& e, Ticks t) override {
        if (pan_) {
            // -3 dB pan law normalised to unity at the centre: L = √2·cos θ, R = √2·sin θ.
            const double th = (param(e, "pan", t, 0, -1, 1) + 1) * kPi / 4;
            target_[0] = std::numbers::sqrt2 * std::cos(th);
            target_[1] = std::numbers::sqrt2 * std::sin(th);
        } else {
            target_[0] = target_[1] = std::pow(10.0, param(e, "gain", t, 0, -24, 24) / 20.0);
        }
        if (!init_) {
            g_[0] = target_[0];
            g_[1] = target_[1];
            init_ = true;
        }
    }
    void run(float* buf, int n) override {
        if (pan_ && ch_ < 2) return;  // mono: nothing to pan
        for (int i = 0; i < n; ++i) {
            float* f = buf + size_t(i) * size_t(ch_);
            for (int j = 0; j < 2; ++j) g_[j] = target_[j] + (g_[j] - target_[j]) * k_;
            if (pan_) {
                f[0] = float(f[0] * g_[0]);
                f[1] = float(f[1] * g_[1]);
            } else {
                for (int c = 0; c < ch_; ++c) f[c] = float(f[c] * g_[0]);
            }
        }
    }

private:
    bool pan_;
    double k_;
    bool init_ = false;
    double g_[2] = {1, 1}, target_[2] = {1, 1};
};

// ---- Noise reduction ---------------------------------------------------------------

// Iterative radix-2 complex FFT (size fixed at construction, no allocation per call).
class Fft {
public:
    explicit Fft(int n) : n_(n), rev_(size_t(n)), tw_(size_t(n / 2)) {
        int bits = 0;
        while ((1 << bits) < n) ++bits;
        for (int i = 0; i < n; ++i) {
            int r = 0;
            for (int b = 0; b < bits; ++b)
                if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            rev_[size_t(i)] = r;
        }
        for (int k = 0; k < n / 2; ++k) tw_[size_t(k)] = std::polar(1.0, -2 * kPi * k / n);
    }
    void transform(std::complex<double>* a, bool inverse) const {
        for (int i = 0; i < n_; ++i)
            if (i < rev_[size_t(i)]) std::swap(a[i], a[rev_[size_t(i)]]);
        for (int len = 2; len <= n_; len <<= 1) {
            const int half = len / 2, step = n_ / len;
            for (int i = 0; i < n_; i += len)
                for (int k = 0; k < half; ++k) {
                    std::complex<double> w = tw_[size_t(k * step)];
                    if (inverse) w = std::conj(w);
                    const std::complex<double> u = a[i + k], v = a[i + k + half] * w;
                    a[i + k] = u + v;
                    a[i + k + half] = u - v;
                }
        }
    }

private:
    int n_;
    std::vector<int> rev_;
    std::vector<std::complex<double>> tw_;
};

// Spectral gating denoiser. STFT 1024 / hop 256, periodic Hann analysis and synthesis
// windows, overlap-add. The noise power per bin is tracked adaptively by minimum
// statistics: the minimum of the recursively smoothed periodogram over ~1.2 s (8
// sub-windows of ~0.15 s), times a bias factor. Bins whose power exceeds the noise by
// less than a threshold (set by `sensitivity`) are attenuated by up to 24 dB × `amount`;
// the gate mask is dilated by one bin (protects tonal peaks) and released over ~40 ms
// (limits musical noise). Output latency: kNoiseReductionLatency samples.
class NoiseReductionProcessor final : public AudioFxProcessor {
public:
    static constexpr int N = kNoiseReductionFft, H = kNoiseReductionHop, NB = N / 2 + 1, U = 8;

    NoiseReductionProcessor(int rate, int ch)
        : AudioFxProcessor(rate, ch), fft_(N), win_(size_t(N)), spec_(size_t(N)), mask_(size_t(NB)), dil_(size_t(NB)),
          chs_(size_t(ch)) {
        for (int k = 0; k < N; ++k) win_[size_t(k)] = 0.5 - 0.5 * std::cos(2 * kPi * k / N);  // periodic Hann
        V_ = std::max(4, int(std::lround(0.15 * rate / H)));
        rel_ = std::exp(-double(H) / (0.040 * rate));
        for (auto& c : chs_) {
            c.in.assign(size_t(N), 0.0f);
            c.acc.assign(size_t(N), 0.0);
            c.out.assign(size_t(H), 0.0f);
            c.S.assign(size_t(NB), 0.0);
            c.subMin.assign(size_t(NB), 0.0);
            c.minAll.assign(size_t(NB), 0.0);
            c.gs.assign(size_t(NB), 0.0);
            c.ring.assign(size_t(U) * size_t(NB), 0.0);
        }
    }
    int latency() const override { return kNoiseReductionLatency; }
    double prerollSeconds() const override { return double(U * V_ * H + N) / rate_; }

protected:
    void clear() override {
        fill_ = 0;
        frames_ = 0;
        subCount_ = 0;
        ringPos_ = 0;
        ringFilled_ = 0;
        for (auto& c : chs_) {
            std::fill(c.in.begin(), c.in.end(), 0.0f);
            std::fill(c.acc.begin(), c.acc.end(), 0.0);
            std::fill(c.out.begin(), c.out.end(), 0.0f);
            std::fill(c.gs.begin(), c.gs.end(), 0.0);
        }
    }
    void control(const Effect& e, Ticks t) override {
        floor_ = std::pow(10.0, -24.0 * param(e, "amount", t, 0.8, 0, 1) / 20.0);
        thrDb_ = 3.0 + 9.0 * param(e, "sensitivity", t, 0.5, 0, 1);
    }
    void run(float* buf, int n) override {
        for (int i = 0; i < n; ++i) {
            float* f = buf + size_t(i) * size_t(ch_);
            for (int c = 0; c < ch_; ++c) {
                Channel& s = chs_[size_t(c)];
                s.in[size_t(N - H + fill_)] = f[c];
                f[c] = s.out[size_t(fill_)];
            }
            if (++fill_ == H) {
                for (int c = 0; c < ch_; ++c) frame(chs_[size_t(c)]);
                advanceStatistics();
                fill_ = 0;
            }
        }
    }

private:
    struct Channel {
        std::vector<float> in;      // last N input samples
        std::vector<double> acc;    // overlap-add accumulator
        std::vector<float> out;     // H finished output samples (played during the next hop)
        std::vector<double> S;      // smoothed periodogram
        std::vector<double> subMin; // minimum of S in the current sub-window
        std::vector<double> minAll; // minimum over the completed sub-windows
        std::vector<double> gs;     // smoothed gate (0..1)
        std::vector<double> ring;   // U completed sub-window minima
    };

    void frame(Channel& s) {
        constexpr double kAlpha = 0.85, kBias = 2.0, kNorm = 1.5;  // Σ hann² at 75 % overlap
        for (int k = 0; k < N; ++k) spec_[size_t(k)] = {double(s.in[size_t(k)]) * win_[size_t(k)], 0.0};
        fft_.transform(spec_.data(), false);
        const bool first = frames_ == 0;
        for (int k = 0; k < NB; ++k) {
            const double p = std::norm(spec_[size_t(k)]);
            double& S = s.S[size_t(k)];
            S = first ? p : kAlpha * S + (1 - kAlpha) * p;
            double& sm = s.subMin[size_t(k)];
            sm = first ? S : std::min(sm, S);
            const double noise = kBias * (ringFilled_ > 0 ? std::min(sm, s.minAll[size_t(k)]) : sm);
            const double snrDb = 10.0 * std::log10(std::max(p, 1e-30) / std::max(noise, 1e-30));
            mask_[size_t(k)] = std::clamp((snrDb - thrDb_) / 6.0, 0.0, 1.0);
        }
        for (int k = 0; k < NB; ++k) {
            double m = mask_[size_t(k)];
            if (k > 0) m = std::max(m, mask_[size_t(k - 1)]);
            if (k + 1 < NB) m = std::max(m, mask_[size_t(k + 1)]);
            double& g = s.gs[size_t(k)];
            g = m > g ? m : rel_ * g + (1 - rel_) * m;
            dil_[size_t(k)] = floor_ + (1 - floor_) * g;
        }
        for (int k = 0; k < N; ++k) spec_[size_t(k)] *= dil_[size_t(k <= N / 2 ? k : N - k)];
        fft_.transform(spec_.data(), true);
        const double scale = 1.0 / (double(N) * kNorm);
        for (int k = 0; k < N; ++k) s.acc[size_t(k)] += spec_[size_t(k)].real() * win_[size_t(k)] * scale;
        for (int k = 0; k < H; ++k) s.out[size_t(k)] = float(s.acc[size_t(k)]);
        std::memmove(s.acc.data(), s.acc.data() + H, sizeof(double) * size_t(N - H));
        std::fill(s.acc.begin() + (N - H), s.acc.end(), 0.0);
        std::memmove(s.in.data(), s.in.data() + H, sizeof(float) * size_t(N - H));
    }

    // Sub-window bookkeeping, shared by all channels (one call per hop).
    void advanceStatistics() {
        ++frames_;
        if (++subCount_ < V_) return;
        subCount_ = 0;
        ringFilled_ = std::min(U, ringFilled_ + 1);
        for (auto& c : chs_) {
            std::copy(c.subMin.begin(), c.subMin.end(), c.ring.begin() + std::ptrdiff_t(ringPos_) * std::ptrdiff_t(NB));
            for (int k = 0; k < NB; ++k) {
                double m = std::numeric_limits<double>::infinity();
                for (int r = 0; r < ringFilled_; ++r) m = std::min(m, c.ring[size_t(r) * size_t(NB) + size_t(k)]);
                c.minAll[size_t(k)] = m;
            }
            std::copy(c.S.begin(), c.S.end(), c.subMin.begin());  // the next sub-window starts at the current level
        }
        ringPos_ = (ringPos_ + 1) % U;
    }

    Fft fft_;
    std::vector<double> win_;
    std::vector<std::complex<double>> spec_;
    std::vector<double> mask_, dil_;
    std::vector<Channel> chs_;
    int fill_ = 0, subCount_ = 0, ringPos_ = 0, ringFilled_ = 0, V_ = 28;
    int64_t frames_ = 0;
    double rel_ = 0.8, floor_ = 1, thrDb_ = 7.5;
};

std::unique_ptr<AudioFxProcessor> createProcessor(const std::string& type, int rate, int ch) {
    if (type == "eq") return std::make_unique<EqProcessor>(rate, ch);
    if (type == "highpass") return std::make_unique<PassProcessor>(rate, ch, true);
    if (type == "lowpass") return std::make_unique<PassProcessor>(rate, ch, false);
    if (type == "compressor") return std::make_unique<CompressorProcessor>(rate, ch);
    if (type == "limiter") return std::make_unique<LimiterProcessor>(rate, ch);
    if (type == "noise-reduction") return std::make_unique<NoiseReductionProcessor>(rate, ch);
    if (type == "gain") return std::make_unique<GainPanProcessor>(rate, ch, false);
    if (type == "pan") return std::make_unique<GainPanProcessor>(rate, ch, true);
    return nullptr;
}

}  // namespace

// =====================================================================================
// AudioFxChain
// =====================================================================================

AudioFxChain::AudioFxChain(int sampleRate, int channels) : rate_(std::max(1, sampleRate)), ch_(std::max(1, channels)) {}
AudioFxChain::~AudioFxChain() = default;

void AudioFxChain::configure(const std::vector<Effect>& effects) {
    procs_.clear();
    effectIndex_.clear();
    types_.clear();
    for (size_t i = 0; i < effects.size(); ++i) {
        if (!effects[i].enabled) continue;
        if (auto p = createProcessor(effects[i].type, rate_, ch_)) {
            procs_.push_back(std::move(p));
            effectIndex_.push_back(i);
            types_.push_back(effects[i].type);
        }
    }
    signature_ = audioFxSignature(effects);
    reset();
}

// Same enabled effect types at the same list positions (process() maps processors to
// effects by position, so a shifted list needs a rebuild even if the types agree).
bool AudioFxChain::matches(const std::vector<Effect>& effects) const {
    size_t k = 0;
    for (size_t i = 0; i < effects.size(); ++i) {
        if (!effects[i].enabled || !findAudioEffect(effects[i].type)) continue;
        if (k >= effectIndex_.size() || effectIndex_[k] != i || types_[k] != effects[i].type) return false;
        ++k;
    }
    return k == effectIndex_.size();
}

void AudioFxChain::reset() {
    for (auto& p : procs_) p->reset();
}

int AudioFxChain::latency() const {
    int l = 0;
    for (const auto& p : procs_) l += p->latency();
    return l;
}

int AudioFxChain::preroll() const {
    double s = 0;
    for (const auto& p : procs_) s = std::max(s, p->prerollSeconds());
    return int(std::ceil(s * rate_));
}

void AudioFxChain::process(const std::vector<Effect>& effects, float* buf, int n, Ticks local0) {
    if (n <= 0) return;
    Ticks t = local0;
    for (size_t k = 0; k < procs_.size(); ++k) {
        if (effectIndex_[k] >= effects.size()) break;
        procs_[k]->process(effects[effectIndex_[k]], buf, n, t);
        t -= samplesToTicks(procs_[k]->latency(), rate_);  // downstream effects see delayed time
    }
}

void processAudioEffectsOffline(const std::vector<Effect>& effects, int sampleRate, int channels,
                                std::vector<float>& interleaved, Ticks local0) {
    AudioFxChain chain(sampleRate, channels);
    chain.configure(effects);
    if (chain.empty()) return;
    const size_t n = interleaved.size() / size_t(channels);
    const size_t lat = size_t(chain.latency());
    std::vector<float> work(interleaved);
    work.resize((n + lat) * size_t(channels), 0.0f);
    chain.process(effects, work.data(), int(n + lat), local0);
    std::copy(work.begin() + std::ptrdiff_t(lat * size_t(channels)), work.end(), interleaved.begin());
}

}  // namespace vela
