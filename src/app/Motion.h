// Motion: shared timing, easing and the global switch for interface animations.
//
// Animations only change what is painted. Models, hit-testing and edits always use the
// final state, so motion never delays input. Everything is instant when the user turns
// animations off (View > Interface Animations), when macOS "Reduce motion" is on, and in
// automation (offscreen platform, --smoke-test, benchmarks), so tests and benchmarks see
// exactly the old behaviour unless a test opts in with setAutomationOverride(true).
#pragma once

#include <QObject>

#include <functional>

class QTimer;
class QWidget;

namespace vela::motion {

// Durations in milliseconds. Short: motion explains a change, it must never be waited for.
inline constexpr double kHoverMs = 100;      // hover highlight in/out
inline constexpr double kSelectMs = 120;     // selection outline in/out
inline constexpr double kRippleMs = 190;     // clips gliding to new positions after an edit
inline constexpr double kAppearMs = 170;     // inserted clips fading/scaling in
inline constexpr double kDisappearMs = 150;  // deleted clips fading out
inline constexpr double kZoomMs = 170;       // zoom in/out/fit around an anchor
inline constexpr double kScrollMs = 130;     // one mouse-wheel step
inline constexpr double kPageMs = 220;       // playhead follow: page turn
inline constexpr double kGuideFadeMs = 120;  // snap guide fading out

// QSettings key of the preference (bool, default true).
inline constexpr const char* kSettingsKey = "view/interfaceAnimations";

// ---- easing (s in [0, 1], clamped) -----------------------------------------------------
double easeOutCubic(double s);
double easeInOutCubic(double s);
inline double lerp(double a, double b, double t) { return a + (b - a) * t; }

// ---- clock -------------------------------------------------------------------------------
// Monotonic milliseconds. Tests install their own clock to step animations deterministically.
double nowMs();
void setClockForTesting(std::function<double()> clock);  // empty function: the real clock

// ---- global switch ---------------------------------------------------------------------
// True when animations should run: the user preference is on, the system does not ask for
// reduced motion, and the app is interactive (or a test forced it with the override).
bool enabled();
bool userEnabled();
void setUserEnabled(bool on);  // the caller persists it (QSettings kSettingsKey)
// GUI tests: animate even on the offscreen platform / in automation mode.
void setAutomationOverride(bool on);
// macOS: System Settings > Accessibility > Display > Reduce motion. Always false elsewhere.
bool systemReducesMotion();

// ---- a single animated value -----------------------------------------------------------
// Moves from `from` to `to` with ease-out cubic over `duration` ms starting at `start`.
// A retarget starts from the value shown at that moment, so a new edit during an animation
// never makes anything jump.
struct Tween {
    double from = 0, to = 0;
    double start = 0, duration = 0;

    bool running(double now) const { return duration > 0 && now < start + duration; }
    double progress(double now) const;
    double value(double now) const { return running(now) ? lerp(from, to, easeOutCubic(progress(now))) : to; }
    void set(double v) {
        from = to = v;
        duration = 0;
    }
    // Animate from what is shown now to `target`.
    void retarget(double target, double now, double durationMs) { animate(value(now), target, now, durationMs); }
    void animate(double fromValue, double target, double now, double durationMs) {
        from = fromValue;
        to = target;
        start = now;
        duration = durationMs;
    }
};

// ---- frame ticker ----------------------------------------------------------------------
// Calls `tick` at the display refresh rate (60/120 Hz from the widget's screen) while
// started. The owner stops it as soon as nothing animates, so an idle UI uses no timer.
class Ticker : public QObject {
    Q_OBJECT
public:
    Ticker(QWidget* owner, std::function<void()> tick);
    void start();
    void stop();
    bool isActive() const;

private:
    QWidget* owner_;
    QTimer* timer_;
};

}  // namespace vela::motion
