#include "vela/media/Sync.h"

#include "vela/media/Media.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <numbers>

namespace vela {

namespace {

using cd = std::complex<double>;

// In-place iterative radix-2 FFT (size must be a power of two). The inverse is not scaled.
void fft(std::vector<cd>& a, bool inverse) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = 2 * std::numbers::pi / double(len) * (inverse ? 1 : -1);
        const cd wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            cd w(1);
            for (size_t k = 0; k < len / 2; ++k) {
                const cd u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

}  // namespace

LagEstimate estimateLag(const std::vector<float>& a, const std::vector<float>& b, int64_t maxLag, int64_t minOverlap) {
    LagEstimate r;
    const int64_t na = int64_t(a.size()), nb = int64_t(b.size());
    if (na == 0 || nb == 0) return r;
    minOverlap = std::max<int64_t>(1, std::min(minOverlap, std::min(na, nb)));
    double ma = 0, mb = 0;
    for (float x : a) ma += x;
    for (float x : b) mb += x;
    ma /= double(na);
    mb /= double(nb);
    size_t n = 1;
    while (n < size_t(na + nb)) n <<= 1;  // no circular wrap for any lag
    std::vector<cd> A(n), B(n);
    std::vector<double> pa(size_t(na) + 1, 0.0), pb(size_t(nb) + 1, 0.0);  // prefix sums of squares
    for (int64_t i = 0; i < na; ++i) {
        const double v = a[size_t(i)] - ma;
        A[size_t(i)] = v;
        pa[size_t(i) + 1] = pa[size_t(i)] + v * v;
    }
    for (int64_t i = 0; i < nb; ++i) {
        const double v = b[size_t(i)] - mb;
        B[size_t(i)] = v;
        pb[size_t(i) + 1] = pb[size_t(i)] + v * v;
    }
    fft(A, false);
    fft(B, false);
    for (size_t k = 0; k < n; ++k) B[k] *= std::conj(A[k]);
    fft(B, true);  // B[L mod n] * n = sum_n b[n] a[n - L]
    const int64_t lo = std::max(-maxLag, -(na - minOverlap)), hi = std::min(maxLag, nb - minOverlap);
    std::vector<std::pair<int64_t, double>> scores;
    scores.reserve(size_t(std::max<int64_t>(0, hi - lo + 1)));
    for (int64_t L = lo; L <= hi; ++L) {
        const int64_t s = std::max<int64_t>(0, L), e = std::min(nb, na + L);  // b indices of the overlap
        if (e - s < minOverlap) continue;
        const double eb = pb[size_t(e)] - pb[size_t(s)], ea = pa[size_t(e - L)] - pa[size_t(s - L)];
        if (ea <= 1e-12 || eb <= 1e-12) continue;
        const double c = B[size_t(((L % int64_t(n)) + int64_t(n)) % int64_t(n))].real() / double(n);
        const double score = c / std::sqrt(ea * eb);
        scores.emplace_back(L, score);
        if (!r.ok || score > r.score) {
            r.ok = true;
            r.lag = L;
            r.score = score;
        }
    }
    const int64_t guard = 400;  // 0.1 s at the default 4 kHz analysis rate
    for (const auto& [L, sc] : scores)
        if (std::llabs(L - r.lag) > guard) r.runnerUp = std::max(r.runnerUp, sc);
    return r;
}

SyncResult syncByAudio(const std::vector<const Asset*>& assets, const SyncOptions& opt,
                       const std::function<bool(double)>& progress) {
    SyncResult res;
    const size_t n = assets.size();
    res.offsets.assign(n, 0);
    res.confidence.assign(n, 0.0);
    if (n == 0) {
        res.error = "No clips to synchronise";
        return res;
    }
    const int rate = std::max(1000, opt.sampleRate);
    const int64_t maxLag = int64_t(opt.maxLagSeconds * rate);
    const int64_t want = int64_t((opt.maxLagSeconds + opt.windowSeconds) * rate);
    const int64_t minOverlap = int64_t(opt.minOverlapSeconds * rate);
    // Decodes the first `want` samples of an asset at the analysis rate. 0 ok, 1 no audio,
    // 2 cancelled, 3 unreadable.
    auto decode = [&](const Asset* a, std::vector<float>& out, double p0, double p1) {
        if (!a || !a->online || !a->info.hasAudio) return 1;
        AudioDecoder dec;
        if (!dec.open(a->path, rate, 1)) return 3;
        const int64_t total = std::min(want, ticksToSamples(a->info.duration, rate) + 1);
        out.assign(size_t(std::max<int64_t>(0, total)), 0.0f);
        const int64_t chunk = int64_t(rate) * 5;
        for (int64_t pos = 0; pos < total; pos += chunk) {
            dec.read(pos, int(std::min(chunk, total - pos)), out.data() + pos);
            if (progress && !progress(p0 + (p1 - p0) * double(pos) / double(std::max<int64_t>(1, total)))) return 2;
        }
        return 0;
    };
    auto name = [&](size_t i) { return assets[i] ? assets[i]->name : std::string("?"); };
    std::vector<float> ref, other;
    const double share = 1.0 / double(n);
    switch (decode(assets[0], ref, 0.0, share * 0.9)) {
        case 1: res.error = "The first angle (" + name(0) + ") has no audio to synchronise to"; return res;
        case 2: res.cancelled = true; res.error = "Cancelled"; return res;
        case 3: res.error = "Cannot read the audio of " + name(0); return res;
        default: break;
    }
    res.confidence[0] = 1.0;
    // B-037: a cancel at any point (also during the last angle's correlation, or for an
    // angle without audio) cancels the whole sync; nothing is reported as synchronised.
    auto markCancelled = [&] {
        res = SyncResult{};
        res.offsets.assign(n, 0);
        res.confidence.assign(n, 0.0);
        res.cancelled = true;
        res.error = "Cancelled";
    };
    auto cancelled = [&](double p) {
        if (!progress || progress(p)) return false;
        markCancelled();
        return true;
    };
    for (size_t i = 1; i < n; ++i) {
        const double p0 = share * double(i), p1 = p0 + share * 0.9;
        const int rc = decode(assets[i], other, p0, p1);
        if (rc == 2) {
            markCancelled();
            return res;
        }
        if (rc != 0) {
            res.notes.push_back(name(i) + (rc == 1 ? ": no audio, aligned at its start" : ": audio unreadable, aligned at its start"));
            if (cancelled(p1)) return res;
            continue;
        }
        const LagEstimate e = estimateLag(ref, other, maxLag, minOverlap);
        if (!e.ok) {
            res.notes.push_back(name(i) + ": too little common audio, aligned at its start");
            if (cancelled(p1)) return res;
            continue;
        }
        // other[n] ~ ref[n - lag]: a sound at reference time x is heard at this angle's
        // local time x + lag, so this angle's local 0 is at multicam time -lag.
        res.offsets[i] = -samplesToTicks(e.lag, rate);
        res.confidence[i] = e.score;
        if (e.score < 0.2 || e.score - e.runnerUp < 0.05)
            res.notes.push_back(name(i) + ": weak audio match (score " + std::to_string(e.score).substr(0, 4) + "), check the sync");
        if (cancelled(p1)) return res;
    }
    if (cancelled(1.0)) return res;
    res.ok = true;
    return res;
}

SyncResult syncByTimecode(const std::vector<const Asset*>& assets) {
    SyncResult res;
    const size_t n = assets.size();
    res.offsets.assign(n, 0);
    res.confidence.assign(n, 0.0);
    std::vector<Ticks> tc(n, 0);
    std::vector<bool> have(n, false);
    Ticks base = 0;
    bool any = false;
    for (size_t i = 0; i < n; ++i) {
        const Asset* a = assets[i];
        if (!a) continue;
        have[i] = !a->info.timecode.empty() && parseTimecode(a->info.timecode, a->info.frameRate, tc[i]);
        if (have[i] && !any) {
            base = tc[i];
            any = true;
        }
        if (!have[i]) res.notes.push_back(a->name + ": no start timecode, aligned at the first clip's start");
    }
    if (!any) {
        res.error = "None of the clips has a start timecode";
        return res;
    }
    for (size_t i = 0; i < n; ++i)
        if (have[i]) {
            Ticks d = tc[i] - base;
            // B-038: time-of-day timecode wraps at midnight (23:59:50 then 00:00:10). A
            // difference of more than 12 hours is taken across midnight: +-24 h of timecode
            // at this asset's rate (drop-frame labels when its timecode uses them).
            const std::string& s = assets[i]->info.timecode;
            const bool drop = s.find(';') != std::string::npos || s.find('.') != std::string::npos;
            Ticks day = 0, half = 0;
            if (parseTimecode(drop ? "24:00:00;00" : "24:00:00:00", assets[i]->info.frameRate, day) && day > 0) {
                half = day / 2;
                if (d > half || d < -half) {
                    d += d > 0 ? -day : day;
                    res.notes.push_back(assets[i]->name + ": start timecode taken across midnight");
                }
            }
            res.offsets[i] = d;
            res.confidence[i] = 1.0;
        }
    res.ok = true;
    return res;
}

}  // namespace vela
