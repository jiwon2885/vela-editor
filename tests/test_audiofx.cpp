// Audio effects: DSP accuracy (synthetic signals), chunk-size independence, latency
// compensation and the AudioMixer integration (generated media), project round trip.
#include "vela/core/ProjectIO.h"
#include "vela/core/Timeline.h"
#include "vela/media/AudioEffects.h"
#include "vela/media/Export.h"
#include "vela/media/Media.h"
#include "vela/media/Render.h"
#include "vela/media/TestMedia.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <random>
#include <vector>

using namespace vela;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {

constexpr int kRate = 48000;
constexpr double kPi = std::numbers::pi;

std::vector<float> sine(double freq, double amp, double seconds, int ch = 2) {
    const size_t n = size_t(seconds * kRate);
    std::vector<float> v(n * size_t(ch));
    for (size_t i = 0; i < n; ++i)
        for (int c = 0; c < ch; ++c) v[i * size_t(ch) + size_t(c)] = float(amp * std::sin(2 * kPi * freq * double(i) / kRate));
    return v;
}

// RMS level (dBFS re. full-scale sine = peak convention: +3 dB) of channel `c` over
// frames [from, to).
double rmsDb(const std::vector<float>& v, int ch, size_t from, size_t to, int c = 0) {
    double s = 0;
    for (size_t i = from; i < to; ++i) s += double(v[i * size_t(ch) + size_t(c)]) * v[i * size_t(ch) + size_t(c)];
    return 10.0 * std::log10(std::max(1e-30, s / double(to - from)));
}

double peakDb(const std::vector<float>& v, int ch, size_t from, size_t to) {
    double p = 0;
    for (size_t i = from * size_t(ch); i < to * size_t(ch); ++i) p = std::max(p, double(std::abs(v[i])));
    return 20.0 * std::log10(std::max(1e-30, p));
}

Effect fx(const std::string& type, std::initializer_list<std::pair<const char*, double>> params = {}) {
    Effect e = makeAudioEffect(type);
    REQUIRE(e.params.size() == findAudioEffect(type)->params.size());
    for (const auto& [k, v] : params) {
        REQUIRE(e.params.count(k));
        e.params[k].value = v;
    }
    return e;
}

// Gain (dB) applied by `effects` to a steady sine, measured after 0.5 s of settling.
double sineGainDb(const std::vector<Effect>& effects, double freq) {
    auto in = sine(freq, 0.25, 1.5);
    auto out = in;
    processAudioEffectsOffline(effects, kRate, 2, out);
    const size_t a = size_t(0.5 * kRate), b = in.size() / 2;
    return rmsDb(out, 2, a, b) - rmsDb(in, 2, a, b);
}

std::vector<float> processChunked(const std::vector<Effect>& effects, std::vector<float> buf, int ch, std::mt19937& rng,
                                  int maxChunk) {
    AudioFxChain chain(kRate, ch);
    chain.configure(effects);
    const size_t n = buf.size() / size_t(ch);
    std::uniform_int_distribution<int> len(1, maxChunk);
    for (size_t i = 0; i < n;) {
        const int m = int(std::min<size_t>(size_t(len(rng)), n - i));
        chain.process(effects, buf.data() + i * size_t(ch), m, samplesToTicks(int64_t(i), kRate));
        i += size_t(m);
    }
    return buf;
}

// ---- generated media (see test_media.cpp) -------------------------------------------

fs::path workDir() {
    static fs::path d = [] {
        auto p = fs::temp_directory_path() / ("vela-audiofx-" + std::to_string(std::random_device{}()));
        fs::remove_all(p);
        fs::create_directories(p);
        return p;
    }();
    return d;
}

Asset importClip(Project& proj, const std::string& name, int64_t frames) {
    auto path = pathToUtf8(workDir() / name);
    if (!fs::exists(pathFromUtf8(path))) {
        TestPattern p;
        p.width = 160;
        p.height = 90;
        p.frames = frames;
        p.codec = VideoCodec::FFV1;
        p.audioCodec = AudioCodec::PCM16;  // lossless: exact sample comparisons
        REQUIRE(generateTestMedia(path, p));
    }
    auto r = probeMedia(path);
    REQUIRE(r.ok);
    Asset a;
    a.id = proj.allocateId();
    a.path = path;
    a.name = name;
    a.info = r.info;
    proj.assets[a.id] = a;
    return a;
}

struct MixFixture {
    Project proj;
    Sequence seq;
    ObjectId clipId = 0;
    explicit MixFixture(int64_t frames = 150) {
        Asset a = importClip(proj, "fx-src-" + std::to_string(frames) + ".mov", frames);
        seq.format = {160, 90, FrameRate(30, 1)};
        Timeline tl(seq, proj.nextId);
        Clip c = tl.makeMediaClip(a, 0, a.info.duration);
        clipId = c.id;
        REQUIRE(tl.append(c));
    }
    Clip& clip() { return seq.primary.at(0); }
    std::vector<float> render(int64_t from, int64_t frames, int chunk = 0) {
        AudioMixer mix(kRate, 2);
        std::vector<float> out(size_t(frames) * 2);
        if (chunk <= 0) {
            mix.mix(proj, seq, from, int(frames), out.data());
        } else {
            for (int64_t i = 0; i < frames; i += chunk) {
                const int m = int(std::min<int64_t>(chunk, frames - i));
                mix.mix(proj, seq, from + i, m, out.data() + size_t(i) * 2);
            }
        }
        return out;
    }
};

double maxDiff(const std::vector<float>& a, const std::vector<float>& b, size_t from = 0, size_t to = SIZE_MAX) {
    to = std::min({to, a.size(), b.size()});
    double d = 0;
    for (size_t i = from; i < to; ++i) d = std::max(d, double(std::abs(a[i] - b[i])));
    return d;
}

}  // namespace

