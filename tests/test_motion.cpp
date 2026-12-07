// Unit tests of the interface motion helper (src/app/Motion.h): easing curves, tweens on an
// injected clock, retargeting, the global switch and the frame ticker. Linked into
// vela_gui_tests (the switch and the ticker need a QApplication; main() is in test_gui.cpp).
#include "Motion.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QApplication>
#include <QTest>
#include <QWidget>

using namespace vela;
using Catch::Approx;

namespace {
// Installs a manual clock for one test and restores the real one afterwards.
struct ManualClock {
    double now = 5000;
    ManualClock() {
        motion::setClockForTesting([this] { return now; });
    }
    ~ManualClock() { motion::setClockForTesting({}); }
};
}  // namespace

TEST_CASE("Motion: easing curves run from 0 to 1, clamped and monotonic") {
    for (auto* f : {&motion::easeOutCubic, &motion::easeInOutCubic}) {
        CHECK(f(0.0) == 0.0);
        CHECK(f(1.0) == 1.0);
        CHECK(f(-0.5) == 0.0);
        CHECK(f(1.5) == 1.0);
        double prev = 0;
        for (int i = 1; i <= 200; ++i) {
            const double v = f(i / 200.0);
            CHECK(v >= prev);
            prev = v;
        }
    }
    // Ease-out: fast start, gentle landing. Ease-in-out: symmetric.
    CHECK(motion::easeOutCubic(0.5) == Approx(0.875));
    CHECK(motion::easeOutCubic(0.1) > 0.25);
    CHECK(motion::easeInOutCubic(0.5) == Approx(0.5));
    CHECK(motion::easeInOutCubic(0.25) == Approx(1.0 - motion::easeInOutCubic(0.75)));
    CHECK(motion::lerp(10, 20, 0.25) == Approx(12.5));
}

TEST_CASE("Motion: a tween follows the injected clock and lands exactly on its target") {
    ManualClock clock;
    CHECK(motion::nowMs() == 5000);
    motion::Tween t;
    t.set(10);
    CHECK_FALSE(t.running(motion::nowMs()));
    CHECK(t.value(motion::nowMs()) == 10);

    t.animate(10, 110, motion::nowMs(), 200);
    CHECK(t.running(clock.now));
    CHECK(t.value(clock.now) == 10);  // starts where it was
    clock.now += 100;
    CHECK(t.progress(clock.now) == Approx(0.5));
    CHECK(t.value(clock.now) == Approx(10 + 100 * 0.875));  // ease-out cubic at half time
    CHECK(t.value(clock.now) > 10);
    CHECK(t.value(clock.now) < 110);
    clock.now += 100;
    CHECK_FALSE(t.running(clock.now));
    CHECK(t.value(clock.now) == 110);  // exactly, not approximately
    clock.now += 1e6;
    CHECK(t.value(clock.now) == 110);
}

TEST_CASE("Motion: retargeting mid-animation starts from the shown value (no jump)") {
    motion::Tween t;
    t.animate(0, 100, 0, 200);
    const double shown = t.value(100);
    REQUIRE(shown > 0);
    REQUIRE(shown < 100);
    t.retarget(-50, 100, 200);  // e.g. undo while clips still glide
    CHECK(t.value(100) == Approx(shown));
    CHECK(t.from == Approx(shown));
    CHECK(t.value(150) < shown);  // now heading to the new target
    CHECK(t.value(150) > -50);
    CHECK(t.value(300) == -50);
    // A retarget after the end starts from the target reached.
    t.retarget(20, 400, 100);
    CHECK(t.value(400) == -50);
    CHECK(t.value(450) > -50);
    CHECK(t.value(500) == 20);
    // Zero duration: immediate.
    t.retarget(7, 600, 0);
    CHECK_FALSE(t.running(600));
    CHECK(t.value(600) == 7);
}

TEST_CASE("Motion: the global switch combines the preference, automation and the test override") {
    const bool user = motion::userEnabled();
    motion::setUserEnabled(true);
    motion::setAutomationOverride(false);
    // GUI tests run on the offscreen platform: automation, so everything is instant.
    if (QGuiApplication::platformName() == QLatin1String("offscreen")) CHECK_FALSE(motion::enabled());
    motion::setAutomationOverride(true);
    CHECK(motion::enabled() == !motion::systemReducesMotion());
    motion::setUserEnabled(false);
    CHECK_FALSE(motion::enabled());  // the preference always wins
    motion::setUserEnabled(true);
    // --smoke-test / --bench-* mark the app non-interactive: off unless overridden.
    qApp->setProperty("vela.nonInteractive", true);
    CHECK(motion::enabled() == !motion::systemReducesMotion());
    motion::setAutomationOverride(false);
    CHECK_FALSE(motion::enabled());
    qApp->setProperty("vela.nonInteractive", QVariant());
    motion::setUserEnabled(user);
#ifndef __APPLE__
    CHECK_FALSE(motion::systemReducesMotion());
#endif
}

TEST_CASE("Motion: the frame ticker calls back only while started") {
    QWidget w;
    int ticks = 0;
    auto* ticker = new motion::Ticker(&w, [&] { ++ticks; });
    CHECK_FALSE(ticker->isActive());
    QTest::qWait(60);
    CHECK(ticks == 0);
    ticker->start();
    CHECK(ticker->isActive());
    REQUIRE(QTest::qWaitFor([&] { return ticks >= 3; }, 2000));
    ticker->stop();
    CHECK_FALSE(ticker->isActive());
    const int stopped = ticks;
    QTest::qWait(80);
    CHECK(ticks == stopped);
}
