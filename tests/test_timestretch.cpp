// Pitch-preserving time stretching: the WSOLA stretcher on synthetic signals (frequency,
// length, chunk-size independence, identity at 1x, clicks, stereo, silence, drift), the
// mixer's Preserve Pitch retime on generated media (tone frequency, burst positions over
// a long clip and through a speed ramp, seeks, chunking, export == preview) and the
// transport audio used by J/K/L shuttle (stretch, scrub grains, reverse).
#include "vela/core/ProjectIO.h"
#include "vela/core/Timeline.h"
#include "vela/media/Export.h"
#include "vela/media/Media.h"
#include "vela/media/Render.h"
#include "vela/media/TestMedia.h"
#include "vela/media/TimeStretch.h"
#include "vela/media/TransportAudio.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <filesystem>
#include <numbers>
#include <random>
#include <vector>

using namespace vela;
namespace fs = std::filesystem;

namespace {

constexpr int kRate = 48000;
constexpr double kPi = std::numbers::pi;

std::vector<float> sine(double freq, double amp, double seconds, int ch = 2, double phase = 0) {
    const size_t n = size_t(seconds * kRate);
    std::vector<float> v(n * size_t(ch));
    for (size_t i = 0; i < n; ++i)
        for (int c = 0; c < ch; ++c) v[i * size_t(ch) + size_t(c)] = float(amp * std::sin(2 * kPi * freq * double(i) / kRate + phase));
    return v;
}

// Speech-like test signal: noise with a syllable envelope plus a gliding harmonic tone.
std::vector<float> speechLike(double seconds, int ch = 2, uint32_t seed = 7) {
    const size_t n = size_t(seconds * kRate);
    std::vector<float> v(n * size_t(ch));
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(-1, 1);
    double ph = 0;
    for (size_t i = 0; i < n; ++i) {
        const double t = double(i) / kRate;
        const double env = 0.5 + 0.5 * std::sin(2 * kPi * 4.0 * t);  // 4 syllables per second
        const double f0 = 140 + 30 * std::sin(2 * kPi * 0.7 * t);
        ph += 2 * kPi * f0 / kRate;
        const double voiced = 0.3 * std::sin(ph) + 0.15 * std::sin(2 * ph) + 0.08 * std::sin(3 * ph);
        const double s = env * (voiced + 0.05 * u(rng));
        for (int c = 0; c < ch; ++c) v[i * size_t(ch) + size_t(c)] = float(c == 0 ? s : 0.8 * s);
    }
    return v;
}

std::vector<float> stretch(const std::vector<float>& in, double speed, int ch, std::mt19937* rng = nullptr, int maxChunk = 4096) {
    StreamingTimeStretch st(kRate, ch, speed);
    std::vector<float> out;
    const size_t n = in.size() / size_t(ch);
    std::uniform_int_distribution<int> len(1, maxChunk);
    for (size_t i = 0; i < n;) {
        const int m = int(std::min<size_t>(rng ? size_t(len(*rng)) : size_t(maxChunk), n - i));
        st.process(in.data() + i * size_t(ch), m, out);
        i += size_t(m);
    }
    st.flush(out);
    return out;
}

// Frequency of the strongest component in [lo, hi] Hz of channel `c` over frames
// [from, to): Hann-windowed DFT magnitude scanned at 0.5 Hz, refined at 0.02 Hz.
double peakFrequency(const std::vector<float>& v, int ch, size_t from, size_t to, double lo = 100, double hi = 2000, int c = 0) {
    const size_t n = to - from;
    std::vector<double> x(n);
    for (size_t i = 0; i < n; ++i)
        x[i] = v[(from + i) * size_t(ch) + size_t(c)] * (0.5 - 0.5 * std::cos(2 * kPi * double(i) / double(n)));
    auto mag = [&](double f) {
        // Goertzel
        const double w = 2 * kPi * f / kRate, k = 2 * std::cos(w);
        double s1 = 0, s2 = 0;
        for (double xi : x) {
            const double s0 = xi + k * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        return s1 * s1 + s2 * s2 - k * s1 * s2;
    };
    double best = lo, bestM = -1;
    for (double f = lo; f <= hi; f += 0.5)
        if (double m = mag(f); m > bestM) {
            bestM = m;
            best = f;
        }
    const double c0 = best;
    for (double f = c0 - 0.5; f <= c0 + 0.5; f += 0.02)
        if (double m = mag(f); m > bestM) {
            bestM = m;
            best = f;
        }
    return best;
}

double rms(const std::vector<float>& v, int ch, size_t from, size_t to, int c = 0) {
    double s = 0;
    for (size_t i = from; i < to; ++i) s += double(v[i * size_t(ch) + size_t(c)]) * v[i * size_t(ch) + size_t(c)];
    return std::sqrt(s / double(std::max<size_t>(1, to - from)));
}

// First frame in [from, to) whose channel-0 magnitude exceeds `threshold`, or -1.
int64_t onset(const std::vector<float>& v, int ch, int64_t from, int64_t to, float threshold) {
    from = std::max<int64_t>(0, from);
    to = std::min<int64_t>(to, int64_t(v.size() / size_t(ch)));
    for (int64_t i = from; i < to; ++i)
        if (std::abs(v[size_t(i) * size_t(ch)]) > threshold) return i;
    return -1;
}

double maxDiff(const std::vector<float>& a, const std::vector<float>& b) {
    double d = 0;
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) d = std::max(d, double(std::abs(a[i] - b[i])));
    return d;
}

// ---- generated media ------------------------------------------------------------------

fs::path workDir() {
    static fs::path d = [] {
        auto p = fs::temp_directory_path() / ("vela-stretch-" + std::to_string(std::random_device{}()));
        fs::remove_all(p);
        fs::create_directories(p);
        return p;
    }();
    return d;
}

// 440 Hz tone (0.05) plus a 10 ms burst (0.8) at every 30th frame (once per second), lossless.
Asset importBursts(Project& proj, int64_t frames) {
    const auto path = pathToUtf8(workDir() / ("bursts-" + std::to_string(frames) + ".mov"));
    if (!fs::exists(pathFromUtf8(path))) {
        TestPattern p;
        p.width = 160;
        p.height = 90;
        p.frames = frames;
        p.syncEvery = 30;
        p.codec = VideoCodec::FFV1;
        p.audioCodec = AudioCodec::PCM16;
        REQUIRE(generateTestMedia(path, p));
    }
    auto r = probeMedia(path);
    REQUIRE(r.ok);
    Asset a;
    a.id = proj.allocateId();
    a.path = path;
    a.name = "bursts";
    a.info = r.info;
    proj.assets[a.id] = a;
    return a;
}

struct RetimeFixture {
    Project proj;
    Sequence seq;
    ObjectId id = 0;
    explicit RetimeFixture(int64_t frames) {
        Asset a = importBursts(proj, frames);
        seq.id = proj.allocateId();
        seq.format = {160, 90, FrameRate(30, 1)};
        seq.masterLimiter = false;
        Timeline tl(seq, proj.nextId, [&](const Clip& c) { return MediaLimits{0, proj.findAsset(c.assetId)->info.duration}; });
        Clip c = tl.makeMediaClip(a, 0, a.info.duration);
        id = c.id;
        REQUIRE(tl.append(c));
    }
    Timeline timeline() {
        return Timeline(seq, proj.nextId, [&](const Clip& c) { return MediaLimits{0, proj.findAsset(c.assetId)->info.duration}; });
    }
    Clip& clip() { return seq.primary.at(0); }
    int64_t length() const { return ticksToSamples(sequenceDuration(seq), kRate); }
    std::vector<float> render(int64_t from, int64_t frames, int chunk = 1024) {
        AudioMixer mix(kRate, 2);
        return renderWith(mix, from, frames, chunk);
    }
    std::vector<float> renderWith(AudioMixer& mix, int64_t from, int64_t frames, int chunk) {
        std::vector<float> out(size_t(frames) * 2);
        for (int64_t i = 0; i < frames; i += chunk) {
            const int m = int(std::min<int64_t>(chunk, frames - i));
            mix.mix(proj, seq, from + i, m, out.data() + size_t(i) * 2);
        }
        return out;
    }
};

}  // namespace

