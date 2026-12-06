#include "vela/media/Render.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace vela {

namespace {

bool isVisibleVideo(const PlacedClip& pc, const Project& p) {
    const Clip& c = *pc.clip;
    if (c.kind != ClipKind::Media || !c.settings.enabled || !c.settings.videoEnabled) return false;
    const Asset* a = p.findAsset(c.assetId);
    return a && a->online && a->info.hasVideo;
}

bool isAudible(const PlacedClip& pc, const Project& p) {
    const Clip& c = *pc.clip;
    if (c.kind != ClipKind::Media || !c.settings.enabled || !c.settings.audioEnabled) return false;
    const Asset* a = p.findAsset(c.assetId);
    return a && a->online && a->info.hasAudio;
}

}  // namespace

// =====================================================================================
// Compositing
// =====================================================================================

namespace {

// Magnified draw: samples only destination pixels inside the output (bilinear), so the
// cost and memory are bounded by the output size regardless of the zoom factor.
void compositeScaled(Image& dst, const Image& src, const ClipSettings& s, double k) {
    const int W = dst.width, H = dst.height;
    const double dw = src.width * k, dh = src.height * k;
    const double x0 = (W - dw) / 2.0 + s.positionX * W;
    const double y0 = (H - dh) / 2.0 - s.positionY * H;
    const int opacity = int(std::lround(std::clamp(s.opacity, 0.0, 1.0) * 255.0));
    if (opacity == 0) return;
    const int dx0 = std::max(0, int(std::floor(x0))), dx1 = std::min(W, int(std::ceil(x0 + dw)));
    const int dy0 = std::max(0, int(std::floor(y0))), dy1 = std::min(H, int(std::ceil(y0 + dh)));
    for (int dy = dy0; dy < dy1; ++dy) {
        double sy = (dy + 0.5 - y0) / k - 0.5;
        int iy = std::clamp(int(std::floor(sy)), 0, src.height - 1);
        int iy1 = std::min(iy + 1, src.height - 1);
        double fy = std::clamp(sy - iy, 0.0, 1.0);
        const uint8_t* r0 = src.row(iy);
        const uint8_t* r1 = src.row(iy1);
        uint8_t* dp = dst.row(dy) + size_t(dx0) * 4;
        for (int dx = dx0; dx < dx1; ++dx, dp += 4) {
            double sx = (dx + 0.5 - x0) / k - 0.5;
            if (sx < -0.5 || sx > src.width - 0.5) continue;
            int ix = std::clamp(int(std::floor(sx)), 0, src.width - 1);
            int ix1 = std::min(ix + 1, src.width - 1);
            double fx = std::clamp(sx - ix, 0.0, 1.0);
            double px[4];
            for (int ch = 0; ch < 4; ++ch) {
                double top = r0[ix * 4 + ch] * (1 - fx) + r0[ix1 * 4 + ch] * fx;
                double bot = r1[ix * 4 + ch] * (1 - fx) + r1[ix1 * 4 + ch] * fx;
                px[ch] = top * (1 - fy) + bot * fy;
            }
            int a = int(std::lround(px[3] * opacity / 255.0));
            if (a <= 0) continue;
            int ia = 255 - a;
            for (int ch = 0; ch < 3; ++ch) dp[ch] = uint8_t((int(std::lround(px[ch])) * a + dp[ch] * ia + 127) / 255);
            dp[3] = uint8_t(std::min(255, a + (dp[3] * ia + 127) / 255));
        }
    }
}

}  // namespace

