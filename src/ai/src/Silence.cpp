#include "vela/ai/Silence.h"

#include "vela/media/Media.h"

#include <algorithm>
#include <cmath>

namespace vela::ai {

namespace {

constexpr double kFloorDb = -120.0;

double rmsDb(double sumSquares, size_t n) {
    if (n == 0 || sumSquares <= 0) return kFloorDb;
    return std::max(kFloorDb, 10.0 * std::log10(sumSquares / double(n)));
}

Ticks ceilToFrame(Ticks t, const FrameRate& r) {
    Ticks f = r.floorToFrame(t);
    return f < t ? r.frameToTicks(r.ticksToFrame(t) + 1) : f;
}

// Accumulates window levels over streamed mono chunks.
struct LevelMeter {
    int window;
    std::vector<double> levels;
    double acc = 0;
    int fill = 0;
    explicit LevelMeter(int w) : window(std::max(1, w)) {}
    void add(const float* s, int n) {
        for (int i = 0; i < n; ++i) {
            acc += double(s[i]) * double(s[i]);
            if (++fill == window) flush();
        }
    }
    void flush() {
        if (fill == 0) return;
        levels.push_back(rmsDb(acc, size_t(fill)));
        acc = 0;
        fill = 0;
    }
};

}  // namespace

std::vector<double> windowLevelsDb(const float* mono, size_t n, int windowSamples) {
    LevelMeter m(windowSamples);
    m.add(mono, int(n));
    m.flush();
    return m.levels;
}

std::vector<TimeRange> silentRangesFromLevels(const std::vector<double>& levels, Ticks windowTicks, Ticks origin,
                                              Ticks totalTicks, const SilenceOptions& opt) {
    std::vector<TimeRange> out;
    const Ticks minDur = secondsToTicks(opt.minDuration);
    const Ticks pad = secondsToTicks(std::max(0.0, opt.padding));
    const Ticks limit = origin + totalTicks;
    size_t i = 0;
    while (i < levels.size()) {
        if (levels[i] >= opt.thresholdDb) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < levels.size() && levels[j] < opt.thresholdDb) ++j;
        const Ticks a = origin + Ticks(i) * windowTicks;
        const Ticks b = std::min(limit, origin + Ticks(j) * windowTicks);
        if (b - a >= minDur) {
            const Ticks s = a > origin ? a + pad : a;
            const Ticks e = b < limit ? b - pad : b;
            if (e > s) out.push_back({s, e - s});
        }
        i = j;
    }
    return out;
}

std::vector<TimeRange> alignToFrames(const std::vector<TimeRange>& ranges, const FrameRate& rate) {
    std::vector<TimeRange> out;
    for (const auto& r : ranges) {
        const Ticks s = ceilToFrame(r.start, rate);
        const Ticks e = rate.floorToFrame(r.end());
        if (e - s >= rate.frameDuration()) out.push_back({s, e - s});
    }
    return out;
}

std::vector<TimeRange> detectSilenceInSamples(const float* mono, size_t n, int rate, const SilenceOptions& opt) {
    const int w = std::max(1, int(std::lround(opt.window * rate)));
    auto levels = windowLevelsDb(mono, n, w);
    return silentRangesFromLevels(levels, samplesToTicks(w, rate), 0, samplesToTicks(int64_t(n), rate), opt);
}

std::vector<TimeRange> detectSilence(const Project& project, const Sequence& seq, const SilenceOptions& opt,
                                     const ProgressFn& progress, bool* cancelled) {
    if (cancelled) *cancelled = false;
    const Ticks total = sequenceDuration(seq);
    if (total <= 0) return {};
    const int rate = std::max(8000, opt.sampleRate);
    LevelMeter meter(int(std::lround(opt.window * rate)));
    bool ok = streamSequenceAudio(
        project, seq, {0, total}, rate, 1,
        [&](const float* s, int n) {
            meter.add(s, n);
            return true;
        },
        progress);
    if (!ok) {
        if (cancelled) *cancelled = true;
        return {};
    }
    meter.flush();
    auto raw = silentRangesFromLevels(meter.levels, samplesToTicks(meter.window, rate), 0, total, opt);
    return alignToFrames(raw, seq.format.frameRate);
}

std::vector<TimeRange> detectSilenceInFile(const std::string& path, const SilenceOptions& opt, std::string* error,
                                           const ProgressFn& progress) {
    auto probe = probeMedia(path);
    if (!probe.ok) {
        if (error) *error = probe.error;
        return {};
    }
    const int rate = std::max(8000, opt.sampleRate);
    LevelMeter meter(int(std::lround(opt.window * rate)));
    bool ok = streamFileAudio(
        path, {0, probe.info.duration}, rate, 1,
        [&](const float* s, int n) {
            meter.add(s, n);
            return true;
        },
        progress, error);
    if (!ok) return {};
    meter.flush();
    auto raw = silentRangesFromLevels(meter.levels, samplesToTicks(meter.window, rate), 0, probe.info.duration, opt);
    return alignToFrames(raw, probe.info.frameRate.valid() ? probe.info.frameRate : FrameRate(30, 1));
}

RangeSummary summarizeRanges(const std::vector<TimeRange>& ranges) {
    RangeSummary s;
    for (const auto& r : ranges) {
        if (r.duration <= 0) continue;
        ++s.count;
        s.total += r.duration;
    }
    return s;
}

EditResult removeRanges(Timeline& tl, std::vector<TimeRange> ranges, RangeSummary* removed) {
    ranges.erase(std::remove_if(ranges.begin(), ranges.end(), [](const TimeRange& r) { return r.duration <= 0; }),
                 ranges.end());
    if (ranges.empty()) return EditResult::fail("Nothing to remove");
    // Merge overlaps, then delete from last to first so earlier ranges keep their positions.
    std::sort(ranges.begin(), ranges.end());
    std::vector<TimeRange> merged;
    for (const auto& r : ranges) {
        if (!merged.empty() && r.start <= merged.back().end()) {
            Ticks e = std::max(merged.back().end(), r.end());
            merged.back().duration = e - merged.back().start;
        } else {
            merged.push_back(r);
        }
    }
    const Ticks before = tl.duration();
    int count = 0;
    for (auto it = merged.rbegin(); it != merged.rend(); ++it) {
        if (it->start >= tl.duration()) continue;
        if (auto r = tl.removeRange(*it); !r) return r;
        ++count;
    }
    if (count == 0) return EditResult::fail("The ranges are outside the timeline");
    if (removed) *removed = {count, before - tl.duration()};
    return {};
}

}  // namespace vela::ai
