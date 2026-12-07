// Measurement helpers for benchmarks, soak tests and the app's --bench-* modes (no Qt).
//
// Everything here only observes the process; nothing changes engine behaviour.
// See PERFORMANCE.md for the procedures that use these.
#pragma once

#include <chrono>
#include <cstdint>
#include <vector>

namespace vela::bench {

struct ProcessStats {
    double cpuSeconds = 0;      // user + kernel CPU time of the whole process (all threads)
    int64_t rssBytes = 0;       // resident set / working set
    int64_t peakRssBytes = 0;   // peak resident set / peak working set
    int64_t privateBytes = 0;   // committed private memory (Windows), 0 where unknown
};
ProcessStats processStats();

// Seconds since the operating system created this process (includes loader/DLL time),
// or a negative value if the platform does not report it.
double secondsSinceProcessStart();

class Stopwatch {
public:
    Stopwatch() : t0_(std::chrono::steady_clock::now()) {}
    void restart() { t0_ = std::chrono::steady_clock::now(); }
    double ms() const { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0_).count(); }
    double seconds() const { return ms() / 1000.0; }

private:
    std::chrono::steady_clock::time_point t0_;
};

struct Summary {
    size_t n = 0;
    double median = 0, mean = 0, min = 0, max = 0, p90 = 0;
};
// Order statistics of a sample (empty input gives zeros).
Summary summarize(std::vector<double> values);

// Least-squares slope of y over x (0 for fewer than two points).
double linearSlope(const std::vector<double>& x, const std::vector<double>& y);

}  // namespace vela::bench
