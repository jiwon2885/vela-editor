#include "vela/ai/Highlights.h"

#include "vela/ai/Scenes.h"
#include "vela/ai/Silence.h"
#include "vela/media/Render.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace vela::ai {

namespace {

std::vector<uint8_t> lumaPlane(const Image& img) {
    std::vector<uint8_t> y(size_t(img.width) * size_t(img.height));
    const uint8_t* p = img.pixels.data();
    for (size_t i = 0; i < y.size(); ++i, p += 4) y[i] = uint8_t((54 * p[0] + 183 * p[1] + 19 * p[2]) >> 8);
    return y;
}

void normalise(std::vector<WindowScore>& w, double WindowScore::*field) {
    double mx = 0;
    for (const auto& s : w) mx = std::max(mx, s.*field);
    if (mx > 0)
        for (auto& s : w) s.*field /= mx;
}

}  // namespace

// ---- scoring ------------------------------------------------------------------------

std::vector<WindowScore> scoreSequence(const Project& project, const Sequence& seq, const ShortOptions& opt,
                                       const ProgressFn& progress, bool* cancelled) {
    if (cancelled) *cancelled = false;
    std::vector<WindowScore> windows;
    const Ticks total = sequenceDuration(seq);
    if (total <= 0) return windows;
    const FrameRate fr = seq.format.frameRate;
    const Ticks seg = std::max(fr.frameDuration(), fr.roundToFrame(secondsToTicks(std::max(0.5, opt.segmentSeconds))));
    for (Ticks t = 0; t < total; t += seg) windows.push_back({{t, std::min(seg, total - t)}});
    auto windowOf = [&](Ticks t) { return std::min(windows.size() - 1, size_t(t / seg)); };

    // Audio activity (first half of the progress).
    constexpr int kRate = 16000, kWin = 320;  // 20 ms
    std::vector<double> active(windows.size(), 0), level(windows.size(), 0), count(windows.size(), 0);
    int64_t sample = 0;
    double acc = 0;
    int fill = 0;
    auto flush = [&] {
        if (fill == 0) return;
        const double db = acc > 0 ? 10.0 * std::log10(acc / fill) : -120.0;
        const size_t w = windowOf(samplesToTicks(sample - fill / 2, kRate));
        active[w] += db > -35.0 ? 1.0 : 0.0;
        level[w] += std::clamp((db + 60.0) / 60.0, 0.0, 1.0);
        count[w] += 1;
        acc = 0;
        fill = 0;
    };
    bool ok = streamSequenceAudio(
        project, seq, {0, total}, kRate, 1,
        [&](const float* s, int n) {
            for (int i = 0; i < n; ++i) {
                acc += double(s[i]) * s[i];
                ++sample;
                if (++fill == kWin) flush();
            }
            return true;
        },
        [&](double f) { return !progress || progress(0.5 * f); });
    if (!ok) {
        if (cancelled) *cancelled = true;
        return {};
    }
    flush();
    for (size_t i = 0; i < windows.size(); ++i)
        if (count[i] > 0) windows[i].audio = 0.5 * active[i] / count[i] + 0.5 * level[i] / count[i];

    // Motion and scene changes from the rendered picture (second half).
    FrameRenderer renderer(4);
    const Ticks step = secondsToTicks(1.0 / std::max(0.5, opt.analysisFps));
    ImagePtr prev;
    std::vector<double> motionSum(windows.size(), 0), motionN(windows.size(), 0);
    for (Ticks t = 0; t < total; t += step) {
        ImagePtr img = renderer.render(project, seq, fr.floorToFrame(t), 64, 36);
        if (prev && img) {
            const double d = frameDifference(*prev, *img);
            const size_t w = windowOf(t);
            motionSum[w] += d;
            motionN[w] += 1;
            if (d > 0.12) windows[w].scene += 1;
        }
        prev = img;
        if (progress && !progress(0.5 + 0.5 * double(t) / double(total))) {
            if (cancelled) *cancelled = true;
            return {};
        }
    }
    for (size_t i = 0; i < windows.size(); ++i) {
        if (motionN[i] > 0) windows[i].motion = motionSum[i] / motionN[i];
        windows[i].scene = std::min(1.0, windows[i].scene / 2.0);
    }
    normalise(windows, &WindowScore::audio);
    normalise(windows, &WindowScore::motion);
    for (auto& w : windows) w.total = opt.audioWeight * w.audio + opt.motionWeight * w.motion + opt.sceneWeight * w.scene;
    return windows;
}

std::vector<TimeRange> pickHighlights(const std::vector<WindowScore>& windows, Ticks target, Ticks frame) {
    std::vector<size_t> order(windows.size());
    std::iota(order.begin(), order.end(), size_t(0));
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return windows[a].total > windows[b].total; });
    std::vector<TimeRange> picked;
    Ticks have = 0;
    for (size_t i : order) {
        if (have >= target) break;
        TimeRange r = windows[i].range;
        if (have + r.duration > target) {
            r.duration = target - have;
            if (frame > 0) r.duration = (r.duration / frame) * frame;
            if (r.duration <= 0) break;
        }
        picked.push_back(r);
        have += r.duration;
    }
    std::sort(picked.begin(), picked.end());
    std::vector<TimeRange> merged;
    for (const auto& r : picked) {
        if (!merged.empty() && merged.back().end() == r.start) merged.back().duration += r.duration;
        else merged.push_back(r);
    }
    return merged;
}