// ---- the stretcher ------------------------------------------------------------------------

TEST_CASE("time stretch: a 440 Hz sine keeps its frequency within 1 % and the expected length", "[stretch]") {
    const auto in = sine(440, 0.5, 2.0);
    const int64_t inFrames = int64_t(in.size() / 2);
    for (double speed : {0.5, 0.75, 1.5, 2.0}) {
        INFO("speed " << speed);
        const auto out = stretch(in, speed, 2);
        const int64_t outFrames = int64_t(out.size() / 2);
        const int64_t expected = std::llround(double(inFrames) / speed);
        CHECK(std::abs(outFrames - expected) <= TimeStretcher(kRate, 2).frameLength());
        const size_t a = size_t(0.1 * kRate), b = size_t(outFrames) - size_t(0.1 * kRate);
        const double f = peakFrequency(out, 2, a, b, 300, 600);
        CHECK(std::abs(f - 440.0) / 440.0 < 0.01);
        // Steady level: every 20 ms window within 1.5 dB of the input level (no cancellation dips).
        const double ref = 0.5 / std::sqrt(2.0);
        double worst = 0;
        for (size_t w = a; w + 960 < b; w += 960) worst = std::max(worst, std::abs(20 * std::log10(rms(out, 2, w, w + 960) / ref)));
        CHECK(worst < 1.5);
    }
}