void compositeOver(Image& dst, const Image& src, const ClipSettings& s, double magnify) {
    if (src.empty() || dst.empty()) return;
    if (magnify > 1.0001) return compositeScaled(dst, src, s, magnify);
    const int W = dst.width, H = dst.height;
    const int x0 = int(std::lround((W - src.width) / 2.0 + s.positionX * W));
    const int y0 = int(std::lround((H - src.height) / 2.0 - s.positionY * H));  // +Y is up
    const int opacity = int(std::lround(std::clamp(s.opacity, 0.0, 1.0) * 255.0));
    if (opacity == 0) return;

    // Fast path: opaque full-frame copy.
    if (x0 == 0 && y0 == 0 && src.width == W && src.height == H && opacity == 255 && !src.hasAlpha) {
        std::memcpy(dst.pixels.data(), src.pixels.data(), dst.pixels.size());
        return;
    }
    const int sx0 = std::max(0, -x0), sy0 = std::max(0, -y0);
    const int sx1 = std::min(src.width, W - x0), sy1 = std::min(src.height, H - y0);
    for (int sy = sy0; sy < sy1; ++sy) {
        const uint8_t* sp = src.row(sy) + size_t(sx0) * 4;
        uint8_t* dp = dst.row(sy + y0) + size_t(sx0 + x0) * 4;
        if (opacity == 255 && !src.hasAlpha) {
            std::memcpy(dp, sp, size_t(sx1 - sx0) * 4);
            continue;
        }
        for (int sx = sx0; sx < sx1; ++sx, sp += 4, dp += 4) {
            int a = (sp[3] * opacity + 127) / 255;
            if (a == 0) continue;
            int ia = 255 - a;
            dp[0] = uint8_t((sp[0] * a + dp[0] * ia + 127) / 255);
            dp[1] = uint8_t((sp[1] * a + dp[1] * ia + 127) / 255);
            dp[2] = uint8_t((sp[2] * a + dp[2] * ia + 127) / 255);
            dp[3] = uint8_t(std::min(255, a + (dp[3] * ia + 127) / 255));
        }
    }
}

// =====================================================================================
// FrameRenderer
// =====================================================================================

FrameRenderer::FrameRenderer(size_t maxDecoders) : max_(std::max<size_t>(1, maxDecoders)) {}
FrameRenderer::~FrameRenderer() = default;

void FrameRenderer::clear() { pool_.clear(); }

VideoDecoder* FrameRenderer::acquire(const Asset& asset, Ticks t) {
    // Prefer a decoder of this asset positioned just before t (sequential decode, no seek).
    Entry* best = nullptr;
    Ticks bestDist = INT64_MAX;
    for (auto& e : pool_) {
        if (e.assetId != asset.id || e.frameStamp == frame_) continue;
        Ticks d = t >= e.lastSourceTime ? t - e.lastSourceTime : (INT64_MAX / 2);
        if (!best || d < bestDist) {
            best = &e;
            bestDist = d;
        }
    }
    if (!best || (bestDist > 2 * kTicksPerSecond && pool_.size() < max_)) {
        auto dec = std::make_unique<VideoDecoder>();
        if (!dec->open(asset.path, nullptr, /*hardware=*/true)) return best ? best->decoder.get() : nullptr;
        if (pool_.size() >= max_) {
            auto lru = std::min_element(pool_.begin(), pool_.end(),
                                        [](const Entry& a, const Entry& b) { return a.lastUse < b.lastUse; });
            pool_.erase(lru);
        }
        pool_.push_back(Entry{asset.id, std::move(dec)});
        best = &pool_.back();
    }
    best->lastUse = ++clock_;
    best->frameStamp = frame_;
    best->lastSourceTime = t;
    return best->decoder.get();
}

