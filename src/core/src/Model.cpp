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