TEST_CASE("time stretch: output is bit-identical for any input chunking", "[stretch]") {
    const auto in = speechLike(3.0);
    for (double speed : {0.5, 1.25, 2.0, 3.0}) {
        INFO("speed " << speed);
        const auto whole = stretch(in, speed, 2, nullptr, int(in.size()));
        std::mt19937 rng(42);
        CHECK(stretch(in, speed, 2, &rng, 3000) == whole);
        CHECK(stretch(in, speed, 2, &rng, 17) == whole);
    }
}

TEST_CASE("time stretch: 1.0x is the identity (zero content latency)", "[stretch]") {
    const auto in = speechLike(2.0);
    const auto out = stretch(in, 1.0, 2);
    REQUIRE(out.size() == in.size());
    CHECK(maxDiff(in, out) < 1e-5);
}

TEST_CASE("time stretch: no clicks on a sine (bounded sample-to-sample jumps)", "[stretch]") {
    const double amp = 0.5;
    const double maxSlope = amp * 2 * kPi * 440.0 / kRate;  // of the input sine
    const auto in = sine(440, amp, 2.0);
    for (double speed : {0.5, 0.75, 1.5, 2.0, 4.0}) {
        INFO("speed " << speed);
        const auto out = stretch(in, speed, 2);
        double jump = 0;
        for (size_t i = 1; i < out.size() / 2; ++i) jump = std::max(jump, double(std::abs(out[i * 2] - out[(i - 1) * 2])));
        CHECK(jump < 1.25 * maxSlope);
    }
}

