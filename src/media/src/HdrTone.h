// Internal (vela_media only): HDR (PQ / HLG, BT.2020) to SDR (BT.709) conversion.
//
// Timelines are SDR BT.709. HDR sources (iPhone and most phone/mirrorless "HDR" video is
// HLG; streaming masters are PQ) decoded with only a matrix conversion look flat, grey and
// desaturated, so decoded HDR frames are tone mapped here instead:
//   non-linear BT.2020 R'G'B' -> display light (HLG: inverse OETF + luminance-based OOTF for a
//   1000 cd/m² display, BT.2100; PQ: EOTF) -> BT.2020 to BT.709 primaries -> reference white
//   (203 cd/m², BT.2408) to SDR 100 % with a hue-preserving highlight roll-off on max(R,G,B)
//   (Möbius curve) -> inverse BT.1886 (gamma 2.4).
// SDR-range content (below 70 % of reference white) round-trips exactly through an
// SDR -> HDR conversion done the BT.2408 way (tested in test_media.cpp).
#pragma once

#include <cstdint>

namespace vela::detail {

enum class HdrTransfer { None, PQ, HLG };

// The HDR transfer of an AVColorTransferCharacteristic value, or None.
HdrTransfer hdrTransferOf(int avColorTrc);

// Converts `w`×`h` pixels of full-range non-linear BT.2020 R'G'B' (16-bit planes, native
// endian; `rgb` = R, G, B plane pointers, `strides` in bytes) into opaque SDR BT.709 RGBA8
// (`dstStride` bytes per row). Planar input because swscale converts to GBRP16 about 2.5x
// faster than to packed RGBA64. `peakNits` is the brightest level to preserve
// (mastering/content peak; <= 0 uses 1000). Rows are processed in parallel; the result never
// depends on the thread count.
void toneMapToSdr(const uint8_t* const rgb[3], const int strides[3], uint8_t* dst, int dstStride, int w, int h,
                  HdrTransfer transfer, double peakNits);

}  // namespace vela::detail
