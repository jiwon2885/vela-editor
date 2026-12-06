#include "vela/core/Time.h"

#include <cstdio>
#include <cstdlib>

#if defined(_MSC_VER) && defined(_M_X64)
#include <intrin.h>
#define VELA_MSVC_X64 1
#endif

namespace vela {
namespace {

struct U128 {
    uint64_t hi = 0, lo = 0;
};

U128 mul64(uint64_t a, uint64_t b) {
#if defined(__SIZEOF_INT128__)
    unsigned __int128 p = (unsigned __int128)a * b;
    return {uint64_t(p >> 64), uint64_t(p)};
#elif defined(VELA_MSVC_X64)
    U128 r;
    r.lo = _umul128(a, b, &r.hi);
    return r;
#else
    uint64_t aL = a & 0xffffffffu, aH = a >> 32, bL = b & 0xffffffffu, bH = b >> 32;
    uint64_t ll = aL * bL, lh = aL * bH, hl = aH * bL, hh = aH * bH;
    uint64_t mid = (ll >> 32) + (lh & 0xffffffffu) + (hl & 0xffffffffu);
    U128 r;
    r.lo = (ll & 0xffffffffu) | (mid << 32);
    r.hi = hh + (lh >> 32) + (hl >> 32) + (mid >> 32);
    return r;
#endif
}

// Divide 128-bit n by 64-bit d. Throws if the quotient does not fit in 64 bits.
uint64_t div128(U128 n, uint64_t d, uint64_t& rem) {
    if (d == 0) throw std::domain_error("mulDiv: division by zero");
    if (n.hi >= d) throw std::overflow_error("mulDiv: result overflows int64");
#if defined(__SIZEOF_INT128__)
    unsigned __int128 v = ((unsigned __int128)n.hi << 64) | n.lo;
    rem = uint64_t(v % d);
    return uint64_t(v / d);
#elif defined(VELA_MSVC_X64) && _MSC_VER >= 1920
    return _udiv128(n.hi, n.lo, d, &rem);
#else
    uint64_t q = 0, r = n.hi;
    for (int i = 63; i >= 0; --i) {
        bool carry = (r >> 63) != 0;
        r = (r << 1) | ((n.lo >> i) & 1u);
        if (carry || r >= d) {
            r -= d;
            q |= (uint64_t(1) << i);
        }
    }
    rem = r;
    return q;
#endif
}

uint64_t uabs(int64_t v) { return v < 0 ? uint64_t(0) - uint64_t(v) : uint64_t(v); }

int64_t finish(uint64_t q, bool negative) {
    if (!negative) {
        if (q > uint64_t(INT64_MAX)) throw std::overflow_error("mulDiv: result overflows int64");
        return int64_t(q);
    }
    if (q > uint64_t(INT64_MAX) + 1u) throw std::overflow_error("mulDiv: result overflows int64");
    return int64_t(uint64_t(0) - q);
}

}  // namespace

int64_t mulDivRound(int64_t a, int64_t b, int64_t c) {
    bool negative = ((a < 0) != (b < 0)) != (c < 0);
    if (a == 0 || b == 0) return 0;
    uint64_t ua = uabs(a), ub = uabs(b), uc = uabs(c);
    uint64_t rem = 0;
    uint64_t q = div128(mul64(ua, ub), uc, rem);
    // round half away from zero (compare 2*rem >= uc without overflow)
    if (rem >= uc - rem) ++q;
    return finish(q, negative);
}

int64_t mulDivFloor(int64_t a, int64_t b, int64_t c) {
    bool negative = ((a < 0) != (b < 0)) != (c < 0);
    if (a == 0 || b == 0) return 0;
    uint64_t ua = uabs(a), ub = uabs(b), uc = uabs(c);
    uint64_t rem = 0;
    uint64_t q = div128(mul64(ua, ub), uc, rem);
    if (negative && rem != 0) ++q;  // floor toward -inf
    return finish(q, negative);
}

bool FrameRate::isExact() const {
    if (!valid()) return false;
    // ticks per frame = kTicksPerSecond * den / num must be integral
    uint64_t rem = 0;
    div128(mul64(uint64_t(kTicksPerSecond), uint64_t(den)), uint64_t(num), rem);
    return rem == 0;
}

std::string FrameRate::toString() const {
    char buf[64];
    if (den == 1)
        std::snprintf(buf, sizeof buf, "%lld", (long long)num);
    else
        std::snprintf(buf, sizeof buf, "%.3f", toDouble());
    return buf;
}

std::string formatTimecode(Ticks t, const FrameRate& rate) {
    bool neg = t < 0;
    int64_t frame = rate.ticksToFrame(neg ? -t : t);
    // Non-drop timecode uses the nominal integer rate (e.g. 30 for 29.97).
    int64_t nominal = (rate.num + rate.den - 1) / rate.den;
    if (nominal <= 0) nominal = 1;
    int64_t ff = frame % nominal;
    int64_t totalSec = frame / nominal;
    int64_t ss = totalSec % 60, mm = (totalSec / 60) % 60, hh = totalSec / 3600;
    char buf[48];
    std::snprintf(buf, sizeof buf, "%s%02lld:%02lld:%02lld:%02lld", neg ? "-" : "", (long long)hh, (long long)mm,
                  (long long)ss, (long long)ff);
    return buf;
}

std::string ticksToRationalSeconds(Ticks t) {
    Rational r = Rational(t, kTicksPerSecond).reduced();
    if (r.den == 1) return std::to_string(r.num) + "s";
    return std::to_string(r.num) + "/" + std::to_string(r.den) + "s";
}

}  // namespace vela