TEST_CASE("time stretch: stereo channels splice at the same points (phase-aligned)", "[stretch]") {
    // Right = -0.5 x left: identical splices keep that relation exactly.
    auto in = speechLike(2.0);
    for (size_t i = 0; i < in.size() / 2; ++i) in[i * 2 + 1] = -0.5f * in[i * 2];
    for (double speed : {0.5, 2.0}) {
        const auto out = stretch(in, speed, 2);
        bool exact = true;
        for (size_t i = 0; i < out.size() / 2; ++i) exact = exact && out[i * 2 + 1] == -0.5f * out[i * 2];
        CHECK(exact);
    }
    // Sine left, cosine right: still 90 degrees apart (uncorrelated, equal level).
    std::vector<float> q(size_t(2 * kRate) * 2);
    for (size_t i = 0; i < q.size() / 2; ++i) {
        q[i * 2] = float(0.5 * std::sin(2 * kPi * 440.0 * double(i) / kRate));
        q[i * 2 + 1] = float(0.5 * std::cos(2 * kPi * 440.0 * double(i) / kRate));
    }
    const auto out = stretch(q, 1.5, 2);
    const size_t a = size_t(0.1 * kRate), b = out.size() / 2 - size_t(0.1 * kRate);
    double lr = 0, ll = 0, rr = 0;
    for (size_t i = a; i < b; ++i) {
        lr += double(out[i * 2]) * out[i * 2 + 1];
        ll += double(out[i * 2]) * out[i * 2];
        rr += double(out[i * 2 + 1]) * out[i * 2 + 1];
    }
    CHECK(std::abs(lr) / std::sqrt(ll * rr) < 0.02);
    CHECK(std::abs(10 * std::log10(ll / rr)) < 0.2);
}

TEST_CASE("time stretch: silence in, silence out", "[stretch]") {
    std::vector<float> in(size_t(kRate) * 2, 0.0f);
    for (double speed : {0.5, 2.0}) {
        const auto out = stretch(in, speed, 2);
        CHECK(std::all_of(out.begin(), out.end(), [](float v) { return v == 0.0f; }));
    }
}

// Position bound of WSOLA (TimeStretch.h): |1/speed - 1| * H + D/speed output samples in
// the worst case: 9.3 ms at 2x, 26.7 ms at 0.5x (transients can sound early in slow
// motion, by up to a frame edge). Measured as the first sample above 0.2 (the burst is 0.8).
TEST_CASE("time stretch: bursts stay at their mapped positions over a long signal (no drift)", "[stretch]") {
    // 20 s: tone with a 10 ms burst every 0.5 s.
    const int64_t n = 20 * kRate;
    std::vector<float> in(static_cast<size_t>(n));
    for (int64_t i = 0; i < n; ++i) {
        const bool burst = i % (kRate / 2) < kRate / 100;
        in[size_t(i)] = burst ? (std::sin(2 * kPi * 1000.0 * double(i) / kRate) >= 0 ? 0.8f : -0.8f)
                              : float(0.05 * std::sin(2 * kPi * 440.0 * double(i) / kRate));
    }
    for (double speed : {0.5, 2.0}) {
        INFO("speed " << speed);
        const auto out = stretch(in, speed, 1);
        double worstMs = 0;
        for (int64_t b = kRate / 2; b < n - kRate / 2; b += kRate / 2) {
            const int64_t want = std::llround(double(b) / speed);
            const int64_t got = onset(out, 1, want - kRate / 20, want + kRate / 20, 0.2f);
            REQUIRE(got >= 0);
            worstMs = std::max(worstMs, std::abs(double(got - want)) * 1000.0 / kRate);
        }
        INFO("worst burst offset " << worstMs << " ms");
        CHECK(worstMs <= (speed >= 1 ? 10.0 : 16.0));
    }
}

// ---- the mixer: Preserve Pitch -----------------------------------------------------------