TEST_CASE("audio effect registry: every effect has sane parameters", "[audiofx]") {
    REQUIRE(audioEffectSpecs().size() >= 8);
    for (const auto& s : audioEffectSpecs()) {
        INFO(s.type);
        CHECK(findAudioEffect(s.type) == &s);
        for (const auto& p : s.params) {
            CHECK(p.min < p.max);
            CHECK(p.def >= p.min);
            CHECK(p.def <= p.max);
        }
        // Defaults are neutral for the corrective effects (adding one changes nothing audible).
        if (s.type == "eq" || s.type == "gain" || s.type == "pan") CHECK(std::abs(sineGainDb({makeAudioEffect(s.type)}, 1000)) < 0.05);
    }
    CHECK(findAudioEffect("blur") == nullptr);
    CHECK(audioFxSignature({fx("eq"), fx("gain")}) == "eq|gain|");
    Effect off = fx("gain");
    off.enabled = false;
    CHECK(audioFxSignature({off, fx("eq")}) == "eq|");
    CHECK_FALSE(hasActiveAudioEffects({off}));
    // A chain keeps its state only while the enabled types sit at the same list positions.
    AudioFxChain chain(kRate, 2);
    chain.configure({fx("gain"), fx("eq")});
    CHECK(chain.matches({fx("gain"), fx("eq")}));
    CHECK(chain.matches({fx("gain", {{"gain", 3}}), fx("eq"), off}));  // parameters / trailing disabled: same layout
    CHECK_FALSE(chain.matches({fx("eq"), fx("gain")}));
    CHECK_FALSE(chain.matches({off, fx("gain"), fx("eq")}));  // shifted positions
    CHECK_FALSE(chain.matches({fx("gain")}));
}

TEST_CASE("EQ: peak band boosts its frequency, far frequencies unchanged", "[audiofx]") {
    const std::vector<Effect> peak{fx("eq", {{"midFreq", 1000}, {"midGain", 12}, {"midQ", 2}})};
    CHECK(sineGainDb(peak, 1000) == Approx(12).margin(1.0));
    CHECK(std::abs(sineGainDb(peak, 100)) < 0.5);
    CHECK(std::abs(sineGainDb(peak, 10000)) < 0.5);
    const std::vector<Effect> cut{fx("eq", {{"midFreq", 2000}, {"midGain", -12}, {"midQ", 1}})};
    CHECK(sineGainDb(cut, 2000) == Approx(-12).margin(1.0));

    const std::vector<Effect> shelves{fx("eq", {{"lowFreq", 200}, {"lowGain", 6}, {"highFreq", 4000}, {"highGain", -6}})};
    CHECK(sineGainDb(shelves, 20) == Approx(6).margin(1.0));
    CHECK(sineGainDb(shelves, 16000) == Approx(-6).margin(1.0));
    CHECK(std::abs(sineGainDb(shelves, 1000)) < 0.6);
}