// ---- tracking -------------------------------------------------------------------------

double subjectCentroidX(const Image* prev, const Image& cur, double fallback) {
    if (cur.empty()) return fallback;
    const int W = cur.width, H = cur.height;
    const auto y = lumaPlane(cur);
    const size_t n = y.size();
    if (prev && prev->width == W && prev->height == H) {
        const auto py = lumaPlane(*prev);
        double sw = 0, sx = 0;
        size_t moving = 0;
        for (size_t i = 0; i < n; ++i) {
            const int d = std::abs(int(y[i]) - int(py[i]));
            if (d <= 12) continue;  // compression noise / tiny changes
            ++moving;
            sw += d;
            sx += d * (double(i % size_t(W)) + 0.5);
        }
        if (moving >= std::max<size_t>(4, n / 200) && sw > 0) return sx / sw / W;
    }
    // Saliency: pixels that stand out from the average brightness.
    double mean = 0;
    for (uint8_t v : y) mean += v;
    mean /= double(n);
    double sw = 0, sx = 0;
    for (size_t i = 0; i < n; ++i) {
        const double d = std::abs(double(y[i]) - mean);
        if (d <= 24) continue;
        sw += d;
        sx += d * (double(i % size_t(W)) + 0.5);
    }
    return sw > 0 ? sx / sw / W : fallback;
}

std::vector<double> smoothTrack(const std::vector<double>& xs, double alpha, double maxStep) {
    const size_t n = xs.size();
    if (n == 0) return {};
    std::vector<double> f(n), b(n), out(n);
    f[0] = xs[0];
    for (size_t i = 1; i < n; ++i) f[i] = f[i - 1] + alpha * (xs[i] - f[i - 1]);
    b[n - 1] = xs[n - 1];
    for (size_t i = n - 1; i-- > 0;) b[i] = b[i + 1] + alpha * (xs[i] - b[i + 1]);
    for (size_t i = 0; i < n; ++i) out[i] = 0.5 * (f[i] + b[i]);
    for (size_t i = 1; i < n; ++i) out[i] = out[i - 1] + std::clamp(out[i] - out[i - 1], -maxStep, maxStep);
    for (auto& v : out) v = std::clamp(v, 0.0, 1.0);
    return out;
}

double displayAspect(const MediaInfo& info) {
    if (info.width <= 0 || info.height <= 0) return 16.0 / 9.0;
    double w = double(info.width) * (info.sampleAspect.valid() ? info.sampleAspect.toDouble() : 1.0);
    double h = double(info.height);
    if (std::abs(info.rotation) % 180 == 90) std::swap(w, h);
    return w / h;
}

double fillScale(double srcAspect, int dstW, int dstH) {
    const double dst = double(dstW) / double(dstH);
    return std::max(srcAspect / dst, dst / srcAspect);
}

double reframePositionX(double cx, double srcAspect, int dstW, int dstH, double scale) {
    const double dst = double(dstW) / double(dstH);
    const double fitW = srcAspect >= dst ? 1.0 : srcAspect / dst;  // fitted width in units of output width
    const double imgW = fitW * scale;
    const double limit = std::max(0.0, (imgW - 1.0) / 2.0);
    return std::clamp(-(cx - 0.5) * imgW, -limit, limit);
}

std::vector<TrackSample> trackClip(const Project& project, const Clip& clip, double fps, const ProgressFn& progress,
                                   bool* cancelled) {
    if (cancelled) *cancelled = false;
    std::vector<TrackSample> out;
    const Asset* a = project.findAsset(clip.assetId);
    if (clip.kind != ClipKind::Media || !a || !a->online || !a->info.hasVideo) return out;
    VideoDecoder dec;
    if (!dec.open(a->path)) return out;
    const Ticks step = std::max<Ticks>(1, secondsToTicks(1.0 / std::max(0.5, fps)));
    std::vector<Ticks> times;
    for (Ticks t = clip.start; t < clip.end(); t += step) times.push_back(t);
    if (times.empty() || times.back() != clip.end() - 1) times.push_back(std::max(clip.start, clip.end() - 1));
    std::vector<double> raw;
    ImagePtr prev;
    double last = 0.5;
    for (size_t i = 0; i < times.size(); ++i) {
        ImagePtr img = dec.frameAt(clip.displayTime(times[i], a->info.frameRate), 96, 54);
        if (img) {
            last = subjectCentroidX(prev.get(), *img, last);
            prev = img;
        }
        raw.push_back(last);
        if (progress && !progress(double(i + 1) / double(times.size()))) {
            if (cancelled) *cancelled = true;
            return {};
        }
    }
    auto smooth = smoothTrack(raw);
    for (size_t i = 0; i < times.size(); ++i) out.push_back({times[i], smooth[i]});
    return out;
}