TEST_CASE("preserve pitch: a 200 % clip keeps 440 Hz and its bursts land on time across 20 s", "[stretch][media]") {
    RetimeFixture f(600);  // 20 s, bursts every second
    {
        Timeline tl = f.timeline();
        REQUIRE(tl.setSpeed(f.id, Rational(2, 1)));
    }
    REQUIRE(f.clip().preservePitch);  // the default
    REQUIRE(usesPitchPreservingRetime(f.clip()));
    const int64_t n = f.length();
    REQUIRE(std::abs(n - 10 * kRate) <= 1600);
    const auto out = f.render(0, n);
    double worstMs = 0;
    for (int k = 1; k < 20; ++k) {  // media burst k (k s) plays at k / 2 s
        const int64_t want = int64_t(k) * kRate / 2;
        const int64_t got = onset(out, 2, want - kRate / 20, want + kRate / 20, 0.2f);
        REQUIRE(got >= 0);
        worstMs = std::max(worstMs, std::abs(double(got - want)) * 1000.0 / kRate);
        // Tone between bursts: the original pitch.
        const double f0 = peakFrequency(out, 2, size_t(want + kRate / 20), size_t(want + kRate * 45 / 100), 300, 1000);
        INFO("burst " << k);
        CHECK(std::abs(f0 - 440.0) / 440.0 < 0.01);
    }
    INFO("worst burst offset " << worstMs << " ms");
    CHECK(worstMs <= 10.0);

    // Preserve Pitch off: resampled, so the tone is an octave up (the previous behaviour).
    f.clip().preservePitch = false;
    REQUIRE_FALSE(usesPitchPreservingRetime(f.clip()));
    const auto resampled = f.render(0, kRate);
    CHECK(std::abs(peakFrequency(resampled, 2, kRate / 20, kRate * 45 / 100, 300, 1000) - 880.0) < 4.0);
}

TEST_CASE("preserve pitch: a 50 % clip keeps 440 Hz; bursts on time", "[stretch][media]") {
    RetimeFixture f(150);
    {
        Timeline tl = f.timeline();
        REQUIRE(tl.setSpeed(f.id, Rational(1, 2)));
    }
    const auto out = f.render(0, f.length());
    for (int k = 1; k < 5; ++k) {  // media burst k s plays at 2k s
        const int64_t want = int64_t(k) * 2 * kRate;
        const int64_t got = onset(out, 2, want - kRate / 20, want + kRate / 20, 0.2f);
        REQUIRE(got >= 0);
        CHECK(std::abs(got - want) <= kRate * 16 / 1000);  // 16 ms at 50 % (see the bound above)
        CHECK(std::abs(peakFrequency(out, 2, size_t(want + kRate / 10), size_t(want + kRate), 300, 1000) - 440.0) < 4.4);
    }
}

TEST_CASE("preserve pitch: speed ramp segments keep the pitch and the burst positions; holds are silent", "[stretch][media]") {
    RetimeFixture f(150);
    {
        Timeline tl = f.timeline();
        Clip& c = f.clip();
        c.duration = FrameRate(30, 1).frameToTicks(120);
        REQUIRE(tl.addSpeedSegment(f.id, FrameRate(30, 1).frameToTicks(30)));
        REQUIRE(tl.setSegmentSpeed(f.id, 1, Rational(2, 1)));  // media 30..120 in timeline 30..75
    }
    REQUIRE(usesPitchPreservingRetime(f.clip()));
    const int64_t n = 48000 * 75 / 30;
    const auto out = f.render(0, n);
    // Bursts at media frames 30, 60, 90 play at timeline frames 30, 45, 60.
    for (int64_t want : {48000, 72000, 96000}) {
        const int64_t got = onset(out, 2, want - kRate / 20, want + kRate / 20, 0.2f);
        REQUIRE(got >= 0);
        CHECK(std::abs(got - want) <= kRate / 100);
    }
    // 100 % segment and 200 % segment: both at the original pitch.
    CHECK(std::abs(peakFrequency(out, 2, 4800, 44000, 300, 1000) - 440.0) < 4.4);
    CHECK(std::abs(peakFrequency(out, 2, 50000, 70000, 300, 1000) - 440.0) < 4.4);
    // Hold: the first 30 frames frozen on media frame 0 -> silence there.
    {
        Timeline tl = f.timeline();
        REQUIRE(tl.setSegmentSpeed(f.id, 0, Rational(0, 1)));
    }
    const auto held = f.render(0, kRate);
    CHECK(std::all_of(held.begin(), held.end(), [](float v) { return v == 0.0f; }));
}