TEST_CASE("high-pass and low-pass attenuate at 12 dB/octave", "[audiofx]") {
    const std::vector<Effect> hp{fx("highpass", {{"cutoff", 1000}})};
    CHECK(sineGainDb(hp, 100) < -35);
    CHECK(sineGainDb(hp, 1000) == Approx(-3).margin(0.5));  // Butterworth: -3 dB at the cutoff
    CHECK(std::abs(sineGainDb(hp, 10000)) < 0.5);
    const std::vector<Effect> lp{fx("lowpass", {{"cutoff", 1000}})};
    CHECK(sineGainDb(lp, 10000) < -35);
    CHECK(std::abs(sineGainDb(lp, 100)) < 0.5);
    // Octave slope: 2 kHz vs 4 kHz above a 1 kHz low-pass differ by ~12 dB.
    CHECK(sineGainDb(lp, 2000) - sineGainDb(lp, 4000) == Approx(12).margin(1.5));
}

TEST_CASE("compressor follows its static curve", "[audiofx]") {
    // -10 dBFS sine, threshold -20, ratio 4: 10 dB over -> 2.5 dB over -> -17.5 dBFS.
    const double amp = std::pow(10.0, -10.0 / 20.0);
    auto buf = sine(1000, amp, 1.5);
    processAudioEffectsOffline({fx("compressor", {{"threshold", -20}, {"ratio", 4}, {"attack", 10}, {"release", 100}})}, kRate, 2,
                               buf);
    CHECK(peakDb(buf, 2, size_t(1.0 * kRate), size_t(1.5 * kRate)) == Approx(-17.5).margin(1.0));
    // Below the threshold (and the knee) nothing changes; makeup gain adds on top.
    auto quiet = sine(1000, std::pow(10.0, -30.0 / 20.0), 1.0);
    processAudioEffectsOffline({fx("compressor", {{"threshold", -20}, {"ratio", 4}, {"makeup", 6}})}, kRate, 2, quiet);
    CHECK(peakDb(quiet, 2, size_t(0.5 * kRate), size_t(1.0 * kRate)) == Approx(-24).margin(0.2));
}

TEST_CASE("limiter never exceeds its ceiling", "[audiofx]") {
    std::mt19937 rng(7);
    std::normal_distribution<float> noise(0.0f, 0.6f);
    std::vector<float> buf(size_t(kRate) * 2 * 2);
    for (size_t i = 0; i < buf.size(); ++i) buf[i] = noise(rng) * (i % 9600 < 400 ? 4.0f : 1.0f);  // loud bursts
    for (double ceiling : {-1.0, -6.0}) {
        auto out = buf;
        processAudioEffectsOffline({fx("limiter", {{"ceiling", ceiling}, {"release", 50}})}, kRate, 2, out);
        const float lim = float(std::pow(10.0, ceiling / 20.0));
        float peak = 0;
        for (float v : out) peak = std::max(peak, std::abs(v));
        CHECK(peak <= lim);
        CHECK(peak > lim * 0.99f);  // it limits, it does not just attenuate everything
    }
    // Quiet material passes untouched.
    auto quiet = sine(440, 0.3, 0.5);
    auto out = quiet;
    processAudioEffectsOffline({fx("limiter", {{"ceiling", -1}})}, kRate, 2, out);
    CHECK(maxDiff(quiet, out) < 1e-6);
}

