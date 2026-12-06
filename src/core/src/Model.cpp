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

}  // namespace vela