TEST_CASE("preserve pitch: mixer output does not depend on the chunk size; seeks re-anchor deterministically", "[stretch][media]") {
    RetimeFixture f(300);
    {
        Timeline tl = f.timeline();
        REQUIRE(tl.setSpeed(f.id, Rational(3, 2)));
    }
    const int64_t n = 4 * kRate;
    const auto one = f.render(0, n, 1024);  // playback chunks
    CHECK(f.render(0, n, 1600) == one);     // export: one frame per call
    CHECK(f.render(0, n, 333) == one);
    CHECK(f.render(0, n, int(n)) == one);

    // Random access (fresh mixer at arbitrary positions): re-anchored at the seek. Same
    // positions, pitch and level as uninterrupted rendering; splices may differ, so the
    // samples are not identical. Bound: burst onsets within 10 ms of each other (both are
    // within the position bound of the mapping), tone within 1 %, 20 ms RMS of the tone
    // within 1.5 dB (windows near a burst excluded). Two seeks to the same position give
    // identical output.
    const auto full = f.render(0, f.length());
    for (int64_t pos : {int64_t(31234), int64_t(kRate * 2 + 777), int64_t(kRate * 5 + 12345)}) {
        INFO("seek to " << pos);
        const int64_t len = kRate;
        const auto seeked = f.render(pos, len, 1024);
        CHECK(f.render(pos, len, 700) == seeked);
        std::vector<float> ref(full.begin() + std::ptrdiff_t(pos * 2), full.begin() + std::ptrdiff_t((pos + len) * 2));
        const int64_t a = onset(ref, 2, 0, len, 0.2f), b = onset(seeked, 2, 0, len, 0.2f);
        REQUIRE(a >= 0);
        CHECK(std::abs(a - b) <= kRate / 100);
        const size_t t0 = size_t(a + kRate / 20), t1 = size_t(std::min<int64_t>(len, a + kRate / 2));
        CHECK(std::abs(peakFrequency(seeked, 2, t0, t1, 300, 1000) - peakFrequency(ref, 2, t0, t1, 300, 1000)) < 4.4);
        // Burst onsets of the 1.5x clip: media k s -> timeline k / 1.5 s.
        auto nearBurst = [&](int64_t s0, int64_t s1) {
            for (int k = 0; k < 10; ++k) {
                const int64_t b = int64_t(k) * kRate * 2 / 3 - pos;
                if (s1 > b - kRate / 25 && s0 < b + kRate / 25) return true;
            }
            return false;
        };
        double worst = 0;
        for (size_t w = 960; w + 960 <= size_t(len); w += 960) {
            if (nearBurst(int64_t(w), int64_t(w + 960))) continue;
            worst = std::max(worst, std::abs(20 * std::log10((rms(seeked, 2, w, w + 960) + 1e-9) / (rms(ref, 2, w, w + 960) + 1e-9))));
        }
        CHECK(worst < 1.5);
    }
}

TEST_CASE("preserve pitch: export audio equals the preview mixer", "[stretch][media]") {
    RetimeFixture f(120);
    {
        Timeline tl = f.timeline();
        REQUIRE(tl.setSpeed(f.id, Rational(2, 1)));
    }
    ExportSettings s;
    s.path = pathToUtf8(workDir() / "stretch-export.mov");
    s.codec = VideoCodec::FFV1;
    s.audioCodec = AudioCodec::PCM16;
    auto res = exportSequence(f.proj, f.seq, s);
    INFO(res.error);
    REQUIRE(res.ok);
    const int64_t n = f.length() - 1600;
    const auto preview = f.render(0, n, 1024);
    AudioDecoder dec;
    REQUIRE(dec.open(s.path, kRate, 2));
    std::vector<float> exported(size_t(n) * 2);
    dec.read(0, int(n), exported.data());
    CHECK(maxDiff(preview, exported) < 2.0 / 32768);  // 16-bit quantisation only
}

// ---- transport audio (J/K/L shuttle) --------------------------------------------------------