TEST_CASE("noise reduction improves SNR by >= 6 dB and keeps the tone level", "[audiofx]") {
    // Speech-like test signal: 1 kHz tone bursts (0.4 s on / 0.4 s off) in white noise.
    // The noise estimate is adaptive (minimum statistics), so it needs the pauses.
    const size_t n = size_t(6 * kRate);
    std::mt19937 rng(42);
    std::normal_distribution<double> noise(0.0, 0.05);
    std::vector<float> tone(n * 2), noisy(n * 2);
    for (size_t i = 0; i < n; ++i) {
        const double t = double(i) / kRate;
        const double s = std::fmod(t, 0.8) < 0.4 ? 0.25 * std::sin(2 * kPi * 1000 * t) : 0.0;
        for (int c = 0; c < 2; ++c) {
            tone[i * 2 + size_t(c)] = float(s);
            noisy[i * 2 + size_t(c)] = float(s + noise(rng));
        }
    }
    auto out = noisy;
    processAudioEffectsOffline({fx("noise-reduction", {{"amount", 1.0}, {"sensitivity", 0.5}})}, kRate, 2, out);
    for (int c = 0; c < 2; ++c) {
        double sig = 0, nIn = 0, nOut = 0, corr = 0;
        for (size_t i = size_t(2 * kRate); i < n; ++i) {  // after the noise estimate has settled
            const size_t k = i * 2 + size_t(c);
            sig += double(tone[k]) * tone[k];
            nIn += double(noisy[k] - tone[k]) * (noisy[k] - tone[k]);
            nOut += double(out[k] - tone[k]) * (out[k] - tone[k]);  // residual noise + tone distortion
            corr += double(out[k]) * tone[k];
        }
        const double snrIn = 10 * std::log10(sig / nIn), snrOut = 10 * std::log10(sig / nOut);
        INFO("channel " << c << ": SNR " << snrIn << " dB -> " << snrOut << " dB");
        CHECK(snrOut - snrIn >= 6.0);
        CHECK(std::abs(10 * std::log10(corr / sig)) <= 1.5);  // tone level (the output's tone component)
    }
}

TEST_CASE("noise reduction at amount 0 is a pure, compensated delay", "[audiofx]") {
    auto in = sine(440, 0.3, 1.0);
    auto out = in;
    processAudioEffectsOffline({fx("noise-reduction", {{"amount", 0.0}})}, kRate, 2, out);
    CHECK(maxDiff(in, out) < 1e-5);  // perfect reconstruction, sample-aligned
    AudioFxChain chain(kRate, 2);
    chain.configure({fx("noise-reduction")});
    CHECK(chain.latency() == kNoiseReductionLatency);
    CHECK(chain.preroll() > kRate);  // primes the ~1.2 s noise estimate after a seek
}

TEST_CASE("audio effects are independent of the processing chunk size", "[audiofx]") {
    std::mt19937 rng(3);
    std::normal_distribution<double> noise(0.0, 0.1);
    const size_t n = size_t(2.5 * kRate);
    std::vector<float> in(n * 2);
    for (size_t i = 0; i < n; ++i)
        for (int c = 0; c < 2; ++c)
            in[i * 2 + size_t(c)] = float((std::fmod(double(i) / kRate, 0.5) < 0.25 ? 0.5 : 0.05) *
                                              std::sin(2 * kPi * (300 + 200 * c) * double(i) / kRate) +
                                          noise(rng));
    Effect gain = fx("gain");
    gain.params["gain"].keys = {{0, -6.0}, {kTicksPerSecond, 6.0}};  // keyframed: evaluated at fixed control points
    const std::vector<Effect> chain{fx("highpass", {{"cutoff", 60}}),
                                    fx("eq", {{"midGain", 6}, {"lowGain", -3}, {"highGain", 3}}),
                                    fx("noise-reduction"),
                                    fx("compressor", {{"threshold", -24}, {"ratio", 3}}),
                                    gain,
                                    fx("pan", {{"pan", -0.3}}),
                                    fx("limiter", {{"ceiling", -3}})};
    std::mt19937 r1(1), r2(2);
    auto whole = processChunked(chain, in, 2, r1, int(n));  // effectively one call... or a few
    AudioFxChain single(kRate, 2);
    single.configure(chain);
    auto one = in;
    single.process(chain, one.data(), int(n), 0);
    auto small = processChunked(chain, in, 2, r2, 37);
    auto medium = processChunked(chain, in, 2, r2, 1500);
    CHECK(maxDiff(one, small) < 1e-4);
    CHECK(maxDiff(one, medium) < 1e-4);
    CHECK(maxDiff(one, whole) < 1e-4);
    CHECK(maxDiff(one, in) > 0.01);  // the chain did something
}