ImagePtr FrameRenderer::render(const Project& project, const Sequence& seq, Ticks t, int w, int h) {
    ++frame_;
    auto out = std::make_shared<Image>(w, h);
    out->pts = t;
    // Opaque black background.
    for (size_t i = 3; i < out->pixels.size(); i += 4) out->pixels[i] = 255;

    std::vector<PlacedClip> visible;
    for (const auto& pc : layoutSequence(seq))
        if (pc.range.contains(t) && isVisibleVideo(pc, project)) visible.push_back(pc);
    std::stable_sort(visible.begin(), visible.end(),
                     [](const PlacedClip& a, const PlacedClip& b) { return a.lane < b.lane; });

    for (const auto& pc : visible) {
        const Clip& c = *pc.clip;
        const Asset* asset = project.findAsset(c.assetId);
        Ticks src = c.start + (t - pc.range.start);
        VideoDecoder* dec = acquire(*asset, src);
        if (!dec) continue;
        // Decode at most at output size; magnification happens while compositing so
        // memory never exceeds one output-sized frame per layer.
        double sc = std::clamp(c.settings.scale, 0.01, 16.0);
        double decodeScale = std::min(sc, 1.0);
        int fw = std::max(2, int(std::lround(w * decodeScale))), fh = std::max(2, int(std::lround(h * decodeScale)));
        ImagePtr frame = dec->frameAt(src, fw, fh);
        if (frame) compositeOver(*out, *frame, c.settings, sc / decodeScale);
    }
    return out;
}

// =====================================================================================
// AudioMixer
// =====================================================================================

AudioMixer::AudioMixer(int sampleRate, int channels, size_t maxDecoders)
    : rate_(sampleRate), ch_(channels), max_(std::max<size_t>(1, maxDecoders)) {}
AudioMixer::~AudioMixer() = default;

void AudioMixer::clear() { pool_.clear(); }

AudioDecoder* AudioMixer::acquire(const Asset& asset, int64_t s) {
    Entry* best = nullptr;
    for (auto& e : pool_) {
        if (e.assetId != asset.id || e.callStamp == call_) continue;
        if (e.nextSample == s) {
            best = &e;
            break;
        }
        if (!best) best = &e;
    }
    if (!best || (best->nextSample != s && pool_.size() < max_)) {
        auto dec = std::make_unique<AudioDecoder>();
        if (dec->open(asset.path, rate_, ch_)) {
            if (pool_.size() >= max_) {
                auto lru = std::min_element(pool_.begin(), pool_.end(),
                                            [](const Entry& a, const Entry& b) { return a.lastUse < b.lastUse; });
                pool_.erase(lru);
            }
            pool_.push_back(Entry{asset.id, std::move(dec)});
            best = &pool_.back();
        } else if (!best) {
            return nullptr;
        }
    }
    best->lastUse = ++clock_;
    best->callStamp = call_;
    return best->decoder.get();
}

void AudioMixer::mix(const Project& project, const Sequence& seq, int64_t startSample, int frames, float* out) {
    ++call_;
    std::fill(out, out + size_t(frames) * size_t(ch_), 0.0f);
    if (frames <= 0) return;
    const int64_t endSample = startSample + frames;
    for (const auto& pc : layoutSequence(seq)) {
        if (!isAudible(pc, project)) continue;
        // Clip boundaries in timeline samples.
        int64_t cs = mulDivRound(pc.range.start, rate_, kTicksPerSecond);
        int64_t ce = mulDivRound(pc.range.end(), rate_, kTicksPerSecond);
        int64_t from = std::max(cs, startSample), to = std::min(ce, endSample);
        if (to <= from) continue;
        const Clip& c = *pc.clip;
        const Asset* asset = project.findAsset(c.assetId);
        int64_t srcSample = mulDivRound(c.start, rate_, kTicksPerSecond) + (from - cs);
        AudioDecoder* dec = acquire(*asset, srcSample);
        if (!dec) continue;
        int n = int(to - from);
        scratch_.resize(size_t(n) * size_t(ch_));
        dec->read(srcSample, n, scratch_.data());
        for (auto& e : pool_)
            if (e.decoder.get() == dec) e.nextSample = srcSample + n;
        float gain = float(std::pow(10.0, c.settings.volumeDb / 20.0));
        float* dst = out + size_t(from - startSample) * size_t(ch_);
        for (size_t i = 0; i < scratch_.size(); ++i) dst[i] += scratch_[i] * gain;
    }
    // Hard clip to the legal range; a limiter/meters arrive with the audio engine (Phase 2).
    for (int i = 0; i < frames * ch_; ++i) out[i] = std::clamp(out[i], -1.0f, 1.0f);
}

}  // namespace vela
