#include "vela/media/Render.h"

#include "vela/media/AudioEffects.h"
#include "vela/media/Effects.h"
#include "vela/media/TimeStretch.h"

#include "ImagePool.h"
#include "Parallel.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <iterator>
#include <numbers>

namespace vela {

namespace {

const Asset* videoAsset(const Clip& c, const Project& p) {
    if (c.kind != ClipKind::Media) return nullptr;
    const Asset* a = p.findAsset(c.assetId);
    return a && a->online && a->info.hasVideo ? a : nullptr;
}

// The active video (audio) angle of a multicam clip and its asset, if usable.
const MulticamAngle* multicamAngle(const Clip& c, const Project& p, bool audio, const Asset** asset) {
    const Multicam* m = p.findMulticam(c.multicamId);
    const MulticamAngle* a = m ? m->findAngle(audio ? c.audioAngle : c.videoAngle) : nullptr;
    const Asset* as = a ? p.findAsset(a->assetId) : nullptr;
    if (!as || !as->online || !(audio ? as->info.hasAudio : as->info.hasVideo)) return nullptr;
    if (asset) *asset = as;
    return a;
}

bool isVisualClip(const Clip& c, const Project& p) {
    if (!c.settings.enabled || !c.settings.videoEnabled) return false;
    if (c.isTitle()) return true;
    if (c.isCompound()) return p.findCompound(c.compoundId) != nullptr;
    if (c.isMulticam()) return multicamAngle(c, p, false, nullptr) != nullptr;
    return videoAsset(c, p) != nullptr;
}

bool isAudible(const Clip& c, const Project& p) {
    if (!c.settings.enabled || !c.settings.audioEnabled) return false;
    if (c.isCompound()) return p.findCompound(c.compoundId) != nullptr;
    if (c.isMulticam()) return multicamAngle(c, p, true, nullptr) != nullptr;
    if (c.kind != ClipKind::Media) return false;
    const Asset* a = p.findAsset(c.assetId);
    return a && a->online && a->info.hasAudio;
}

std::mutex gTitleMutex;
TitleRasterizer gTitleRasterizer;

// One drawable contribution at time t: a clip evaluated at its local time, possibly with
// an extra weight (transitions) and an optional transition partner.
struct Layer {
    const Clip* clip = nullptr;
    Ticks local = 0;
    int lane = 0;
    int order = 0;  // stable draw order within a lane
    // Transition (primary storyline): `clip` is the outgoing side, `partner` the incoming.
    const Clip* partner = nullptr;
    Ticks partnerLocal = 0;
    double progress = 0;
    std::string transition;
};

// Primary-storyline transition covering t, if any: returns (outgoing index, progress).
struct ActiveTransition {
    size_t left = 0;
    double progress = 0;
    Ticks editPoint = 0;
};
std::optional<ActiveTransition> transitionAt(const Sequence& seq, Ticks t) {
    Ticks pos = 0;
    for (size_t i = 0; i + 1 < seq.primary.size(); ++i) {
        const Clip& c = seq.primary[i];
        pos += c.duration;
        const Ticks d = c.transitionOut;
        if (d <= 0) continue;
        const Ticks begin = pos - d / 2;
        if (t >= begin && t < begin + d) return ActiveTransition{i, double(t - begin) / double(d), pos};
    }
    return std::nullopt;
}

using ProfClock = std::chrono::steady_clock;
double msSince(ProfClock::time_point t0) {
    return std::chrono::duration<double, std::milli>(ProfClock::now() - t0).count();
}

Ticks primaryPosition(const Sequence& seq, size_t index) {
    Ticks p = 0;
    for (size_t i = 0; i < index; ++i) p += seq.primary[i].duration;
    return p;
}

}  // namespace

void setTitleRasterizer(TitleRasterizer r) {
    std::lock_guard l(gTitleMutex);
    gTitleRasterizer = std::move(r);
}

bool hasTitleRasterizer() {
    std::lock_guard l(gTitleMutex);
    return bool(gTitleRasterizer);
}

int titleCharacterCount(const std::string& s) {
    int n = 0;
    for (unsigned char c : s)
        if ((c & 0xC0) != 0x80 && c != '\n' && c != '\r') ++n;  // lead bytes only
    return n;
}

TitleAnimationState titleAnimationAt(const TitleSettings& t, Ticks since, Ticks duration) {
    TitleAnimationState st;
    const int chars = titleCharacterCount(t.text);
    auto progress = [](Ticks x, Ticks d) { return d > 0 ? std::clamp(double(x) / double(d), 0.0, 1.0) : 1.0; };
    auto ease = [](double p) { return 1.0 - (1.0 - p) * (1.0 - p) * (1.0 - p); };
    auto apply = [&](TextAnimation a, double p, bool in) {
        if (a == TextAnimation::None || p >= 1.0) return;
        const double e = ease(p);
        switch (a) {
            case TextAnimation::Fade: st.opacity *= p; break;
            case TextAnimation::SlideUp:
                st.opacity *= p;
                st.dy += (in ? -0.2 : 0.2) * (1.0 - e);
                break;
            case TextAnimation::SlideLeft:
                st.opacity *= p;
                st.dx += (in ? 0.3 : -0.3) * (1.0 - e);
                break;
            case TextAnimation::Scale:
                st.opacity *= p;
                st.scale *= 0.3 + 0.7 * e;
                break;
            case TextAnimation::Typewriter: {
                const int v = std::clamp(int(std::floor(p * chars)), 0, chars);
                st.visibleChars = st.visibleChars < 0 ? v : std::min(st.visibleChars, v);
                break;
            }
            case TextAnimation::None: break;
        }
    };
    apply(t.animIn, progress(since, std::min(t.animInDuration, duration)), true);
    apply(t.animOut, progress(duration - since, std::min(t.animOutDuration, duration)), false);
    return st;
}

// =====================================================================================
// Compositing
// =====================================================================================

namespace {

// Separable blend function B(backdrop, source) of the W3C Compositing spec, values 0..1.
double blendChannel(BlendMode m, double b, double s) {
    switch (m) {
        case BlendMode::Multiply: return b * s;
        case BlendMode::Screen: return b + s - b * s;
        case BlendMode::Overlay: return b <= 0.5 ? 2.0 * b * s : 1.0 - 2.0 * (1.0 - b) * (1.0 - s);
        case BlendMode::Add: return std::min(1.0, b + s);
        case BlendMode::Darken: return std::min(b, s);
        case BlendMode::Lighten: return std::max(b, s);
        case BlendMode::Difference: return std::abs(b - s);
        case BlendMode::SoftLight: {
            if (s <= 0.5) return b - (1.0 - 2.0 * s) * b * (1.0 - b);
            const double d = b <= 0.25 ? ((16.0 * b - 12.0) * b + 4.0) * b : std::sqrt(b);
            return b + (2.0 * s - 1.0) * (d - b);
        }
        case BlendMode::Normal: break;
    }
    return s;
}

inline uint8_t unitToByte(double v) {
    const double x = v * 255.0 + 0.5;
    if (!(x > 0.0)) return 0;
    if (x >= 255.0) return 255;
    return uint8_t(x);
}

// Straight-alpha "source over" of one pixel: rgb 0..255, `a` = source alpha times opacity
// (0..255). Over an opaque backdrop in Normal mode this is the classic integer lerp (kept
// bit-identical to earlier versions); otherwise the exact formula with the backdrop's
// alpha: Cs' = (1 - ab) Cs + ab B(Cb, Cs); ao = as + ab (1 - as);
// Co = (as Cs' + ab (1 - as) Cb) / ao.
inline void blendOver(uint8_t* dp, const double rgb[3], int a, BlendMode mode) {
    if (a <= 0) return;
    const int ab8 = dp[3];
    if (mode == BlendMode::Normal && ab8 == 255) {
        const int ia = 255 - a;
        for (int ch = 0; ch < 3; ++ch) dp[ch] = uint8_t((int(std::lround(rgb[ch])) * a + dp[ch] * ia + 127) / 255);
        return;
    }
    const double as = a / 255.0, ab = ab8 / 255.0;
    const double ao = as + ab * (1.0 - as);
    for (int ch = 0; ch < 3; ++ch) {
        double cs = std::clamp(rgb[ch] / 255.0, 0.0, 1.0);
        const double cb = dp[ch] / 255.0;
        if (mode != BlendMode::Normal) cs = (1.0 - ab) * cs + ab * blendChannel(mode, cb, cs);
        dp[ch] = unitToByte((as * cs + ab * (1.0 - as) * cb) / ao);
    }
    dp[3] = unitToByte(ao);
}

void blendPixel(uint8_t* dp, const double px[4], int opacity, BlendMode mode) {
    blendOver(dp, px, int(std::lround(px[3] * opacity / 255.0)), mode);
}

// General path: magnification and/or rotation. Inverse-maps only destination pixels in
// the transformed bounding box (bilinear), so cost and memory are bounded by the output.
void compositeAffine(Image& dst, const Image& src, const Transform2D& tr, double k) {
    const int W = dst.width, H = dst.height;
    const int opacity = int(std::lround(std::clamp(tr.opacity, 0.0, 1.0) * 255.0));
    if (opacity == 0 || k <= 0) return;
    const double cx = W / 2.0 + tr.x * W, cy = H / 2.0 - tr.y * H;  // +y is up
    const double th = tr.rotationDeg * std::numbers::pi / 180.0;
    const double cs = std::cos(th), sn = std::sin(th);
    const double hw = src.width * k / 2.0, hh = src.height * k / 2.0;
    // Bounding box of the rotated rectangle (positive angle = counter-clockwise on screen).
    double bx = std::abs(hw * cs) + std::abs(hh * sn), by = std::abs(hw * sn) + std::abs(hh * cs);
    const int dx0 = std::max(0, int(std::floor(cx - bx))), dx1 = std::min(W, int(std::ceil(cx + bx)));
    const int dy0 = std::max(0, int(std::floor(cy - by))), dy1 = std::min(H, int(std::ceil(cy + by)));
    // Rows are independent: split them over the worker pool (same arithmetic per pixel).
    detail::parallelFor(dy1 - dy0, 8, [&](int rowBegin, int rowEnd) {
        for (int dy = dy0 + rowBegin; dy < dy0 + rowEnd; ++dy) {
            uint8_t* dp = dst.row(dy) + size_t(dx0) * 4;
            const double py = dy + 0.5 - cy;
            for (int dx = dx0; dx < dx1; ++dx, dp += 4) {
                const double px = dx + 0.5 - cx;
                // Inverse rotation, then inverse scale into source pixel space.
                const double u = (cs * px - sn * py) / k + src.width / 2.0 - 0.5;
                const double v = (sn * px + cs * py) / k + src.height / 2.0 - 0.5;
                if (u < -0.5 || v < -0.5 || u > src.width - 0.5 || v > src.height - 0.5) continue;
                int ix = std::clamp(int(std::floor(u)), 0, src.width - 1), iy = std::clamp(int(std::floor(v)), 0, src.height - 1);
                int ix1 = std::min(ix + 1, src.width - 1), iy1 = std::min(iy + 1, src.height - 1);
                double fx = std::clamp(u - ix, 0.0, 1.0), fy = std::clamp(v - iy, 0.0, 1.0);
                const uint8_t* r0 = src.row(iy);
                const uint8_t* r1 = src.row(iy1);
                double out[4];
                for (int ch = 0; ch < 4; ++ch) {
                    double top = r0[ix * 4 + ch] * (1 - fx) + r0[ix1 * 4 + ch] * fx;
                    double bot = r1[ix * 4 + ch] * (1 - fx) + r1[ix1 * 4 + ch] * fx;
                    out[ch] = top * (1 - fy) + bot * fy;
                }
                blendPixel(dp, out, opacity, tr.blend);
            }
        }
    });
}

}  // namespace

void compositeTransformed(Image& dst, const Image& src, const Transform2D& tr, double magnify) {
    if (src.empty() || dst.empty()) return;
    const bool rotated = std::fmod(std::abs(tr.rotationDeg), 360.0) > 1e-9;
    if (rotated || std::abs(magnify - 1.0) > 1e-4) return compositeAffine(dst, src, tr, magnify);
    const int W = dst.width, H = dst.height;
    const int x0 = int(std::lround((W - src.width) / 2.0 + tr.x * W));
    const int y0 = int(std::lround((H - src.height) / 2.0 - tr.y * H));  // +Y is up
    const int opacity = int(std::lround(std::clamp(tr.opacity, 0.0, 1.0) * 255.0));
    if (opacity == 0) return;
    const bool normal = tr.blend == BlendMode::Normal;
    // Fast path: opaque full-frame copy.
    if (normal && x0 == 0 && y0 == 0 && src.width == W && src.height == H && opacity == 255 && !src.hasAlpha) {
        std::memcpy(dst.pixels.data(), src.pixels.data(), dst.pixels.size());
        return;
    }
    const int sx0 = std::max(0, -x0), sy0 = std::max(0, -y0);
    const int sx1 = std::min(src.width, W - x0), sy1 = std::min(src.height, H - y0);
    if (sx1 <= sx0) return;
    detail::parallelFor(sy1 - sy0, 16, [&](int rowBegin, int rowEnd) {
        for (int sy = sy0 + rowBegin; sy < sy0 + rowEnd; ++sy) {
            const uint8_t* sp = src.row(sy) + size_t(sx0) * 4;
            uint8_t* dp = dst.row(sy + y0) + size_t(sx0 + x0) * 4;
            if (normal && opacity == 255 && !src.hasAlpha) {
                std::memcpy(dp, sp, size_t(sx1 - sx0) * 4);
                continue;
            }
            for (int sx = sx0; sx < sx1; ++sx, sp += 4, dp += 4) {
                int a = (sp[3] * opacity + 127) / 255;
                if (a == 0) continue;
                if (normal && dp[3] == 255) {  // common case: integer lerp over an opaque backdrop
                    int ia = 255 - a;
                    dp[0] = uint8_t((sp[0] * a + dp[0] * ia + 127) / 255);
                    dp[1] = uint8_t((sp[1] * a + dp[1] * ia + 127) / 255);
                    dp[2] = uint8_t((sp[2] * a + dp[2] * ia + 127) / 255);
                    continue;
                }
                const double rgb[3] = {double(sp[0]), double(sp[1]), double(sp[2])};
                blendOver(dp, rgb, a, tr.blend);
            }
        }
    });
}

void compositeOver(Image& dst, const Image& src, const ClipSettings& s, double magnify) {
    compositeTransformed(dst, src, {s.scale, s.positionX, s.positionY, s.rotationDeg, s.opacity, s.blendMode}, magnify);
}

// =====================================================================================
// FrameRenderer
// =====================================================================================

namespace {
// Opaque black (alpha 255) without per-byte strided stores: one row, then row copies.
void fillOpaqueBlack(Image& im) {
    if (im.empty()) return;
    const size_t rowBytes = size_t(im.width) * 4;
    uint8_t* first = im.pixels.data();
    for (size_t i = 0; i < rowBytes; i += 4) {
        first[i] = first[i + 1] = first[i + 2] = 0;
        first[i + 3] = 255;
    }
    for (int y = 1; y < im.height; ++y) std::memcpy(im.row(y), first, rowBytes);
}

// Reusable scratch canvas: w x h opaque black (capacity is kept between frames).
void prepareOpaque(Image& im, int w, int h) {
    im.width = w;
    im.height = h;
    im.hasAlpha = false;
    im.pixels.resize(size_t(w) * size_t(h) * 4);
    fillOpaqueBlack(im);
}
}  // namespace

FrameRenderer::FrameRenderer(size_t maxDecoders)
    : max_(std::max<size_t>(1, maxDecoders)), outputs_(detail::ImagePool::create(3)),
      scratch_(size_t(kMaxCompoundDepth) + 2) {}
FrameRenderer::~FrameRenderer() = default;

void FrameRenderer::clear() {
    pool_.clear();
    titleCache_.clear();
    badProxies_.clear();
    for (auto& s : scratch_) s = {};
}

size_t FrameRenderer::proxyDecoderCount() const {
    return size_t(std::count_if(pool_.begin(), pool_.end(), [](const Entry& e) { return e.proxy; }));
}

VideoDecoder* FrameRenderer::acquire(const Asset& asset, Ticks t) {
    if (useProxies_ && !asset.proxyPath.empty()) {
        auto bad = badProxies_.find(asset.proxyPath);
        if (bad == badProxies_.end() || frame_ >= bad->second) {
            if (VideoDecoder* d = acquireFile(asset, asset.proxyPath, true, t)) {
                if (bad != badProxies_.end()) badProxies_.erase(bad);
                return d;
            }
            // Missing or unreadable proxy: use the original; try again ~300 frames later.
            if (badProxies_.size() > 256) badProxies_.clear();  // bounded
            badProxies_[asset.proxyPath] = frame_ + 300;
        }
    }
    return acquireFile(asset, asset.path, false, t);
}

VideoDecoder* FrameRenderer::acquireFile(const Asset& asset, const std::string& path, bool proxy, Ticks t) {
    // Prefer a decoder of this file positioned just before t (sequential decode, no seek).
    Entry* best = nullptr;
    Ticks bestDist = INT64_MAX;
    for (auto& e : pool_) {
        if (e.assetId != asset.id || e.proxy != proxy || e.path != path || e.frameStamp == frame_) continue;
        Ticks d = t >= e.lastSourceTime ? t - e.lastSourceTime : (INT64_MAX / 2);
        if (!best || d < bestDist) {
            best = &e;
            bestDist = d;
        }
    }
    // The candidate is far from t (> 2 s, or behind it). If it served a clip in the previous
    // frame and another clip of this frame uses the same file (layers, the other side of a
    // dissolve), that clip probably continues its stream: open another decoder. Otherwise
    // (a cut to another part of the same recording, a multicam angle or an A/B edit cutting
    // back to a camera) it seeks instead: opening a new decoder costs that seek plus probing
    // and opening the file, and holds more memory. The frames decoded are identical either way.
    const bool busy = best && best->frameStamp + 1 == frame_;
    const auto uses = frameAssetUses_.find(asset.id);
    const bool shared = frameUsesUnknown_ || (uses != frameAssetUses_.end() && uses->second > 1);
    if (!best || (bestDist > 2 * kTicksPerSecond && busy && shared && pool_.size() < max_)) {
        auto dec = std::make_unique<VideoDecoder>();
        ++stats_.decoderOpens;
        if (!dec->open(path, nullptr, /*hardware=*/true)) return best ? best->decoder.get() : nullptr;
        if (pool_.size() >= max_) {
            auto lru = std::min_element(pool_.begin(), pool_.end(),
                                        [](const Entry& a, const Entry& b) { return a.lastUse < b.lastUse; });
            pool_.erase(lru);
        }
        Entry e;
        e.assetId = asset.id;
        e.path = path;
        e.proxy = proxy;
        e.decoder = std::move(dec);
        pool_.push_back(std::move(e));
        best = &pool_.back();
    }
    best->lastUse = ++clock_;
    best->frameStamp = frame_;
    best->lastSourceTime = t;
    return best->decoder.get();
}

ImagePtr FrameRenderer::titleImage(const TitleSettings& t, int w, int h, int visibleChars) {
    for (auto& e : titleCache_)
        if (e.settings == t && e.w == w && e.h == h && e.visibleChars == visibleChars) return e.image;
    TitleRasterizer r;
    {
        std::lock_guard l(gTitleMutex);
        r = gTitleRasterizer;
    }
    if (!r) return nullptr;
    ImagePtr img = r(t, w, h, visibleChars);
    if (titleCache_.size() >= 8) titleCache_.erase(titleCache_.begin());
    titleCache_.push_back({t, w, h, visibleChars, img});
    return img;
}

// Draws one clip (at its local time) onto `canvas` with its effects and transform.
void FrameRenderer::drawClip(Image& canvas, const Project& project, const Clip& c, Ticks local, double weight, int depth) {
    const auto& s = c.settings;
    const int w = canvas.width, h = canvas.height;
    Transform2D tr{s.animated(prop::kScale, s.scale, local), s.animated(prop::kPositionX, s.positionX, local),
                   s.animated(prop::kPositionY, s.positionY, local), s.animated(prop::kRotation, s.rotationDeg, local),
                   s.animated(prop::kOpacity, s.opacity, local) * weight, s.blendMode};
    TitleAnimationState anim;
    if (c.isTitle()) {
        anim = titleAnimationAt(c.title, local - c.start, c.duration);
        tr.opacity *= anim.opacity;
    }
    if (tr.opacity <= 0) return;
    const double sc = std::clamp(tr.scale, 0.01, 16.0);
    const double decodeScale = std::min(sc, 1.0);
    const int fw = std::max(2, int(std::lround(w * decodeScale))), fh = std::max(2, int(std::lround(h * decodeScale)));
    ImagePtr frame;
    Ticks mediaTime = local;  // what stabilization data is indexed by (source time for media clips)
    double titleScale = 1.0;
    auto t0 = ProfClock::now();
    if (c.isTitle()) {
        frame = titleImage(c.title, w, h, anim.visibleChars);
        // Animation transform (scale k about the title anchor A, then offset O) composed with
        // the clip transform: position += S * R(theta) * ((1 - k) A + O), scale *= k.
        if (anim.scale != 1.0 || anim.dx != 0.0 || anim.dy != 0.0) {
            const double k = anim.scale;
            const double ox = ((1.0 - k) * c.title.x + anim.dx) * w, oy = ((1.0 - k) * c.title.y + anim.dy) * h;  // px, +y up
            const double th = tr.rotationDeg * std::numbers::pi / 180.0;
            const double rx = std::cos(th) * ox - std::sin(th) * oy, ry = std::sin(th) * ox + std::cos(th) * oy;
            tr.x += sc * rx / w;
            tr.y += sc * ry / h;
            titleScale = k;
        }
        stats_.decodeMs += msSince(t0);
    } else if (c.isCompound()) {
        // The contents at the clip's local time (compound time), on a transparent canvas
        // at the decode size: below-100 % scales render the contents smaller, not larger.
        const Sequence* def = depth < kMaxCompoundDepth ? project.findCompound(c.compoundId) : nullptr;
        if (def) {
            auto inner = std::make_shared<Image>(fw, fh);
            inner->hasAlpha = true;
            inner->pts = local;
            renderInto(*inner, project, *def, local, depth + 1);
            frame = std::move(inner);
        }
    } else if (c.isMulticam()) {
        // The active video angle at multicam time `local` (its media time = local - offset);
        // nothing outside the angle's recording.
        const Asset* asset = nullptr;
        if (const MulticamAngle* ang = multicamAngle(c, project, false, &asset)) {
            const Ticks media = local - ang->offset;
            mediaTime = media;
            if (media >= 0 && (asset->info.isStill || media < asset->info.duration))
                if (VideoDecoder* dec = acquire(*asset, media)) frame = dec->frameAt(media, fw, fh);
        }
        stats_.decodeMs += msSince(t0);
    } else if (const Asset* asset = videoAsset(c, project)) {
        // displayTime: reversed clips show the frame ending at the media position (B-029).
        Ticks media = c.displayTime(local, asset->info.frameRate);
        mediaTime = media;
        if (VideoDecoder* dec = acquire(*asset, media)) frame = dec->frameAt(media, fw, fh);
        stats_.decodeMs += msSince(t0);
    }
    if (!frame) return;
    const double magnify = c.isTitle() ? sc * titleScale : sc / decodeScale;
    if (!c.effects.empty()) {
        t0 = ProfClock::now();
        Image& work = scratch_[size_t(depth)].effect;  // per nesting level, capacity reused
        work = *frame;  // decoder images are shared/cached: copy before mutating
        applyEffects(c.effects, work, local, mediaTime);
        stats_.effectsMs += msSince(t0);
        t0 = ProfClock::now();
        compositeTransformed(canvas, work, tr, magnify);
        stats_.compositeMs += msSince(t0);
    } else {
        t0 = ProfClock::now();
        compositeTransformed(canvas, *frame, tr, magnify);
        stats_.compositeMs += msSince(t0);
    }
}

ImagePtr FrameRenderer::directFrame(const Project& project, const Sequence& seq, Ticks t, int w, int h) {
    const Clip* only = nullptr;
    Ticks local = 0;
    for (const auto& pc : layoutSequence(seq)) {
        if (pc.clip->isStoryline() || !pc.range.contains(t) || !isVisualClip(*pc.clip, project)) continue;
        if (only) return nullptr;  // several layers: composite
        only = pc.clip;
        local = pc.clip->start + (t - pc.range.start);
    }
    if (!only || only->kind != ClipKind::Media || !only->effects.empty() || transitionAt(seq, t)) return nullptr;
    // The transform drawClip would use, and the conditions of compositeTransformed's plain copy.
    const auto& s = only->settings;
    const double scale = s.animated(prop::kScale, s.scale, local), x = s.animated(prop::kPositionX, s.positionX, local),
                 y = s.animated(prop::kPositionY, s.positionY, local), rot = s.animated(prop::kRotation, s.rotationDeg, local),
                 opacity = s.animated(prop::kOpacity, s.opacity, local);
    if (std::abs(std::clamp(scale, 0.01, 16.0) - 1.0) > 1e-4 || std::fmod(std::abs(rot), 360.0) > 1e-9 ||
        std::lround(x * w) != 0 || std::lround(y * h) != 0 || std::lround(std::clamp(opacity, 0.0, 1.0) * 255.0) != 255 ||
        s.blendMode != BlendMode::Normal)
        return nullptr;
    const Asset* asset = videoAsset(*only, project);
    if (!asset) return nullptr;
    // The decoder fits the picture into w x h (VideoDecoder::convert): it must fill it exactly
    // (no letterbox, same rounding), and the media must be opaque.
    {
        const MediaInfo& in = asset->info;
        const std::string& pf = in.pixelFormat;
        if (in.width <= 0 || in.height <= 0 || pf.find('a') != std::string::npos) return nullptr;  // yuva/rgba/argb/gbrap...
        const double sar = in.sampleAspect.num > 0 && in.sampleAspect.den > 0 ? in.sampleAspect.toDouble() : 1.0;
        const double dw = in.width * sar, dh = in.height;
        const bool quarter = in.rotation == 90 || in.rotation == 270;
        const double fit = quarter ? std::min(w / dh, h / dw) : std::min(w / dw, h / dh);
        const int ow = std::max(2, int(std::lround(dw * fit)) & ~1), oh = std::max(2, int(std::lround(dh * fit)) & ~1);
        if ((quarter ? oh : ow) != w || (quarter ? ow : oh) != h) return nullptr;
    }
    frameAssetUses_.clear();
    frameAssetUses_[asset->id] = 1;
    frameUsesUnknown_ = false;
    const auto t0 = ProfClock::now();
    const Ticks media = only->displayTime(local, asset->info.frameRate);
    VideoDecoder* dec = acquire(*asset, media);
    ImagePtr frame = dec ? dec->frameAt(media, w, h) : nullptr;
    stats_.decodeMs += msSince(t0);
    // Checked before decoding as well: a decoder used here counts as busy for this frame, so a
    // fallback to the general path afterwards would decode the frame again on a second decoder.
    if (!frame || frame->width != w || frame->height != h || frame->hasAlpha) return nullptr;
    return frame;
}

ImagePtr FrameRenderer::render(const Project& project, const Sequence& seq, Ticks t, int w, int h) {
    const auto start = ProfClock::now();
    ++frame_;
    // Close proxy decoders that are no longer wanted (preview switched to the originals, or
    // the asset's proxy was removed or replaced) so their files can be deleted or rewritten.
    for (auto it = pool_.begin(); it != pool_.end();) {
        const Asset* a = it->proxy ? project.findAsset(it->assetId) : nullptr;
        if (it->proxy && (!useProxies_ || !a || a->proxyPath != it->path)) it = pool_.erase(it);
        else ++it;
    }
    // A single opaque full-frame picture with nothing to composite (one media clip, no
    // effects, identity transform, no transition): the decoded picture is the result, so it
    // is returned as is instead of being copied onto a black canvas (the copy and the clear
    // were ~66 MB of memory traffic per 4K frame). Same pixels as the general path below.
    if (ImagePtr direct = directFrame(project, seq, t, w, h)) {
        ++stats_.frames;
        stats_.totalMs += msSince(start);
        return direct;
    }
    // A recycled buffer (released by the consumer of an earlier frame) or a new one.
    std::shared_ptr<Image> out = outputs_->acquire(w, h);
    out->pts = t;
    fillOpaqueBlack(*out);
    stats_.setupMs += msSince(start);
    renderInto(*out, project, seq, t, 0);
    ++stats_.frames;
    stats_.totalMs += msSince(start);
    return out;
}

void FrameRenderer::renderInto(Image& out, const Project& project, const Sequence& seq, Ticks t, int depth) {
    auto t0 = ProfClock::now();
    const int w = out.width, h = out.height;
    // Collect layers: every visual clip covering t, in lane order.
    std::vector<Layer> layers;
    int order = 0;
    for (const auto& pc : layoutSequence(seq)) {
        if (pc.clip->isStoryline() || !pc.range.contains(t) || !isVisualClip(*pc.clip, project)) continue;
        layers.push_back({pc.clip, pc.clip->start + (t - pc.range.start), pc.lane, order++});
    }
    // A primary-storyline transition replaces its two clips with one blended layer.
    if (auto tr = transitionAt(seq, t)) {
        const Clip& a = seq.primary[tr->left];
        const Clip& b = seq.primary[tr->left + 1];
        layers.erase(std::remove_if(layers.begin(), layers.end(),
                                    [&](const Layer& l) { return l.clip == &a || l.clip == &b; }),
                     layers.end());
        Layer L;
        L.clip = &a;
        L.local = a.start + (t - primaryPosition(seq, tr->left));
        L.partner = &b;
        L.partnerLocal = b.start + (t - tr->editPoint);
        L.progress = tr->progress;
        L.transition = a.transitionType;
        L.lane = 0;
        L.order = -1;
        layers.push_back(std::move(L));
    }
    std::stable_sort(layers.begin(), layers.end(), [](const Layer& x, const Layer& y) {
        return x.lane != y.lane ? x.lane < y.lane : x.order < y.order;
    });
    if (depth == 0) {  // which files this frame reads, and how many clips read each
        frameAssetUses_.clear();
        frameUsesUnknown_ = false;
        auto count = [&](const Clip* c) {
            if (!c) return;
            if (c->isCompound()) {
                frameUsesUnknown_ = true;
            } else if (c->isMulticam()) {
                const Asset* a = nullptr;
                if (multicamAngle(*c, project, false, &a) && a) ++frameAssetUses_[a->id];
            } else if (const Asset* a = videoAsset(*c, project)) {
                ++frameAssetUses_[a->id];
            }
        };
        for (const auto& L : layers) {
            count(L.clip);
            count(L.partner);
        }
    }
    stats_.setupMs += msSince(t0);

    for (const auto& L : layers) {
        if (!L.partner) {
            drawClip(out, project, *L.clip, L.local, 1.0, depth);
            continue;
        }
        // Transition: render both sides on black (reused per-level canvases), then mix.
        t0 = ProfClock::now();
        Image& A = scratch_[size_t(depth)].a;
        Image& B = scratch_[size_t(depth)].b;
        prepareOpaque(A, w, h);
        prepareOpaque(B, w, h);
        stats_.transitionMs += msSince(t0);
        if (isVisualClip(*L.clip, project)) drawClip(A, project, *L.clip, L.local, 1.0, depth);
        if (isVisualClip(*L.partner, project)) drawClip(B, project, *L.partner, L.partnerLocal, 1.0, depth);
        t0 = ProfClock::now();
        // The mix is opaque and full-frame, so compositing it (Normal, opacity 1) is a plain
        // copy over `out`: write it there directly. Rows are independent (worker pool).
        const double p = std::clamp(L.progress, 0.0, 1.0);
        const size_t rowBytes = size_t(w) * 4;
        if (L.transition == "dip-to-black") {
            const Image& src = p < 0.5 ? A : B;
            const double g = p < 0.5 ? 1.0 - 2.0 * p : 2.0 * p - 1.0;
            detail::parallelFor(h, 16, [&](int y0, int y1) {
                for (int y = y0; y < y1; ++y) {
                    const uint8_t* sp = src.row(y);
                    uint8_t* dp = out.row(y);
                    for (size_t i = 0; i < rowBytes; ++i) dp[i] = (i % 4 == 3) ? 255 : uint8_t(std::lround(sp[i] * g));
                }
            });
        } else if (L.transition == "wipe") {
            const int edge = int(std::lround(p * w));
            for (int y = 0; y < h; ++y) {
                std::memcpy(out.row(y), B.row(y), size_t(edge) * 4);
                std::memcpy(out.row(y) + size_t(edge) * 4, A.row(y) + size_t(edge) * 4, size_t(w - edge) * 4);
            }
        } else {  // cross-dissolve
            const int wb = int(std::lround(p * 256)), wa = 256 - wb;
            detail::parallelFor(h, 16, [&](int y0, int y1) {
                for (int y = y0; y < y1; ++y) {
                    const uint8_t* ap = A.row(y);
                    const uint8_t* bp = B.row(y);
                    uint8_t* dp = out.row(y);
                    for (size_t i = 0; i < rowBytes; ++i) dp[i] = uint8_t((ap[i] * wa + bp[i] * wb + 128) >> 8);
                }
            });
        }
        stats_.transitionMs += msSince(t0);
    }
}

// =====================================================================================
// AudioMixer
// =====================================================================================

namespace {
// Effect-state key of a clip inside a compound instance: distinct per instance (the same
// definition may play twice at once) and never equal to a plain clip id (top bit set).
uint64_t instanceKey(uint64_t parent, ObjectId id) {
    if (parent == 0) return id;
    uint64_t h = parent * 0x9E3779B97F4A7C15ull;
    h ^= id + 0x632BE59BD9B4E019ull + (h << 6) + (h >> 2);
    return h | (uint64_t(1) << 63);
}
}  // namespace

AudioMixer::AudioMixer(int sampleRate, int channels, size_t maxDecoders)
    : rate_(sampleRate), ch_(channels), max_(std::max<size_t>(1, maxDecoders)), levels_(size_t(kMaxCompoundDepth) + 2) {}
AudioMixer::~AudioMixer() = default;

bool usesPitchPreservingRetime(const Clip& c) {
    if (c.kind != ClipKind::Media || !c.preservePitch) return false;
    auto stretched = [](Rational s) { return s.num > 0 && s.num != s.den; };
    if (c.speedRamp.empty()) return stretched(c.speed);
    return std::any_of(c.speedRamp.begin(), c.speedRamp.end(), [&](const SpeedSegment& sg) { return stretched(sg.speed); });
}

void AudioMixer::clear() {
    pool_.clear();
    fx_.clear();
    stretch_.clear();
    spareDecoders_.clear();
    limiterEnv_ = 0;
    limiterNext_ = INT64_MIN;
}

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

// Reads `n` output samples of clip `c` for local times starting at `local0`
// (one sample = 1/rate seconds of timeline time), honouring retiming.
void AudioMixer::readClip(const Asset& asset, const Clip& c, uint64_t key, Ticks local0, int n, float* out) {
    std::fill(out, out + size_t(n) * size_t(ch_), 0.0f);
    if (usesPitchPreservingRetime(c)) return readStretched(asset, c, key, local0, n, out);
    if (!c.speedRamp.empty()) return readRamp(asset, c, local0, n, out);
    if (c.speed.num == 0) return;  // freeze frame: silence
    const Ticks m0 = c.mediaTime(local0);
    if (!c.isRetimed() || (c.speed.num == c.speed.den)) {
        int64_t s0 = mulDivRound(m0, rate_, kTicksPerSecond);
        if (AudioDecoder* dec = acquire(asset, s0)) {
            dec->read(s0, n, out);
            for (auto& e : pool_)
                if (e.decoder.get() == dec) e.nextSample = s0 + n;
        }
        return;
    }
    // Retimed: read the covered media span and resample linearly (pitch follows speed).
    const double speed = c.speed.toDouble();
    const Ticks m1 = c.mediaTime(local0 + samplesToTicks(n, rate_));
    const int64_t a = mulDivRound(std::min(m0, m1), rate_, kTicksPerSecond);
    const int64_t b = mulDivRound(std::max(m0, m1), rate_, kTicksPerSecond);
    const int span = int(std::max<int64_t>(1, b - a + 1));
    if (span > rate_ * 30) return;  // pathological speeds: stay silent rather than allocate
    scratch2_.assign(size_t(span) * size_t(ch_), 0.0f);
    if (AudioDecoder* dec = acquire(asset, a)) {
        dec->read(a, span, scratch2_.data());
        for (auto& e : pool_)
            if (e.decoder.get() == dec) e.nextSample = a + span;
    }
    // Fractional start phase: rounding m0 to whole samples here would add a phase jump at
    // every mix() call (export calls once per frame: an audible zipper on retimed audio).
    const double startPos = double(m0) * rate_ / double(kTicksPerSecond) - double(a);
    for (int i = 0; i < n; ++i) {
        double pos = std::clamp(startPos + i * speed, 0.0, double(span - 1));
        int i0 = int(pos), i1 = std::min(i0 + 1, span - 1);
        double f = pos - i0;
        for (int ch = 0; ch < ch_; ++ch)
            out[size_t(i) * size_t(ch_) + size_t(ch)] = float(scratch2_[size_t(i0) * size_t(ch_) + size_t(ch)] * (1 - f) +
                                                             scratch2_[size_t(i1) * size_t(ch_) + size_t(ch)] * f);
    }
}

// Variable speed: every output sample i reads media position mediaTime(local0 + i/rate)
// (exact ticks; 14700 ticks per sample at 48 kHz, so the fractional phase is exact to
// 1/14700 sample) with linear interpolation. Pitch follows the speed, like constant-speed
// retiming. Samples inside hold (0 %) segments are silent.
void AudioMixer::readRamp(const Asset& asset, const Clip& c, Ticks local0, int n, float* out) {
    const Ticks m0 = c.mediaTime(local0);
    const Ticks m1 = c.mediaTime(local0 + samplesToTicks(n, rate_));
    const int64_t a = mulDivFloor(std::min(m0, m1), rate_, kTicksPerSecond);
    const int64_t b = mulDivRound(std::max(m0, m1), rate_, kTicksPerSecond) + 1;
    const int span = int(std::max<int64_t>(1, b - a + 1));
    if (span > rate_ * 30) return;  // pathological speeds: stay silent rather than allocate
    scratch2_.assign(size_t(span) * size_t(ch_), 0.0f);
    if (AudioDecoder* dec = acquire(asset, a)) {
        dec->read(a, span, scratch2_.data());
        for (auto& e : pool_)
            if (e.decoder.get() == dec) e.nextSample = a + span;
    }
    for (int i = 0; i < n; ++i) {
        const Ticks li = local0 + samplesToTicks(i, rate_);
        if (c.speedAt(li).num == 0) continue;  // hold
        const double pos = std::clamp(double(c.mediaTime(li)) * rate_ / double(kTicksPerSecond) - double(a), 0.0,
                                      double(span - 1));
        const int i0 = int(pos), i1 = std::min(i0 + 1, span - 1);
        const double f = pos - i0;
        for (int ch = 0; ch < ch_; ++ch)
            out[size_t(i) * size_t(ch_) + size_t(ch)] = float(scratch2_[size_t(i0) * size_t(ch_) + size_t(ch)] * (1 - f) +
                                                             scratch2_[size_t(i1) * size_t(ch_) + size_t(ch)] * f);
    }
}

// Preserve Pitch: WSOLA over the media at the clip's mapping. Output sample i (clip-local
// time local0 + i/rate) is centred on media sample mediaTime(local) (TimeStretch.h: the
// deviation is bounded, nothing accumulates). The stretcher continues across consecutive
// calls; any other start re-anchors it there (seek, first use, an edit that moved the
// clip). It owns a decoder so the media is read as one stream. Holds stay silent.
void AudioMixer::readStretched(const Asset& asset, const Clip& c, uint64_t key, Ticks local0, int n, float* out) {
    StretchEntry& e = stretch_[key];
    e.lastCall = call_;
    if (!e.stretcher) e.stretcher = std::make_unique<TimeStretcher>(rate_, ch_);
    if (!e.decoder || e.assetId != asset.id) {
        // A decoder of the same file left by a clip that ended: reading from a forgotten
        // position seeks exactly like a newly opened decoder (same samples), minus the open.
        e.decoder.reset();
        for (auto it = spareDecoders_.begin(); it != spareDecoders_.end(); ++it)
            if (it->first == asset.id) {
                e.decoder = std::move(it->second);
                spareDecoders_.erase(it);
                e.decoder->forgetPosition();
                break;
            }
        if (!e.decoder) {
            ++stretchOpens_;
            e.decoder = std::make_unique<AudioDecoder>();
            if (!e.decoder->open(asset.path, rate_, ch_)) e.decoder.reset();
        }
        e.assetId = asset.id;
        e.nextLocal = INT64_MIN;
    }
    if (local0 != e.nextLocal) {
        e.stretcher->reset();
        e.anchorLocal = local0;
    }
    const Ticks anchor = e.anchorLocal;
    const int rate = rate_, ch = ch_;
    auto map = [&](int64_t j) { return mulDivRound(c.mediaTime(anchor + samplesToTicks(j, rate)), rate, kTicksPerSecond); };
    AudioDecoder* dec = e.decoder.get();
    auto source = [dec, ch](int64_t pos, int m, float* buf) {
        if (dec) dec->read(pos, m, buf);
        else std::fill(buf, buf + size_t(m) * size_t(ch), 0.0f);
    };
    e.stretcher->render(map, source, n, out);
    e.nextLocal = local0 + samplesToTicks(n, rate_);
    if (!c.speedRamp.empty())
        for (int i = 0; i < n; ++i)
            if (c.speedAt(local0 + samplesToTicks(i, rate_)).num == 0)  // hold
                std::fill(out + size_t(i) * size_t(ch_), out + size_t(i + 1) * size_t(ch_), 0.0f);
}

void AudioMixer::readSource(const Project& project, const Clip& c, uint64_t key, Ticks local0, int n, float* out,
                            int depth) {
    if (c.isMulticam()) {
        // The active audio angle at multicam time: media time = local - angle offset
        // (silence before and after its recording).
        const Asset* asset = nullptr;
        const MulticamAngle* ang = multicamAngle(c, project, true, &asset);
        if (!ang) {
            std::fill(out, out + size_t(n) * size_t(ch_), 0.0f);
            return;
        }
        Clip src;
        src.kind = ClipKind::Media;
        src.assetId = asset->id;
        src.retimeAnchor = ang->offset;  // mediaTime(l) = l - offset at 100 %
        src.mediaAnchor = 0;
        readClip(*asset, src, key, local0, n, out);
        return;
    }
    if (c.isCompound()) {
        // Compound time == the clip's local time: mix the contents at those samples.
        std::fill(out, out + size_t(n) * size_t(ch_), 0.0f);
        const Sequence* def = project.findCompound(c.compoundId);
        if (!def || depth >= kMaxCompoundDepth) return;
        mixSequence(project, *def, mulDivRound(local0, rate_, kTicksPerSecond), n, out, depth + 1, key);
        return;
    }
    const Asset* asset = project.findAsset(c.assetId);
    if (!asset) {
        std::fill(out, out + size_t(n) * size_t(ch_), 0.0f);
        return;
    }
    readClip(*asset, c, key, local0, n, out);
}

void AudioMixer::readClipWithEffects(const Project& project, const Clip& c, uint64_t key, int64_t fromSample,
                                     Ticks local0, Ticks streamBegin, int n, float* out, int depth) {
    if (!hasActiveAudioEffects(c.audioEffects)) {
        readSource(project, c, key, local0, n, out, depth);
        return;
    }
    FxEntry& e = fx_[key];
    e.lastCall = call_;
    if (!e.chain || !e.chain->matches(c.audioEffects)) {  // effects added/removed/enabled: new state
        e.chain = std::make_unique<AudioFxChain>(rate_, ch_);
        e.chain->configure(c.audioEffects);
        e.nextSample = INT64_MIN;
    }
    const int lat = e.chain->latency();
    const Ticks ahead = samplesToTicks(lat, rate_);
    if (fromSample != e.nextSample || local0 != e.nextLocal) {
        // Discontinuity (seek, first use, edit that moved the clip): restart the chain on
        // the clip audio preceding local0 (never before the clip's own audio begins, which
        // is where uninterrupted rendering starts too), plus the latency look-ahead.
        e.chain->reset();
        const int64_t avail = std::max<int64_t>(0, ticksToSamples(local0 - streamBegin, rate_));
        int pre = int(std::min<int64_t>(e.chain->preroll(), avail));
        if (prerollLimit_ >= 0) pre = std::min(pre, prerollLimit_);
        const int primeN = pre + lat;
        if (primeN > 0) {
            std::vector<float>& prime = levels_[size_t(depth)].fx;  // per level: compounds recurse
            prime.resize(size_t(primeN) * size_t(ch_));
            const Ticks p0 = local0 - samplesToTicks(pre, rate_);
            readSource(project, c, key, p0, primeN, prime.data(), depth);
            e.chain->process(c.audioEffects, prime.data(), primeN, p0);  // output discarded
        }
    }
    // (Nested compound mixing may insert entries: unordered_map keeps references valid.)
    readSource(project, c, key, local0 + ahead, n, out, depth);
    e.chain->process(c.audioEffects, out, n, local0 + ahead);
    e.nextSample = fromSample + n;
}

// Master-bus safety limiter: instant-attack peak follower (no sample above the ceiling),
// 50 ms exponential release, stereo-linked. Stateful like the clip effects.
void AudioMixer::masterLimit(int64_t startSample, int frames, float* out) {
    constexpr double kCeiling = 0.8912509381337456;  // -1 dBFS
    if (startSample != limiterNext_) limiterEnv_ = 0;
    limiterNext_ = startSample + frames;
    const double rel = std::exp(-1.0 / (0.050 * rate_));
    for (int i = 0; i < frames; ++i) {
        float* f = out + size_t(i) * size_t(ch_);
        double peak = 0;
        for (int c = 0; c < ch_; ++c) peak = std::max(peak, double(std::abs(f[c])));
        limiterEnv_ = std::max(peak, limiterEnv_ * rel);
        if (limiterEnv_ <= kCeiling) continue;
        const double g = kCeiling / limiterEnv_;
        for (int c = 0; c < ch_; ++c) f[c] = float(f[c] * g);
    }
    if (limiterEnv_ < 1e-30) limiterEnv_ = 0;
}

void AudioMixer::mix(const Project& project, const Sequence& seq, int64_t startSample, int frames, float* out) {
    ++call_;
    std::fill(out, out + size_t(std::max(0, frames)) * size_t(ch_), 0.0f);
    if (frames <= 0) return;
    mixSequence(project, seq, startSample, frames, out, 0, 0);
    // Chains of clips that were not rendered in this call are stale (a continuing stream
    // renders its clip in every call): drop them so memory stays bounded.
    for (auto it = fx_.begin(); it != fx_.end();) it = it->second.lastCall == call_ ? std::next(it) : fx_.erase(it);
    for (auto it = stretch_.begin(); it != stretch_.end();) {
        if (it->second.lastCall == call_) {
            ++it;
            continue;
        }
        if (it->second.decoder) {  // keep the opened file for the next clip of the same media
            spareDecoders_.emplace_back(it->second.assetId, std::move(it->second.decoder));
            if (spareDecoders_.size() > kMaxSpareDecoders) spareDecoders_.pop_front();
        }
        it = stretch_.erase(it);
    }
    if (seq.masterLimiter) masterLimit(startSample, frames, out);
    else limiterNext_ = INT64_MIN;
    // Hard clip to the legal range: the final safety in every case.
    for (int i = 0; i < frames * ch_; ++i) out[i] = std::clamp(out[i], -1.0f, 1.0f);
}

void AudioMixer::mixSequence(const Project& project, const Sequence& seq, int64_t startSample, int frames, float* out,
                             int depth, uint64_t instance) {
    const int64_t endSample = startSample + frames;
    auto toSample = [&](Ticks t) { return mulDivRound(t, rate_, kTicksPerSecond); };

    struct Fade {
        int64_t begin = 0, end = 0;  // timeline samples
        bool active = false;
    };
    struct Span {
        const Clip* clip;
        Ticks clipPos;     // timeline position of the clip's first frame
        int64_t from, to;  // timeline samples to render
        int64_t begin;     // timeline sample where the clip's audio stream starts (incl. transition pre-roll)
        Fade xin, xout;    // equal-power crossfades: incoming (sin) at the head, outgoing (cos) at the tail
    };
    std::vector<Span> spans;
    for (const auto& pc : layoutSequence(seq)) {
        if (pc.clip->isStoryline() || !isAudible(*pc.clip, project)) continue;
        Span s{pc.clip, pc.range.start, std::max(toSample(pc.range.start), startSample),
               std::min(toSample(pc.range.end()), endSample), toSample(pc.range.start)};
        spans.push_back(s);
    }
    // Primary transitions: extend both clips across the transition region with an
    // equal-power crossfade.
    {
        Ticks pos = 0;
        for (size_t i = 0; i + 1 < seq.primary.size(); ++i) {
            pos += seq.primary[i].duration;
            const Ticks d = seq.primary[i].transitionOut;
            if (d <= 0) continue;
            const int64_t xb = toSample(pos - d / 2), xe = toSample(pos - d / 2 + d);
            if (xe <= startSample || xb >= endSample) continue;
            const Clip* a = &seq.primary[i];
            const Clip* b = &seq.primary[i + 1];
            for (auto& s : spans) {
                if (s.clip == a) {
                    s.to = std::min(xe, endSample);
                    s.xout = {xb, xe, true};
                } else if (s.clip == b) {
                    s.from = std::max(xb, startSample);
                    s.begin = std::min(s.begin, xb);
                    s.xin = {xb, xe, true};
                }
            }
        }
    }
    for (const auto& s : spans) {
        if (s.to <= s.from) continue;
        const Clip& c = *s.clip;
        const int n = int(s.to - s.from);
        std::vector<float>& buf = levels_[size_t(depth)].clip;  // nested compounds use deeper levels
        buf.resize(size_t(n) * size_t(ch_));
        const Ticks local0 = c.start + (samplesToTicks(s.from, rate_) - s.clipPos);
        const Ticks streamBegin = c.start + (samplesToTicks(s.begin, rate_) - s.clipPos);
        const uint64_t key = instanceKey(instance, c.id);
        readClipWithEffects(project, c, key, s.from, local0, streamBegin, n, buf.data(), depth);
        if (auto it = fx_.find(key); it != fx_.end())  // where the next call continues this clip
            it->second.nextLocal = c.start + (samplesToTicks(s.from + n, rate_) - s.clipPos);
        const int64_t clipStart = toSample(s.clipPos), clipEnd = toSample(s.clipPos + c.duration);
        const int64_t fadeIn = toSample(c.settings.fadeIn), fadeOut = toSample(c.settings.fadeOut);
        const bool animatedVolume = c.settings.keyframes.count(prop::kVolumeDb) > 0;
        const float baseGain = float(std::pow(10.0, c.settings.volumeDb / 20.0));
        float* dst = out + size_t(s.from - startSample) * size_t(ch_);
        for (int i = 0; i < n; ++i) {
            const int64_t ts = s.from + i;
            float g = baseGain;
            if (animatedVolume) {
                Ticks local = c.start + (samplesToTicks(ts, rate_) - s.clipPos);
                g = float(std::pow(10.0, c.settings.animated(prop::kVolumeDb, c.settings.volumeDb, local) / 20.0));
            }
            constexpr double kHalfPi = std::numbers::pi / 2;
            // Fades apply inside the clip only (transition pre-roll/post-roll is governed by
            // the crossfade); clamping avoids negative, phase-inverted gains there.
            if (fadeIn > 0 && ts - clipStart < fadeIn)
                g *= float(std::sin(kHalfPi * std::clamp(double(ts - clipStart) / double(fadeIn), 0.0, 1.0)));
            if (fadeOut > 0 && clipEnd - ts < fadeOut)
                g *= float(std::sin(kHalfPi * std::clamp(double(clipEnd - ts) / double(fadeOut), 0.0, 1.0)));
            for (const Fade* fd : {&s.xin, &s.xout}) {
                if (!fd->active || ts < fd->begin || ts >= fd->end) continue;
                double p = double(ts - fd->begin) / double(std::max<int64_t>(1, fd->end - fd->begin));
                g *= float(fd == &s.xout ? std::cos(kHalfPi * p) : std::sin(kHalfPi * p));
            }
            for (int ch = 0; ch < ch_; ++ch) dst[size_t(i) * size_t(ch_) + size_t(ch)] += buf[size_t(i) * size_t(ch_) + size_t(ch)] * g;
        }
    }
}

}  // namespace vela