// ---- building the Short ------------------------------------------------------------

LimitsFn limitsFromProject(const Project& project) {
    return [&project](const Clip& c) -> MediaLimits {
        const Asset* a = project.findAsset(c.assetId);
        if (!a || a->info.isStill) return {};
        return {0, a->info.duration};
    };
}

namespace {
void renumber(Project& p, Clip& c) {
    c.id = p.allocateId();
    for (auto& a : c.anchored) renumber(p, a);
    for (auto& s : c.spine) renumber(p, s);
}
}  // namespace

void assignFreshIds(Project& project, Sequence& seq) {
    seq.id = project.allocateId();
    for (auto& c : seq.primary) renumber(project, c);
    for (auto& m : seq.markers) m.id = project.allocateId();
}

ShortResult createShort(const Project& project, const Sequence& source, const ShortOptions& opt,
                        const ProgressFn& progress) {
    ShortResult res;
    const Ticks total = sequenceDuration(source);
    if (total <= 0) {
        res.error = "The timeline is empty";
        return res;
    }
    const FrameRate fr = source.format.frameRate;
    const Ticks target = std::max(fr.frameDuration(), fr.roundToFrame(secondsToTicks(opt.targetSeconds)));
    const double scoreShare = opt.reframe ? 0.6 : 1.0;
    bool cancelled = false;
    if (total <= target) {
        res.segments = {{0, total}};
    } else {
        auto windows = scoreSequence(project, source, opt, [&](double f) { return !progress || progress(scoreShare * f); },
                                     &cancelled);
        if (cancelled) {
            res.cancelled = true;
            res.error = "Cancelled";
            return res;
        }
        res.segments = pickHighlights(windows, target, fr.frameDuration());
    }

    // Copy the sequence and ripple-delete everything outside the chosen segments.
    Sequence seq = source;
    ObjectId ids = project.nextId;
    Timeline tl(seq, ids, limitsFromProject(project));
    std::vector<TimeRange> drop;
    Ticks pos = 0;
    for (const auto& r : res.segments) {
        if (r.start > pos) drop.push_back({pos, r.start - pos});
        pos = r.end();
    }
    if (pos < total) drop.push_back({pos, total - pos});
    // Connected clips entirely outside the kept segments go first, so the range deletes
    // don't pile them up at the cut points.
    std::vector<ObjectId> outside;
    for (const auto& pc : tl.layout()) {
        if (pc.depth == 0) continue;
        bool keep = false;
        for (const auto& r : res.segments) keep = keep || pc.range.overlaps(r);
        if (!keep && pc.depth == 1) outside.push_back(pc.clip->id);
    }
    if (!outside.empty()) tl.remove(outside);
    if (!drop.empty()) {
        if (auto r = removeRanges(tl, drop); !r) {
            res.error = r.error;
            return res;
        }
    }
    seq.name = source.name + " (Short)";
    seq.format.width = opt.width;
    seq.format.height = opt.height;
    seq.markers.clear();

    // Fill the vertical frame and follow the subject.
    std::vector<size_t> videoClips;
    for (size_t i = 0; i < seq.primary.size(); ++i) {
        const Clip& c = seq.primary[i];
        const Asset* a = project.findAsset(c.assetId);
        if (c.kind == ClipKind::Media && a && a->info.hasVideo) videoClips.push_back(i);
    }
    for (size_t k = 0; k < videoClips.size(); ++k) {
        Clip& c = seq.primary[videoClips[k]];
        const Asset* a = project.findAsset(c.assetId);
        const double aspect = displayAspect(a->info);
        const double scale = fillScale(aspect, opt.width, opt.height) * std::max(0.01, c.settings.scale);
        c.settings.scale = scale;
        c.settings.keyframes.erase(prop::kScale);
        if (opt.reframe && !a->info.isStill) {
            const double base = scoreShare + (1.0 - scoreShare) * double(k) / double(videoClips.size());
            const double span = (1.0 - scoreShare) / double(videoClips.size());
            auto track = trackClip(project, c, opt.trackFps, [&](double f) { return !progress || progress(base + span * f); },
                                   &cancelled);
            if (cancelled) {
                res.cancelled = true;
                res.error = "Cancelled";
                return res;
            }
            std::vector<Keyframe> keys;
            for (size_t i = 0; i < track.size(); ++i) {
                const double x = reframePositionX(track[i].x, aspect, opt.width, opt.height, scale);
                if (!keys.empty() && i + 1 < track.size() && std::abs(keys.back().v - x) < 0.002) continue;
                keys.push_back({track[i].local, x, Interp::Linear});
            }
            if (!keys.empty()) {
                c.settings.positionX = keys.front().v;
                c.settings.keyframes[prop::kPositionX] = std::move(keys);
            }
        }
        ++res.reframedClips;
    }
    res.sequence = std::move(seq);
    res.ok = true;
    if (progress) progress(1.0);
    return res;
}

}  // namespace vela::ai