TEST_CASE("audio effects survive the project file round trip", "[audiofx]") {
    Project p;
    Sequence s;
    s.id = p.allocateId();
    s.masterLimiter = false;
    Clip c;
    c.id = p.allocateId();
    c.duration = kTicksPerSecond;
    Effect eq = makeAudioEffect("eq");
    eq.params["midGain"].keys = {{0, 0.0, Interp::Linear}, {kTicksPerSecond / 2, 9.5, Interp::Ease}};
    Effect nr = makeAudioEffect("noise-reduction");
    nr.enabled = false;
    c.audioEffects = {eq, nr, makeAudioEffect("limiter")};
    c.effects = {Effect{"blur", true, {{"radius", EffectParam{3, {}}}}, ""}};
    s.primary.push_back(c);
    p.sequences.push_back(s);
    Project q;
    REQUIRE(projectFromJson(projectToJson(p, {}), q, {}));
    REQUIRE(q.sequences.size() == 1);
    CHECK(q.sequences[0] == p.sequences[0]);
    CHECK_FALSE(q.sequences[0].masterLimiter);
    CHECK(q.sequences[0].primary[0].audioEffects == c.audioEffects);
    CHECK(q.sequences[0].primary[0].effects == c.effects);

    // Older version-2 files have no "audioEffects" / "masterLimiter": defaults apply.
    p.sequences[0].primary[0].audioEffects.clear();
    p.sequences[0].masterLimiter = true;
    std::string json = projectToJson(p, {});
    CHECK(json.find("audioEffects") == std::string::npos);
    CHECK(json.find("masterLimiter") == std::string::npos);
    REQUIRE(projectFromJson(json, q, {}));
    CHECK(q.sequences[0].primary[0].audioEffects.empty());
    CHECK(q.sequences[0].masterLimiter);
}

TEST_CASE("timeline: through edits need equal audio effects; split keeps them", "[audiofx]") {
    Project p;
    Asset a;
    a.id = p.allocateId();
    a.info.hasAudio = true;
    a.info.duration = 10 * kTicksPerSecond;
    p.assets[a.id] = a;
    Sequence seq;
    Timeline tl(seq, p.nextId);
    Clip c = tl.makeMediaClip(a, 0, 4 * kTicksPerSecond);
    c.audioEffects = {makeAudioEffect("compressor")};
    REQUIRE(tl.append(c));
    REQUIRE(tl.blade(2 * kTicksPerSecond));
    REQUIRE(seq.primary.size() == 2);
    CHECK(seq.primary[1].audioEffects == c.audioEffects);
    std::vector<Effect> other{makeAudioEffect("gain")};
    REQUIRE(tl.setAudioEffects(seq.primary[1].id, other));
    CHECK_FALSE(tl.joinThroughEdit(seq.primary[0].id));
    REQUIRE(tl.setAudioEffects(seq.primary[1].id, c.audioEffects));
    CHECK(tl.joinThroughEdit(seq.primary[0].id));
    CHECK(seq.primary.size() == 1);
}

TEST_CASE("mixer applies clip audio effects before volume", "[audiofx][media]") {
    MixFixture f;
    const int64_t from = 6000, n = 30000;  // 0.125 s .. 0.75 s: tone only (bursts are at 0 s and 1 s)
    auto plain = f.render(from, n);
    f.clip().audioEffects = {fx("gain", {{"gain", -12}})};
    auto quiet = f.render(from, n);
    CHECK(rmsDb(quiet, 2, 1000, size_t(n)) - rmsDb(plain, 2, 1000, size_t(n)) == Approx(-12).margin(0.1));
    // Effects come before the clip volume: both apply.
    f.clip().settings.volumeDb = 6;
    auto both = f.render(from, n);
    CHECK(rmsDb(both, 2, 1000, size_t(n)) - rmsDb(plain, 2, 1000, size_t(n)) == Approx(-6).margin(0.1));
    // A disabled effect is bypassed.
    f.clip().settings.volumeDb = 0;
    f.clip().audioEffects[0].enabled = false;
    CHECK(maxDiff(f.render(from, n), plain) < 1e-6);
    // A low-pass at 200 Hz takes the 440 Hz tone down by >= 10 dB.
    f.clip().audioEffects = {fx("lowpass", {{"cutoff", 200}})};
    auto lp = f.render(from, n);
    CHECK(rmsDb(lp, 2, 2000, size_t(n)) - rmsDb(plain, 2, 2000, size_t(n)) < -10);
}

