#include "vela/ai/Scenes.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace vela::ai {

namespace {

constexpr int kBins = 32;

std::array<double, kBins> lumaHistogram(const Image& img) {
    std::array<double, kBins> h{};
    const size_t n = size_t(img.width) * size_t(img.height);
    if (n == 0) return h;
    const uint8_t* p = img.pixels.data();
    // Soft binning: each pixel is split linearly between the two nearest bins, so a small
    // brightness drift moves a little mass instead of flipping a whole bin (flat areas).
    constexpr double kWidth = 256.0 / kBins;
    for (size_t i = 0; i < n; ++i, p += 4) {
        const int y = (54 * p[0] + 183 * p[1] + 19 * p[2]) >> 8;  // BT.709 weights
        const double pos = std::clamp((y + 0.5) / kWidth - 0.5, 0.0, double(kBins - 1));
        const int b0 = int(pos);
        const double f = pos - b0;
        h[size_t(b0)] += 1.0 - f;
        if (b0 + 1 < kBins) h[size_t(b0 + 1)] += f;
    }
    for (auto& v : h) v /= double(n);
    return h;
}

double median(std::vector<double> v) {
    if (v.empty()) return 0;
    auto mid = v.begin() + std::ptrdiff_t(v.size() / 2);
    std::nth_element(v.begin(), mid, v.end());
    return *mid;
}

}  // namespace

double frameDifference(const Image& a, const Image& b) {
    if (a.width != b.width || a.height != b.height || a.empty()) return 1.0;
    const size_t n = size_t(a.width) * size_t(a.height);
    uint64_t sum = 0;
    const uint8_t* p = a.pixels.data();
    const uint8_t* q = b.pixels.data();
    for (size_t i = 0; i < n; ++i, p += 4, q += 4)
        sum += uint64_t(std::abs(p[0] - q[0]) + std::abs(p[1] - q[1]) + std::abs(p[2] - q[2]));
    const double mad = double(sum) / (3.0 * 255.0 * double(n));
    const auto ha = lumaHistogram(a), hb = lumaHistogram(b);
    double chi = 0;
    for (int i = 0; i < kBins; ++i) {
        const double s = ha[size_t(i)] + hb[size_t(i)];
        if (s > 0) chi += (ha[size_t(i)] - hb[size_t(i)]) * (ha[size_t(i)] - hb[size_t(i)]) / s;
    }
    chi *= 0.5;  // 0..1
    return 0.5 * (mad + chi);
}

std::vector<size_t> pickSceneCuts(const std::vector<double>& diffs, const std::vector<double>& skipDiffs, double fps,
                                  const SceneOptions& opt) {
    std::vector<size_t> cuts;
    const size_t n = diffs.size();
    const size_t minGap = size_t(std::max(1.0, std::round(opt.minSceneSeconds * fps)));
    size_t last = 0;
    const size_t w = size_t(std::max(1, opt.medianWindow));
    for (size_t i = 1; i < n; ++i) {
        const double d = diffs[i];
        if (d < opt.minDifference) continue;
        if (i - last < minGap) continue;
        std::vector<double> around;
        for (size_t k = (i > w ? i - w : 1); k <= std::min(n - 1, i + w); ++k)
            if (k != i) around.push_back(diffs[k]);
        const double med = median(around);
        if (d < opt.adaptiveFactor * med) continue;
        const double skip = i < skipDiffs.size() ? skipDiffs[i] : d;
        if (skip < 0.5 * d) continue;  // the picture returns right away: a flash, not a cut
        cuts.push_back(i);
        last = i;
    }
    return cuts;
}

