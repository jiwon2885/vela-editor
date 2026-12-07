#include "vela/core/Model.h"

#include <algorithm>

namespace vela {

double evalKeyframes(const std::vector<Keyframe>& keys, Ticks t, double base) {
    if (keys.empty()) return base;
    if (t <= keys.front().t) return keys.front().v;
    if (t >= keys.back().t) return keys.back().v;
    // Keyframes are kept sorted by time (Timeline::setKeyframe maintains this).
    auto hi = std::upper_bound(keys.begin(), keys.end(), t, [](Ticks x, const Keyframe& k) { return x < k.t; });
    const Keyframe& b = *hi;
    const Keyframe& a = *(hi - 1);
    if (a.interp == Interp::Hold || b.t == a.t) return a.v;
    double u = double(t - a.t) / double(b.t - a.t);
    if (a.interp == Interp::Ease) u = u * u * (3.0 - 2.0 * u);  // smoothstep
    return a.v + (b.v - a.v) * u;
}

// ---- Retiming ---------------------------------------------------------------------------

Ticks Clip::rampMediaTime(Ticks local) const {
    const auto& r = speedRamp;
    Ticks m = mediaAnchor;  // media position at r[0].begin
    if (local <= r.front().begin) return m + mulDivRound(local - r.front().begin, r.front().speed.num, r.front().speed.den);
    for (size_t i = 0; i < r.size(); ++i) {
        const Rational s = r[i].speed;
        if (i + 1 == r.size() || local < r[i + 1].begin) return m + mulDivRound(local - r[i].begin, s.num, s.den);
        m += mulDivRound(r[i + 1].begin - r[i].begin, s.num, s.den);  // whole segment
    }
    return m;  // unreachable
}

Rational Clip::speedAt(Ticks local) const {
    if (speedRamp.empty()) return speed;
    size_t i = 0;
    while (i + 1 < speedRamp.size() && local >= speedRamp[i + 1].begin) ++i;
    return speedRamp[i].speed;
}

Ticks Clip::displayTime(Ticks local, const FrameRate& mediaRate) const {
    const Ticks m = mediaTime(local);
    if (speedAt(local).num >= 0 || !mediaRate.valid()) return m;
    // Reverse: the frame that ends at or after m, i.e. the one containing m - 1 tick,
    // returned as its exact start (no decoder timestamp tolerance can reach the next one).
    return mediaRate.frameToTicks(mediaRate.ticksToFrame(m - 1));
}

const char* blendModeName(BlendMode m) {
    switch (m) {
        case BlendMode::Normal: return "normal";
        case BlendMode::Multiply: return "multiply";
        case BlendMode::Screen: return "screen";
        case BlendMode::Overlay: return "overlay";
        case BlendMode::Add: return "add";
        case BlendMode::Darken: return "darken";
        case BlendMode::Lighten: return "lighten";
        case BlendMode::Difference: return "difference";
        case BlendMode::SoftLight: return "soft-light";
    }
    return "normal";
}

const char* blendModeLabel(BlendMode m) {
    switch (m) {
        case BlendMode::Normal: return "Normal";
        case BlendMode::Multiply: return "Multiply";
        case BlendMode::Screen: return "Screen";
        case BlendMode::Overlay: return "Overlay";
        case BlendMode::Add: return "Add";
        case BlendMode::Darken: return "Darken";
        case BlendMode::Lighten: return "Lighten";
        case BlendMode::Difference: return "Difference";
        case BlendMode::SoftLight: return "Soft Light";
    }
    return "Normal";
}

BlendMode blendModeFromName(const std::string& s) {
    for (BlendMode m : kBlendModes)
        if (s == blendModeName(m)) return m;
    return BlendMode::Normal;
}

const char* textAnimationName(TextAnimation a) {
    switch (a) {
        case TextAnimation::None: return "none";
        case TextAnimation::Fade: return "fade";
        case TextAnimation::SlideUp: return "slide-up";
        case TextAnimation::SlideLeft: return "slide-left";
        case TextAnimation::Scale: return "scale";
        case TextAnimation::Typewriter: return "typewriter";
    }
    return "none";
}

const char* textAnimationLabel(TextAnimation a) {
    switch (a) {
        case TextAnimation::None: return "None";
        case TextAnimation::Fade: return "Fade";
        case TextAnimation::SlideUp: return "Slide Up";
        case TextAnimation::SlideLeft: return "Slide Left";
        case TextAnimation::Scale: return "Scale";
        case TextAnimation::Typewriter: return "Typewriter";
    }
    return "None";
}

TextAnimation textAnimationFromName(const std::string& s) {
    for (TextAnimation a : kTextAnimations)
        if (s == textAnimationName(a)) return a;
    return TextAnimation::None;
}

}  // namespace vela
