#include "vela/ai/Loudness.h"

#include <ebur128.h>

#include <algorithm>
#include <cmath>
#include <memory>

namespace vela::ai {

namespace {

struct Ebur {
    ebur128_state* st = nullptr;
    int channels = 0;
    int rate = 0;
    uint64_t frames = 0;
    Ebur(int ch, int sr) : channels(ch), rate(sr) {
        st = ebur128_init(unsigned(ch), static_cast<unsigned long>(sr), EBUR128_MODE_I | EBUR128_MODE_LRA | EBUR128_MODE_SAMPLE_PEAK);
    }
    ~Ebur() {
        if (st) ebur128_destroy(&st);
    }
    Ebur(const Ebur&) = delete;
    Ebur& operator=(const Ebur&) = delete;
    bool add(const float* s, size_t n) {
        frames += n;
        return ebur128_add_frames_float(st, s, n) == EBUR128_SUCCESS;
    }
    LoudnessResult result() const {
        LoudnessResult r;
        r.seconds = double(frames) / double(rate);
        double v = 0;
        if (ebur128_loudness_global(st, &v) != EBUR128_SUCCESS) {
            r.error = "Loudness measurement failed";
            return r;
        }
        r.integratedLufs = v;
        if (ebur128_loudness_range(st, &v) == EBUR128_SUCCESS) r.loudnessRangeLu = v;
        double peak = 0;
        for (int c = 0; c < channels; ++c) {
            double p = 0;
            if (ebur128_sample_peak(st, unsigned(c), &p) == EBUR128_SUCCESS) peak = std::max(peak, p);
        }
        r.samplePeakDb = peak > 0 ? 20.0 * std::log10(peak) : -HUGE_VAL;
        r.ok = true;
        return r;
    }
};

}  // namespace

LoudnessResult measureLoudness(const float* interleaved, size_t frames, int channels, int sampleRate) {
    Ebur e(channels, sampleRate);
    if (!e.st) return {false, false, "Cannot initialise the loudness meter"};
    if (frames && !e.add(interleaved, frames)) return {false, false, "Loudness measurement failed"};
    return e.result();
}

LoudnessResult measureSequenceLoudness(const Project& project, const Sequence& seq, const std::set<ObjectId>* only,
                                       const ProgressFn& progress) {
    const int ch = std::clamp(seq.audioChannels, 1, 2);
    const int rate = 48000;
    Ebur e(ch, rate);
    if (!e.st) return {false, false, "Cannot initialise the loudness meter"};
    const Sequence solo = only ? soloAudio(seq, *only) : Sequence{};
    const Sequence& src = only ? solo : seq;
    bool ok = streamSequenceAudio(
        project, src, {0, sequenceDuration(seq)}, rate, ch, [&](const float* s, int n) { return e.add(s, size_t(n)); },
        progress);
    if (!ok) {
        LoudnessResult r;
        r.cancelled = true;
        r.error = "Cancelled";
        return r;
    }
    return e.result();
}

LoudnessResult measureFileLoudness(const std::string& path, const ProgressFn& progress) {
    Ebur e(2, 48000);
    if (!e.st) return {false, false, "Cannot initialise the loudness meter"};
    std::string err;
    bool ok = streamFileAudio(
        path, {0, 0}, 48000, 2, [&](const float* s, int n) { return e.add(s, size_t(n)); }, progress, &err);
    if (!ok) {
        LoudnessResult r;
        r.error = err.empty() ? "Cancelled" : err;
        r.cancelled = err.empty();
        return r;
    }
    return e.result();
}

GainPlan normalizationGain(const LoudnessResult& m, double targetLufs, double peakCeilingDb) {
    GainPlan p;
    if (!m.ok || m.silent()) return p;
    p.gainDb = targetLufs - m.integratedLufs;
    if (std::isfinite(m.samplePeakDb) && m.samplePeakDb + p.gainDb > peakCeilingDb) {
        p.gainDb = peakCeilingDb - m.samplePeakDb;
        p.peakLimited = true;
    }
    p.expectedLufs = m.integratedLufs + p.gainDb;
    return p;
}

EditResult applyGainDb(Timeline& tl, const std::vector<ObjectId>& ids, double gainDb) {
    if (ids.empty()) return EditResult::fail("No clips with audio");
    for (ObjectId id : ids) {
        auto pc = tl.find(id);
        if (!pc) continue;
        ClipSettings s = pc->clip->settings;
        s.volumeDb += gainDb;
        if (auto it = s.keyframes.find(prop::kVolumeDb); it != s.keyframes.end())
            for (auto& k : it->second) k.v += gainDb;
        if (auto r = tl.setClipSettings(id, s); !r) return r;
    }
    return {};
}

}  // namespace vela::ai