SceneResult detectSceneCuts(const std::string& path, const SceneOptions& opt, TimeRange range,
                            const ProgressFn& progress) {
    SceneResult res;
    VideoDecoder dec;
    if (!dec.open(path, &res.error)) return res;
    const MediaInfo& info = dec.info();
    if (!info.hasVideo || info.isStill) {
        res.error = "The file has no moving video";
        return res;
    }
    if (range.duration <= 0) range = {0, info.duration};
    const FrameRate fr = info.frameRate.valid() ? info.frameRate : FrameRate(30, 1);
    const int64_t frames = std::max<int64_t>(1, fr.ticksToFrame(range.duration + fr.frameDuration() - 1));

    // Only the last three small frames are kept (memory stays constant for long files);
    // per-frame scores are 8 bytes each.
    ImagePtr prev2, prev1;
    std::vector<Ticks> pts;
    std::vector<double> diffs, skips;
    for (int64_t i = 0; i < frames; ++i) {
        ImagePtr img = dec.frameAt(range.start + fr.frameToTicks(i), opt.analysisWidth, opt.analysisHeight);
        if (!img) break;
        if (!pts.empty() && img->pts == pts.back()) continue;  // duplicate (VFR / end of stream)
        pts.push_back(img->pts);
        diffs.push_back(prev1 ? frameDifference(*prev1, *img) : 0.0);
        skips.push_back(0.0);
        if (prev2) skips[skips.size() - 2] = frameDifference(*prev2, *img);  // frame k-1 vs k+1
        prev2 = prev1;
        prev1 = img;
        if (progress && (i % 8 == 0) && !progress(double(i) / double(frames))) {
            res.cancelled = true;
            res.error = "Cancelled";
            return res;
        }
    }
    if (!skips.empty()) skips.back() = diffs.back();  // no frame after the last one
    for (size_t i : pickSceneCuts(diffs, skips, fr.toDouble(), opt)) res.cuts.push_back(pts[i]);
    const size_t n = pts.size();
    res.scores = std::move(diffs);
    res.framesAnalysed = int64_t(n);
    res.ok = true;
    if (progress) progress(1.0);
    return res;
}

std::optional<Ticks> timelineTimeForMedia(const Timeline& tl, ObjectId id, Ticks media) {
    auto pc = tl.find(id);
    if (!pc) return std::nullopt;
    const Clip& c = *pc->clip;
    if (!c.speedRamp.empty()) {
        // Speed ramp: the segment whose media range holds `media` (holds never start a scene).
        for (const auto& sg : Timeline::speedSegments(c)) {
            if (sg.speed.num <= 0) continue;
            const Ticks mb = c.mediaTime(sg.begin), me = c.mediaTime(sg.end);
            if (media >= mb && media < me)
                return pc->range.start + (sg.begin - c.start) + mulDivRound(media - mb, sg.speed.den, sg.speed.num);
        }
        return std::nullopt;
    }
    if (c.speed.num == 0) return std::nullopt;
    Ticks local = c.retimeAnchor + (c.speed.num == c.speed.den ? media - c.mediaAnchor
                                                               : mulDivRound(media - c.mediaAnchor, c.speed.den, c.speed.num));
    if (local < c.start || local >= c.end()) return std::nullopt;
    return pc->range.start + (local - c.start);
}

EditResult applySceneCuts(Timeline& tl, ObjectId id, const std::vector<Ticks>& mediaCuts, int* applied) {
    auto pc = tl.find(id);
    if (!pc) return EditResult::fail("Clip not found");
    if (pc->clip->kind != ClipKind::Media) return EditResult::fail("Scene detection needs a video clip");
    std::vector<Ticks> at;
    const TimeRange r = pc->range;
    const Ticks frame = tl.frameDuration();
    for (Ticks m : mediaCuts) {
        auto t = timelineTimeForMedia(tl, id, m);
        if (!t) continue;
        // Round to the sequence frame grid (exact for all standard rates, see Time.h);
        // bladeClip rounds the same way.
        Ticks snapped = (*t / frame) * frame;
        if (*t - snapped >= frame / 2) snapped += frame;
        if (snapped > r.start && snapped < r.end()) at.push_back(snapped);
    }
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end()), at.end());
    int n = 0;
    // Last to first: the left half keeps the id, so later cuts don't move earlier ones.
    for (auto it = at.rbegin(); it != at.rend(); ++it) {
        if (auto e = tl.bladeClip(id, *it); !e) return e;
        ++n;
    }
    if (applied) *applied = n;
    if (n == 0) return EditResult::fail("No scene changes inside the clip");
    return {};
}

}  // namespace vela::ai
