// Exact time representation for the edit model.
//
// All project/timeline times are integer "ticks" at 705,600,000 ticks per second
// (the "flick" unit). Every common video frame rate (23.976, 24, 25, 29.97, 30,
// 47.952, 48, 50, 59.94, 60, 119.88, 120) and audio sample rate (8k..192k incl.
// 44.1k) divides it exactly, so frame boundaries are exact integers and edits never
// accumulate rounding error. int64 ticks cover ~413 years.
#pragma once

#include <cstdint>
#include <compare>
#include <numeric>
#include <stdexcept>
#include <string>

namespace vela {

using Ticks = int64_t;
inline constexpr Ticks kTicksPerSecond = 705'600'000;

// (a * b) / c with 128-bit intermediate, rounded to nearest (ties away from zero).
int64_t mulDivRound(int64_t a, int64_t b, int64_t c);
// (a * b) / c with 128-bit intermediate, floor division.
int64_t mulDivFloor(int64_t a, int64_t b, int64_t c);

struct Rational {
    int64_t num = 0;
    int64_t den = 1;

    constexpr Rational() = default;
    constexpr Rational(int64_t n, int64_t d) : num(n), den(d) {}

    Rational reduced() const {
        if (den == 0) throw std::invalid_argument("Rational with zero denominator");
        int64_t g = std::gcd(num, den);
        if (g == 0) g = 1;
        int64_t n = num / g, d = den / g;
        if (d < 0) { n = -n; d = -d; }
        return {n, d};
    }
    double toDouble() const { return den ? double(num) / double(den) : 0.0; }
    bool valid() const { return num > 0 && den > 0; }
    friend bool operator==(const Rational& a, const Rational& b) {
        auto x = a.reduced(), y = b.reduced();
        return x.num == y.num && x.den == y.den;
    }
};

// A frame rate expressed as frames per second (e.g. 30000/1001).
struct FrameRate : Rational {
    using Rational::Rational;
    constexpr FrameRate() : Rational(30, 1) {}
    FrameRate(const Rational& r) : Rational(r) {}

    // Duration of one frame in ticks. Exact for standard rates.
    Ticks frameDuration() const { return mulDivRound(kTicksPerSecond, den, num); }
    // Start time of frame index n.
    Ticks frameToTicks(int64_t frame) const { return mulDivRound(frame, kTicksPerSecond * den, num); }
    // Index of the frame containing time t (floor).
    int64_t ticksToFrame(Ticks t) const { return mulDivFloor(t, num, kTicksPerSecond * den); }
    // Nearest frame index to t.
    int64_t ticksToNearestFrame(Ticks t) const { return mulDivRound(t, num, kTicksPerSecond * den); }
    // Snap t to the start of the frame containing it.
    Ticks floorToFrame(Ticks t) const { return frameToTicks(ticksToFrame(t)); }
    Ticks roundToFrame(Ticks t) const { return frameToTicks(ticksToNearestFrame(t)); }
    // True if the rate divides the tick clock exactly (all standard rates do).
    bool isExact() const;
    std::string toString() const;
};

// Convert a stream timestamp in an arbitrary time base (e.g. AVStream::time_base) to ticks.
inline Ticks timebaseToTicks(int64_t pts, int64_t tbNum, int64_t tbDen) {
    return mulDivRound(pts, kTicksPerSecond * tbNum, tbDen);
}
inline int64_t ticksToTimebase(Ticks t, int64_t tbNum, int64_t tbDen) {
    return mulDivRound(t, tbDen, kTicksPerSecond * tbNum);
}
inline double ticksToSeconds(Ticks t) { return double(t) / double(kTicksPerSecond); }
inline Ticks secondsToTicks(double s) { return Ticks(s * double(kTicksPerSecond) + (s >= 0 ? 0.5 : -0.5)); }
// Sample index <-> ticks for audio.
inline Ticks samplesToTicks(int64_t samples, int sampleRate) { return mulDivRound(samples, kTicksPerSecond, sampleRate); }
inline int64_t ticksToSamples(Ticks t, int sampleRate) { return mulDivFloor(t, sampleRate, kTicksPerSecond); }

struct TimeRange {
    Ticks start = 0;
    Ticks duration = 0;
    Ticks end() const { return start + duration; }
    bool contains(Ticks t) const { return t >= start && t < end(); }
    bool overlaps(const TimeRange& o) const { return start < o.end() && o.start < end(); }
    auto operator<=>(const TimeRange&) const = default;
};

// SMPTE-style non-drop timecode HH:MM:SS:FF for display.
std::string formatTimecode(Ticks t, const FrameRate& rate);
// Parses SMPTE timecode "HH:MM:SS:FF" (non-drop) or "HH:MM:SS;FF" / "HH:MM:SS.FF" (drop
// frame, 29.97/59.94) at `rate` into ticks since 00:00:00:00. False if malformed.
bool parseTimecode(const std::string& tc, const FrameRate& rate, Ticks& out);
// Rational seconds string for FCPXML-style output, e.g. "1001/30000s" or "5s".
std::string ticksToRationalSeconds(Ticks t);

}  // namespace vela
