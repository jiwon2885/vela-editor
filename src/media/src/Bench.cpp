#include "vela/media/Bench.h"

#include <algorithm>
#include <cmath>
#include <numeric>

#if defined(_WIN32)
#include <windows.h>
#include <psapi.h>  // GetProcessMemoryInfo maps to kernel32's K32GetProcessMemoryInfo (PSAPI_VERSION 2)
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <unistd.h>
#else
#include <sys/resource.h>
#include <unistd.h>

#include <fstream>
#include <string>
#endif

namespace vela::bench {

#if defined(_WIN32)
namespace {
double fileTimeSeconds(const FILETIME& f) {
    ULARGE_INTEGER u;
    u.LowPart = f.dwLowDateTime;
    u.HighPart = f.dwHighDateTime;
    return double(u.QuadPart) * 1e-7;  // 100 ns units
}
}  // namespace
#endif

ProcessStats processStats() {
    ProcessStats s;
#if defined(_WIN32)
    FILETIME created, exited, kernel, user;
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        s.cpuSeconds = fileTimeSeconds(kernel) + fileTimeSeconds(user);
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof pmc)) {
        s.rssBytes = int64_t(pmc.WorkingSetSize);
        s.peakRssBytes = int64_t(pmc.PeakWorkingSetSize);
        s.privateBytes = int64_t(pmc.PrivateUsage);
    }
#else
    rusage ru{};
    if (getrusage(RUSAGE_SELF, &ru) == 0) {
        s.cpuSeconds = double(ru.ru_utime.tv_sec) + ru.ru_utime.tv_usec * 1e-6 + double(ru.ru_stime.tv_sec) +
                       ru.ru_stime.tv_usec * 1e-6;
#if defined(__APPLE__)
        s.peakRssBytes = int64_t(ru.ru_maxrss);  // bytes on macOS
#else
        s.peakRssBytes = int64_t(ru.ru_maxrss) * 1024;  // KiB on Linux
#endif
    }
#if defined(__APPLE__)
    mach_task_basic_info info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS)
        s.rssBytes = int64_t(info.resident_size);
#else
    std::ifstream statm("/proc/self/statm");
    long pages = 0, resident = 0;
    if (statm >> pages >> resident) s.rssBytes = int64_t(resident) * sysconf(_SC_PAGESIZE);
#endif
#endif
    return s;
}

double secondsSinceProcessStart() {
#if defined(_WIN32)
    FILETIME created, exited, kernel, user, now;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return -1;
    GetSystemTimePreciseAsFileTime(&now);
    return fileTimeSeconds(now) - fileTimeSeconds(created);
#elif defined(__APPLE__)
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
    kinfo_proc kp{};
    size_t len = sizeof kp;
    if (sysctl(mib, 4, &kp, &len, nullptr, 0) != 0) return -1;
    timeval now{};
    gettimeofday(&now, nullptr);
    const timeval st = kp.kp_proc.p_starttime;
    return double(now.tv_sec - st.tv_sec) + double(now.tv_usec - st.tv_usec) * 1e-6;
#else
    return -1;
#endif
}

Summary summarize(std::vector<double> v) {
    Summary s;
    s.n = v.size();
    if (v.empty()) return s;
    std::sort(v.begin(), v.end());
    s.min = v.front();
    s.max = v.back();
    s.mean = std::accumulate(v.begin(), v.end(), 0.0) / double(v.size());
    const size_t n = v.size();
    s.median = n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
    s.p90 = v[std::min(n - 1, size_t(std::ceil(0.9 * double(n))) - 1)];
    return s;
}

double linearSlope(const std::vector<double>& x, const std::vector<double>& y) {
    const size_t n = std::min(x.size(), y.size());
    if (n < 2) return 0;
    double mx = 0, my = 0;
    for (size_t i = 0; i < n; ++i) {
        mx += x[i];
        my += y[i];
    }
    mx /= double(n);
    my /= double(n);
    double sxy = 0, sxx = 0;
    for (size_t i = 0; i < n; ++i) {
        sxy += (x[i] - mx) * (y[i] - my);
        sxx += (x[i] - mx) * (x[i] - mx);
    }
    return sxx > 0 ? sxy / sxx : 0;
}

}  // namespace vela::bench
