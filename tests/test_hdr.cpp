// HDR (HLG / PQ) to SDR tone mapping (src/media/src/HdrTone.h).
//
// The inputs are built from SDR colours the way BT.2408 places SDR in HDR (gamma 2.4 display
// light, SDR 100 % = 203 cd/m², BT.2020 primaries; HLG with the luminance-based inverse OOTF of
// BT.2100), so colours below the roll-off knee must come back unchanged.
#include "HdrTone.h"

extern "C" {
#include <libavutil/pixfmt.h>
}

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

using vela::detail::HdrTransfer;

namespace {

std::array<double, 3> toBt2020Nits(const std::array<int, 3>& sdr) {
    constexpr double m[9] = {0.627403896, 0.329283039, 0.043313065, 0.069097289, 0.919540395,
                             0.011362316, 0.016391439, 0.088013308, 0.895595253};  // BT.709 -> BT.2020
    double l[3];
    for (int i = 0; i < 3; ++i) l[i] = std::pow(sdr[size_t(i)] / 255.0, 2.4);
    std::array<double, 3> out{};
    for (int i = 0; i < 3; ++i) out[size_t(i)] = (m[i * 3] * l[0] + m[i * 3 + 1] * l[1] + m[i * 3 + 2] * l[2]) * 203.0;
    return out;
}

std::array<uint16_t, 4> encode(const std::array<int, 3>& sdr, HdrTransfer t) {
    const auto n = toBt2020Nits(sdr);
    std::array<uint16_t, 4> px{0, 0, 0, 65535};
    if (t == HdrTransfer::HLG) {
        const double yd = std::max(0.2627 * n[0] + 0.6780 * n[1] + 0.0593 * n[2], 1e-12);
        const double k = std::pow(yd / 1000.0, (1.0 - 1.2) / 1.2) / 1000.0;
        for (int i = 0; i < 3; ++i) {
            const double e = std::clamp(n[size_t(i)] * k, 0.0, 1.0);
            constexpr double a = 0.17883277, b = 0.28466892, c = 0.55991073;
            const double v = e <= 1.0 / 12 ? std::sqrt(3 * e) : a * std::log(12 * e - b) + c;
            px[size_t(i)] = uint16_t(std::lround(v * 65535));
        }
    } else {
        constexpr double m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
        for (int i = 0; i < 3; ++i) {
            const double y = std::pow(n[size_t(i)] / 10000.0, m1);
            px[size_t(i)] = uint16_t(std::lround(std::pow((c1 + c2 * y) / (1 + c3 * y), m2) * 65535));
        }
    }
    return px;
}

std::vector<std::array<int, 3>> sdrSamples(int maxValue) {
    std::vector<std::array<int, 3>> s;
    for (int r = 0; r <= maxValue; r += 15)
        for (int g = 0; g <= maxValue; g += 15)
            for (int b = 0; b <= maxValue; b += 15) s.push_back({r, g, b});
    return s;
}

// One row of 16-bit R, G, B planes through the tone mapper.
std::vector<uint8_t> runRow(const std::vector<std::array<uint16_t, 4>>& px, HdrTransfer t, double peak) {
    const int w = int(px.size());
    std::vector<uint16_t> planes[3];
    for (const auto& p : px)
        for (int c = 0; c < 3; ++c) planes[c].push_back(p[size_t(c)]);
    const uint8_t* rgb[3];
    for (int c = 0; c < 3; ++c) rgb[c] = reinterpret_cast<const uint8_t*>(planes[c].data());
    const int strides[3] = {w * 2, w * 2, w * 2};
    std::vector<uint8_t> dst(size_t(w) * 4);
    vela::detail::toneMapToSdr(rgb, strides, dst.data(), w * 4, w, 1, t, peak);
    return dst;
}

std::vector<std::array<int, 4>> toneMap(const std::vector<std::array<int, 3>>& colours, HdrTransfer t, double peak = 1000) {
    std::vector<std::array<uint16_t, 4>> src;
    for (const auto& c : colours) src.push_back(encode(c, t));
    const int w = int(colours.size());
    const std::vector<uint8_t> dst = runRow(src, t, peak);
    std::vector<std::array<int, 4>> out;
    for (int i = 0; i < w; ++i) out.push_back({dst[size_t(i) * 4], dst[size_t(i) * 4 + 1], dst[size_t(i) * 4 + 2], dst[size_t(i) * 4 + 3]});
    return out;
}

}  // namespace

