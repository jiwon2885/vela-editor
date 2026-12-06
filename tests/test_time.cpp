#include "vela/core/Time.h"

#include <catch2/catch_test_macros.hpp>

using namespace vela;

TEST_CASE("standard frame rates divide the tick clock exactly") {
    for (auto r : {FrameRate(24000, 1001), FrameRate(24, 1), FrameRate(25, 1), FrameRate(30000, 1001),
                   FrameRate(30, 1), FrameRate(48000, 1001), FrameRate(50, 1), FrameRate(60000, 1001),
                   FrameRate(60, 1), FrameRate(120000, 1001), FrameRate(120, 1)}) {
        INFO(r.num << "/" << r.den);
        CHECK(r.isExact());
        for (int64_t f : {0LL, 1LL, 29LL, 1001LL, 107892LL, 2'592'000LL}) {
            CHECK(r.ticksToFrame(r.frameToTicks(f)) == f);
            CHECK(r.ticksToFrame(r.frameToTicks(f) + r.frameDuration() - 1) == f);
        }
    }
}

TEST_CASE("audio sample rates are exact") {
    for (int sr : {8000, 16000, 22050, 32000, 44100, 48000, 88200, 96000, 192000}) {
        INFO(sr);
        CHECK(kTicksPerSecond % sr == 0);
        CHECK(ticksToSamples(samplesToTicks(123456789, sr), sr) == 123456789);
    }
}

TEST_CASE("no drift over 24 hours at 29.97") {
    FrameRate r(30000, 1001);
    int64_t frames = 24LL * 3600 * 30000 / 1001;
    Ticks t = r.frameToTicks(frames);
    CHECK(t == frames * r.frameDuration());
}

TEST_CASE("mulDiv handles large values and signs") {
    CHECK(mulDivRound(int64_t(1) << 40, int64_t(1) << 20, int64_t(1) << 30) == (int64_t(1) << 30));
    CHECK(mulDivFloor(-7, 1, 2) == -4);
    CHECK(mulDivRound(-7, 1, 2) == -4);
    CHECK(mulDivRound(7, 1, 2) == 4);
    CHECK_THROWS(mulDivRound(INT64_MAX, 4, 1));
}

TEST_CASE("timebase conversion") {
    CHECK(timebaseToTicks(90000, 1, 90000) == kTicksPerSecond);
    CHECK(ticksToTimebase(kTicksPerSecond, 1, 15360) == 15360);
}

TEST_CASE("timecode and rational formatting") {
    CHECK(formatTimecode(FrameRate(30, 1).frameToTicks(30 * 3661 + 5), FrameRate(30, 1)) == "01:01:01:05");
    CHECK(ticksToRationalSeconds(FrameRate(30000, 1001).frameDuration()) == "1001/30000s");
    CHECK(ticksToRationalSeconds(5 * kTicksPerSecond) == "5s");
}
