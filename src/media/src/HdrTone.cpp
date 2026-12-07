#include "HdrTone.h"

#include "Parallel.h"

extern "C" {
#include <libavutil/pixfmt.h>
}

#include <algorithm>
#include <cmath>
#include <vector>

#if defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#define VELA_SIMD_NEON 1
#elif defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define VELA_SIMD_SSE2 1
#endif

namespace vela::detail {

namespace {

constexpr double kRefWhite = 203.0;  // HDR reference (diffuse) white, cd/m² (BT.2408) -> SDR 100 %
constexpr double kHlgPeak = 1000.0;  // nominal HLG display peak (BT.2100)
constexpr int kOutSize = 4096;       // sqrt(linear) [0,1] -> 8-bit table size
constexpr int kGammaSize = 4096;     // HLG OOTF Ys^(gamma-1) table size

// 16-bit code value -> linear light relative to kRefWhite (PQ: display light; HLG: scene light
// in [0,1], the OOTF is applied per pixel because it depends on the pixel's luminance).
std::vector<float> buildInput(HdrTransfer t) {
    std::vector<float> lut(65536);
    for (int i = 0; i < 65536; ++i) {
        const double e = i / 65535.0;
        double v;
        if (t == HdrTransfer::PQ) {
            constexpr double m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
            const double p = std::pow(e, 1.0 / m2);
            v = std::pow(std::max(p - c1, 0.0) / (c2 - c3 * p), 1.0 / m1) * 10000.0 / kRefWhite;
        } else {
            constexpr double a = 0.17883277, b = 0.28466892, c = 0.55991073;
            v = e <= 0.5 ? e * e / 3.0 : (std::exp((e - c) / a) + b) / 12.0;
        }
        lut[size_t(i)] = float(v);
    }
    return lut;
}

const std::vector<float>& inputTable(HdrTransfer t) {
    static const std::vector<float> pq = buildInput(HdrTransfer::PQ);
    static const std::vector<float> hlg = buildInput(HdrTransfer::HLG);
    return t == HdrTransfer::PQ ? pq : hlg;
}

// HLG OOTF factor: (peak / reference white) * Ys^(gamma - 1), gamma 1.2 at 1000 cd/m². Indexed
// by t = Ys^(1/4) (two square roots per pixel) and interpolated: the factor is t^0.8 there, smooth
// enough for dark tones, where indexing by Ys directly would crush them.
const std::vector<float>& hlgGainTable() {
    static const std::vector<float> lut = [] {
        std::vector<float> v(kGammaSize + 2);
        for (int i = 0; i <= kGammaSize + 1; ++i)
            v[size_t(i)] = float(kHlgPeak / kRefWhite * std::pow(std::min(double(i) / kGammaSize, 1.0), 0.8));
        return v;
    }();
    return lut;
}

// Linear SDR display light [0,1] -> code value (inverse BT.1886, gamma 2.4: the same display
// model BT.2408 uses to place SDR content in HDR, so SDR-range content round-trips).
const std::vector<uint8_t>& outputTable() {
    static const std::vector<uint8_t> lut = [] {
        // Indexed by sqrt(light): finer steps in the shadows, where gamma 2.4 is steep.
        std::vector<uint8_t> v(kOutSize + 1);
        for (int i = 0; i <= kOutSize; ++i) {
            const double u = double(i) / kOutSize;
            const double e = std::pow(u * u, 1.0 / 2.4);
            v[size_t(i)] = uint8_t(std::lround(std::clamp(e, 0.0, 1.0) * 255.0));
        }
        return v;
    }();
    return lut;
}

// Möbius tone curve (as FFmpeg's vf_tonemap): identity up to `j`, then scale * (x + a) / (x + b),
// a smooth roll-off that reaches 1 at `peak`. j = 0.7 keeps everything up to 70 % of reference white unchanged.
struct Mobius {
    float j, a, b, scale;
    Mobius(float peak, float jIn = 0.7f) : j(jIn) {
        a = -j * j * (peak - 1.0f) / (j * j - 2.0f * j + peak);
        b = (j * j - 2.0f * j * peak + peak) / std::max(peak - 1.0f, 1e-6f);
        scale = (b * b + 2.0f * b * j + j * j) / (b - a);
    }
};

// Four floats at a time (NEON on Apple Silicon, SSE2 on x86-64, scalar elsewhere). The
// compilers did not vectorise the arithmetic loops below on their own (MSVC: reason 1200), and
// they are most of the cost of an HDR frame.
#if VELA_SIMD_NEON
using F4 = float32x4_t;
inline F4 load4(const float* p) { return vld1q_f32(p); }
inline void store4(float* p, F4 v) { vst1q_f32(p, v); }
inline F4 splat(float v) { return vdupq_n_f32(v); }
inline F4 add(F4 a, F4 b) { return vaddq_f32(a, b); }
inline F4 mul(F4 a, F4 b) { return vmulq_f32(a, b); }
inline F4 divv(F4 a, F4 b) { return vdivq_f32(a, b); }
inline F4 maxv(F4 a, F4 b) { return vmaxq_f32(a, b); }
inline F4 minv(F4 a, F4 b) { return vminq_f32(a, b); }
inline F4 sqrtv(F4 a) { return vsqrtq_f32(a); }
inline F4 selectGreater(F4 a, F4 b, F4 x, F4 y) { return vbslq_f32(vcgtq_f32(a, b), x, y); }  // a > b ? x : y
inline void storeInt(int32_t* p, F4 v) { vst1q_s32(p, vcvtq_s32_f32(v)); }                     // truncates
#elif VELA_SIMD_SSE2
using F4 = __m128;
inline F4 load4(const float* p) { return _mm_loadu_ps(p); }
inline void store4(float* p, F4 v) { _mm_storeu_ps(p, v); }
inline F4 splat(float v) { return _mm_set1_ps(v); }
inline F4 add(F4 a, F4 b) { return _mm_add_ps(a, b); }
inline F4 mul(F4 a, F4 b) { return _mm_mul_ps(a, b); }
inline F4 divv(F4 a, F4 b) { return _mm_div_ps(a, b); }
inline F4 maxv(F4 a, F4 b) { return _mm_max_ps(a, b); }
inline F4 minv(F4 a, F4 b) { return _mm_min_ps(a, b); }
inline F4 sqrtv(F4 a) { return _mm_sqrt_ps(a); }
inline F4 selectGreater(F4 a, F4 b, F4 x, F4 y) {
    const __m128 m = _mm_cmpgt_ps(a, b);
    return _mm_or_ps(_mm_and_ps(m, x), _mm_andnot_ps(m, y));
}
inline void storeInt(int32_t* p, F4 v) { _mm_storeu_si128(reinterpret_cast<__m128i*>(p), _mm_cvttps_epi32(v)); }
#endif

}  // namespace

HdrTransfer hdrTransferOf(int trc) {
    if (trc == AVCOL_TRC_SMPTE2084) return HdrTransfer::PQ;
    if (trc == AVCOL_TRC_ARIB_STD_B67) return HdrTransfer::HLG;
    return HdrTransfer::None;
}

void toneMapToSdr(const uint8_t* const rgb[3], const int strides[3], uint8_t* dst, int dstStride, int w, int h,
                  HdrTransfer transfer, double peakNits) {
    if (transfer == HdrTransfer::None || w <= 0 || h <= 0) return;
    const float* in = inputTable(transfer).data();
    const float* gain = hlgGainTable().data();
    const uint8_t* out = outputTable().data();
    const bool hlg = transfer == HdrTransfer::HLG;
    if (peakNits <= 0) peakNits = kHlgPeak;
    const Mobius curve(float(std::max(peakNits, kRefWhite * 1.5) / kRefWhite));
    // BT.2020 -> BT.709 primaries (linear light), BT.2087.
    constexpr float m[9] = {1.660491f, -0.587641f, -0.072850f, -0.124550f, 1.132900f,
                            -0.008349f, -0.018151f, -0.100579f, 1.118730f};
    // Rows in chunks, structure-of-arrays: table lookups (gathers) in their own loops so that
    // the arithmetic loops are branch-free and vectorised by the compiler (SSE/AVX, NEON).
    parallelFor(h, 16, [&](int y0, int y1) {
        constexpr int kChunk = 256;
        alignas(32) float R[kChunk], G[kChunk], B[kChunk], T[kChunk];
        alignas(32) int32_t IR[kChunk], IG[kChunk], IB[kChunk];
        for (int y = y0; y < y1; ++y) {
            const auto* sr = reinterpret_cast<const uint16_t*>(rgb[0] + size_t(y) * size_t(strides[0]));
            const auto* sg = reinterpret_cast<const uint16_t*>(rgb[1] + size_t(y) * size_t(strides[1]));
            const auto* sb = reinterpret_cast<const uint16_t*>(rgb[2] + size_t(y) * size_t(strides[2]));
            uint8_t* drow = dst + size_t(y) * size_t(dstStride);
            for (int x0 = 0; x0 < w; x0 += kChunk) {
                const int n = std::min(kChunk, w - x0);
                for (int i = 0; i < n; ++i) {
                    R[i] = in[sr[x0 + i]];
                    G[i] = in[sg[x0 + i]];
                    B[i] = in[sb[x0 + i]];
                }
                const int n4 = (n + 3) & ~3;  // SIMD runs over whole groups of 4 (padding is zero)
                for (int i = n; i < n4; ++i) R[i] = G[i] = B[i] = 0.0f;
                if (hlg) {
#if VELA_SIMD_NEON || VELA_SIMD_SSE2
                    for (int i = 0; i < n4; i += 4) {
                        F4 ys = add(add(mul(splat(0.2627f), load4(R + i)), mul(splat(0.6780f), load4(G + i))),
                                    mul(splat(0.0593f), load4(B + i)));
                        ys = minv(maxv(ys, splat(0.0f)), splat(1.0f));
                        store4(T + i, mul(sqrtv(sqrtv(ys)), splat(float(kGammaSize))));
                    }
#else
                    for (int i = 0; i < n; ++i) {
                        const float ys = std::min(std::max(0.2627f * R[i] + 0.6780f * G[i] + 0.0593f * B[i], 0.0f), 1.0f);
                        T[i] = std::sqrt(std::sqrt(ys)) * float(kGammaSize);
                    }
#endif
                    for (int i = 0; i < n; ++i) {
                        const int k = int(T[i]);
                        const float g = gain[k] + (gain[k + 1] - gain[k]) * (T[i] - float(k));
                        R[i] *= g;
                        G[i] *= g;
                        B[i] *= g;
                    }
                }
#if VELA_SIMD_NEON || VELA_SIMD_SSE2
                const F4 zero = splat(0.0f), one = splat(1.0f), outScale = splat(float(kOutSize)), half = splat(0.5f);
                const F4 cj = splat(curve.j), ca = splat(curve.a), cb = splat(curve.b), cs = splat(curve.scale), tiny = splat(1e-6f);
                for (int i = 0; i < n4; i += 4) {
                    const F4 r = load4(R + i), g = load4(G + i), b = load4(B + i);
                    const F4 r7 = maxv(zero, add(add(mul(splat(m[0]), r), mul(splat(m[1]), g)), mul(splat(m[2]), b)));
                    const F4 g7 = maxv(zero, add(add(mul(splat(m[3]), r), mul(splat(m[4]), g)), mul(splat(m[5]), b)));
                    const F4 b7 = maxv(zero, add(add(mul(splat(m[6]), r), mul(splat(m[7]), g)), mul(splat(m[8]), b)));
                    const F4 sig = maxv(r7, maxv(g7, b7));
                    const F4 mapped = divv(mul(cs, add(sig, ca)), add(sig, cb));
                    const F4 s2 = selectGreater(sig, cj, divv(mapped, maxv(sig, tiny)), one);
                    storeInt(IR + i, add(mul(sqrtv(minv(mul(r7, s2), one)), outScale), half));
                    storeInt(IG + i, add(mul(sqrtv(minv(mul(g7, s2), one)), outScale), half));
                    storeInt(IB + i, add(mul(sqrtv(minv(mul(b7, s2), one)), outScale), half));
                }
#else
                for (int i = 0; i < n; ++i) {
                    const float r = R[i], g = G[i], b = B[i];
                    const float r7 = std::max(0.0f, m[0] * r + m[1] * g + m[2] * b);
                    const float g7 = std::max(0.0f, m[3] * r + m[4] * g + m[5] * b);
                    const float b7 = std::max(0.0f, m[6] * r + m[7] * g + m[8] * b);
                    const float sig = std::max(r7, std::max(g7, b7));
                    const float mapped = curve.scale * (sig + curve.a) / (sig + curve.b);
                    const float s2 = sig > curve.j ? mapped / std::max(sig, 1e-6f) : 1.0f;
                    IR[i] = int(std::sqrt(std::min(r7 * s2, 1.0f)) * float(kOutSize) + 0.5f);
                    IG[i] = int(std::sqrt(std::min(g7 * s2, 1.0f)) * float(kOutSize) + 0.5f);
                    IB[i] = int(std::sqrt(std::min(b7 * s2, 1.0f)) * float(kOutSize) + 0.5f);
                }
#endif
                uint8_t* d = drow + size_t(x0) * 4;
                for (int i = 0; i < n; ++i, d += 4) {
                    d[0] = out[IR[i]];
                    d[1] = out[IG[i]];
                    d[2] = out[IB[i]];
                    d[3] = 255;
                }
            }
        }
    });
}

}  // namespace vela::detail