TEST_CASE("transport: 2x shuttle is time-stretched (pitch kept, timeline positions mapped)", "[stretch][media]") {
    RetimeFixture f(300);  // 10 s at 100 %
    AudioMixer mixer(kRate, 2);
    TransportAudio tr(kRate, 2);
    const int64_t start = kRate / 2;
    tr.start(start, 2.0);
    CHECK(tr.mode() == TransportAudio::Mode::Stretch);
    const int64_t n = 4 * kRate;  // 8 s of timeline
    std::vector<float> out(size_t(n) * 2);
    for (int64_t i = 0; i < n; i += 1024) tr.render(mixer, f.proj, f.seq, int(std::min<int64_t>(1024, n - i)), out.data() + i * 2);
    for (int k = 1; k < 8; ++k) {  // timeline burst at k s is heard at output (k s - start) / 2
        const int64_t want = (int64_t(k) * kRate - start) / 2;
        CHECK(tr.timelineSampleAt(want) == int64_t(k) * kRate);
        const int64_t got = onset(out, 2, want - kRate / 20, want + kRate / 20, 0.2f);
        REQUIRE(got >= 0);
        CHECK(std::abs(got - want) <= kRate / 100);
        CHECK(std::abs(peakFrequency(out, 2, size_t(want + kRate / 20), size_t(want + kRate * 4 / 10), 300, 1000) - 440.0) < 4.4);
    }
}

TEST_CASE("transport: reverse plays the timeline backwards; fast shuttle plays pitch-correct grains", "[stretch][media]") {
    RetimeFixture f(150);
    AudioMixer ref(kRate, 2);
    const int64_t start = 4 * kRate;
    std::vector<float> forward(size_t(start) * 2);
    ref.mix(f.proj, f.seq, 0, int(start), forward.data());

    AudioMixer mixer(kRate, 2);
    TransportAudio tr(kRate, 2);
    tr.start(start, -1.0);
    CHECK(tr.mode() == TransportAudio::Mode::Reverse);
    const int64_t n = 3 * kRate;
    std::vector<float> out(size_t(n) * 2);
    for (int64_t i = 0; i < n; i += 1024) tr.render(mixer, f.proj, f.seq, int(std::min<int64_t>(1024, n - i)), out.data() + i * 2);
    // -1x: output sample j is timeline sample start - 1 - j (the windows sum to one).
    double d = 0;
    for (int64_t j = 0; j < n; ++j)
        for (int c = 0; c < 2; ++c) d = std::max(d, double(std::abs(out[size_t(j) * 2 + size_t(c)] - forward[size_t(start - 1 - j) * 2 + size_t(c)])));
    CHECK(d < 1e-5);
    CHECK(tr.timelineSampleAt(kRate) == start - kRate);

    // 8x forward: 70 ms grains at 1x pitch from the current position.
    tr.start(0, 8.0);
    CHECK(tr.mode() == TransportAudio::Mode::Scrub);
    std::vector<float> fast(size_t(kRate / 2) * 2);
    tr.render(mixer, f.proj, f.seq, kRate / 2, fast.data());
    CHECK(rms(fast, 2, 0, size_t(kRate / 2)) > 0.01);
    // Between bursts the grains carry the tone at its own pitch (not 8 x 440 Hz).
    const auto tone = [&] {
        std::vector<float> v(size_t(kRate) * 2);
        TransportAudio t2(kRate, 2);
        t2.start(kRate / 10, 8.0);  // 0.1 s .. 0.1 + 8 * 0.1 s: no burst until 1 s
        AudioMixer m2(kRate, 2);
        t2.render(m2, f.proj, f.seq, kRate / 10, v.data());
        return v;
    }();
    CHECK(std::abs(peakFrequency(tone, 2, 0, size_t(kRate / 10), 300, 4000) - 440.0) < 8.0);

    // -4x: reverse grains from the backwards block cache.
    tr.start(start, -4.0);
    std::vector<float> rev4(size_t(kRate / 2) * 2);
    tr.render(mixer, f.proj, f.seq, kRate / 2, rev4.data());
    CHECK(rms(rev4, 2, 0, size_t(kRate / 2)) > 0.01);
}