TEST_CASE("mixer compensates effect latency (output stays sample-aligned)", "[audiofx][media]") {
    MixFixture f;
    const int64_t n = 2 * kRate;  // includes the sync bursts at 0 s and 1 s (sharp edges)
    auto plain = f.render(0, n);
    f.clip().audioEffects = {fx("noise-reduction", {{"amount", 0.0}})};  // identity + 1024-sample delay
    CHECK(maxDiff(f.render(0, n), plain) < 1e-4);
    CHECK(maxDiff(f.render(0, n, 1024), plain) < 1e-4);   // playback chunking
    CHECK(maxDiff(f.render(0, n, 1600), plain) < 1e-4);   // export: one video frame per call
    // A seek into the middle (fresh mixer, pre-roll from the clip audio) is aligned too.
    auto mid = f.render(kRate / 2, kRate);
    CHECK(maxDiff(mid, std::vector<float>(plain.begin() + kRate, plain.begin() + 3 * kRate)) < 1e-4);
}

TEST_CASE("mixer output with effects does not depend on the mix chunk size", "[audiofx][media]") {
    MixFixture f;
    f.clip().audioEffects = {fx("eq", {{"midGain", 9}, {"midFreq", 440}}), fx("noise-reduction"),
                             fx("compressor", {{"threshold", -30}, {"ratio", 6}, {"makeup", 6}}), fx("limiter", {{"ceiling", -6}})};
    f.clip().settings.fadeIn = kTicksPerSecond / 4;
    const int64_t n = 3 * kRate;
    auto one = f.render(0, n);
    CHECK(maxDiff(one, f.render(0, n, 1024)) < 1e-4);
    CHECK(maxDiff(one, f.render(0, n, 1600)) < 1e-4);
    CHECK(maxDiff(one, f.render(0, n, 333)) < 1e-4);
    // Limiter in the chain: nothing above -6 dBFS (before the fade-free master bus).
    CHECK(peakDb(one, 2, 0, size_t(n)) <= -6.0 + 1e-3);

    // A seek primes filters and dynamics from the preceding clip audio: the result matches
    // uninterrupted rendering (noise reduction aside, whose estimate window phase differs).
    f.clip().audioEffects = {fx("eq", {{"midGain", 9}, {"midFreq", 440}}), fx("compressor", {{"threshold", -30}, {"ratio", 6}})};
    auto cont = f.render(0, n);
    auto seeked = f.render(int64_t(1.5 * kRate), int64_t(1.5 * kRate));
    CHECK(maxDiff(seeked, std::vector<float>(cont.begin() + std::ptrdiff_t(1.5 * kRate) * 2, cont.end())) < 1e-3);
}

TEST_CASE("master limiter keeps the mix at -1 dBFS; hard clip when disabled", "[audiofx][media]") {
    MixFixture f;
    f.clip().settings.volumeDb = 12;  // bursts 0.8 -> 3.2, tone 0.05 -> 0.2
    const int64_t n = int64_t(1.2 * kRate);
    auto limited = f.render(0, n);
    CHECK(peakDb(limited, 2, 0, size_t(n)) <= -1.0 + 1e-3);
    // The tone between the bursts is untouched once the limiter released (50 ms).
    f.seq.masterLimiter = false;
    auto clipped = f.render(0, n);
    float peak = 0;
    for (float v : clipped) peak = std::max(peak, std::abs(v));
    CHECK(peak == 1.0f);  // hard clip only
    CHECK(maxDiff(limited, clipped, size_t(0.5 * kRate) * 2, size_t(0.9 * kRate) * 2) < 1e-6);
}

TEST_CASE("export renders clip audio effects exactly like the preview mixer", "[audiofx][media]") {
    MixFixture f(60);
    f.clip().audioEffects = {fx("eq", {{"midFreq", 440}, {"midGain", 6}}), fx("noise-reduction", {{"amount", 0.5}}),
                             fx("compressor", {{"threshold", -30}})};
    ExportSettings s;
    s.path = pathToUtf8(workDir() / "fx-export.mov");
    s.codec = VideoCodec::FFV1;
    s.audioCodec = AudioCodec::PCM16;  // lossless audio: compare samples
    auto res = exportSequence(f.proj, f.seq, s);
    INFO(res.error);
    REQUIRE(res.ok);
    const int64_t n = 2 * kRate;
    auto preview = f.render(0, n, 1024);  // playback-style chunks
    AudioDecoder dec;
    REQUIRE(dec.open(s.path, kRate, 2));
    std::vector<float> exported(size_t(n) * 2);
    dec.read(0, int(n), exported.data());
    CHECK(maxDiff(preview, exported) < 2.0 / 32768);  // 16-bit quantisation only
    CHECK(maxDiff(preview, f.render(0, n, 0)) < 1e-4);
}
