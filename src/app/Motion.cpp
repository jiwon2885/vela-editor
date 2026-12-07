#include "Motion.h"

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QScreen>
#include <QTimer>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <utility>

namespace vela::motion {

namespace {
std::function<double()>& testClock() {
    static std::function<double()> c;
    return c;
}
bool g_userEnabled = true;
bool g_override = false;
}  // namespace

double easeOutCubic(double s) {
    s = std::clamp(s, 0.0, 1.0);
    const double u = 1.0 - s;
    return 1.0 - u * u * u;
}

double easeInOutCubic(double s) {
    s = std::clamp(s, 0.0, 1.0);
    if (s < 0.5) return 4.0 * s * s * s;
    const double u = -2.0 * s + 2.0;
    return 1.0 - u * u * u / 2.0;
}

double nowMs() {
    if (const auto& c = testClock()) return c();
    static QElapsedTimer t = [] {
        QElapsedTimer e;
        e.start();
        return e;
    }();
    return double(t.nsecsElapsed()) * 1e-6;
}

void setClockForTesting(std::function<double()> clock) { testClock() = std::move(clock); }

bool userEnabled() { return g_userEnabled; }
void setUserEnabled(bool on) { g_userEnabled = on; }
void setAutomationOverride(bool on) { g_override = on; }

#ifndef __APPLE__
bool systemReducesMotion() { return false; }  // macOS only (Motion_mac.mm)
#endif

bool enabled() {
    if (!g_userEnabled) return false;
    // Tests force motion on regardless of the host's accessibility settings (CI Macs report
    // Reduce Motion).
    if (g_override) return true;
    {
        // Automation (benchmarks, smoke test, GUI tests on the offscreen platform): instant.
        if (!qApp) return false;
        static const bool offscreen = QGuiApplication::platformName() == QLatin1String("offscreen");
        if (offscreen || qApp->property("vela.nonInteractive").toBool()) return false;
    }
    return !systemReducesMotion();
}

double Tween::progress(double now) const {
    if (duration <= 0) return 1.0;
    return std::clamp((now - start) / duration, 0.0, 1.0);
}

Ticker::Ticker(QWidget* owner, std::function<void()> tick) : QObject(owner), owner_(owner), timer_(new QTimer(this)) {
    timer_->setTimerType(Qt::PreciseTimer);
    connect(timer_, &QTimer::timeout, this, std::move(tick));
}

void Ticker::start() {
    if (timer_->isActive()) return;
    // One tick per display refresh (16 ms at 60 Hz, 8 ms on a 120 Hz ProMotion panel).
    const QScreen* s = owner_->screen();
    const double hz = s ? s->refreshRate() : 60.0;
    timer_->start(std::clamp(int(1000.0 / std::max(30.0, hz)), 4, 33));
}

void Ticker::stop() { timer_->stop(); }
bool Ticker::isActive() const { return timer_->isActive(); }

}  // namespace vela::motion