TEST_CASE("HDR transfers are recognised from the stream tags") {
    CHECK(vela::detail::hdrTransferOf(AVCOL_TRC_ARIB_STD_B67) == HdrTransfer::HLG);
    CHECK(vela::detail::hdrTransferOf(AVCOL_TRC_SMPTE2084) == HdrTransfer::PQ);
    CHECK(vela::detail::hdrTransferOf(AVCOL_TRC_BT709) == HdrTransfer::None);
    CHECK(vela::detail::hdrTransferOf(AVCOL_TRC_UNSPECIFIED) == HdrTransfer::None);
}

TEST_CASE("HLG and PQ content in the SDR range round-trips to the original colours") {
    // Below the knee (70 % of reference white in linear light, about code 220) nothing is compressed.
    const auto colours = sdrSamples(210);
    for (HdrTransfer t : {HdrTransfer::HLG, HdrTransfer::PQ}) {
        const auto out = toneMap(colours, t);
        // Near black, gamma 2.4 turns the rounding of the 16-bit intermediate (far finer than
        // 10-bit footage) into a few code values; everywhere else the colours are exact.
        int worst = 0, worstShadow = 0;
        for (size_t i = 0; i < colours.size(); ++i) {
            for (int c = 0; c < 3; ++c) {
                const int d = std::abs(out[i][size_t(c)] - colours[i][size_t(c)]);
                (colours[i][size_t(c)] < 32 ? worstShadow : worst) = std::max(colours[i][size_t(c)] < 32 ? worstShadow : worst, d);
            }
            CHECK(out[i][3] == 255);
        }
        INFO("transfer " << int(t));
        CHECK(worst <= 2);
        CHECK(worstShadow <= 6);
    }
}

TEST_CASE("tone mapping keeps primaries pure and greys neutral") {
    const std::vector<std::array<int, 3>> colours = {{200, 0, 0}, {0, 200, 0}, {0, 0, 200}, {255, 0, 0}, {0, 255, 0},
                                                     {128, 128, 128}, {255, 255, 255}};
    for (HdrTransfer t : {HdrTransfer::HLG, HdrTransfer::PQ}) {
        const auto out = toneMap(colours, t);
        for (size_t i = 0; i < 5; ++i)
            for (int c = 0; c < 3; ++c)
                if (colours[i][size_t(c)] == 0) CHECK(out[i][size_t(c)] <= 4);  // shadow rounding, see above
        for (size_t i = 5; i < colours.size(); ++i) {
            CHECK(std::abs(out[i][0] - out[i][1]) <= 1);
            CHECK(std::abs(out[i][1] - out[i][2]) <= 1);
        }
    }
}

TEST_CASE("highlights roll off smoothly up to the peak") {
    // Grey ramp from reference white (203 cd/m²) to the HLG peak: monotonic, ends at 255.
    std::vector<std::array<uint16_t, 4>> src;
    const int n = 64;
    for (int i = 0; i < n; ++i) {
        const double e = 0.75 + 0.25 * i / (n - 1);  // HLG 75 % (reference white) .. 100 %
        const auto v = uint16_t(std::lround(e * 65535));
        src.push_back({v, v, v, 65535});
    }
    const std::vector<uint8_t> dst = runRow(src, HdrTransfer::HLG, 1000);
    for (int i = 1; i < n; ++i) CHECK(dst[size_t(i) * 4] >= dst[size_t(i - 1) * 4]);
    CHECK(dst[0] >= 225);   // reference white stays bright (not grey)
    CHECK(dst[0] <= 245);   // with headroom for highlights
    CHECK(dst[size_t(n - 1) * 4] == 255);
}

