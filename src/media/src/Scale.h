// Internal (vela_media only): multi-threaded swscale conversions.
//
// The context is initialised explicitly (the "legacy" swscale setup, same filters and
// colour handling as sws_getCachedContext) with a thread count, and run through
// sws_scale_frame(), which slices the output over those threads. Each output line is
// computed exactly as in a single-threaded conversion, so results are bit-identical
// (tested in test_media.cpp).
#pragma once

#include <cstdint>

struct AVFrame;
struct SwsContext;

namespace vela::detail {

// Threads for one conversion: min(hardware threads, 8); VELA_SWS_THREADS overrides (1 =
// single-threaded, for comparisons).
int defaultConversionThreads();

class Scaler {
public:
    Scaler() = default;
    ~Scaler();
    Scaler(const Scaler&) = delete;
    Scaler& operator=(const Scaler&) = delete;

    // (Re)creates the context when any parameter changed. Null on failure.
    SwsContext* prepare(int srcW, int srcH, int srcFormat, int dstW, int dstH, int dstFormat, int flags, int threads);
    // Converts `src` (reference-counted frame) into `dst` (reference-counted frame with
    // buffers). Returns false on error.
    bool run(const AVFrame* src, AVFrame* dst);
    SwsContext* context() const { return sws_; }

private:
    SwsContext* sws_ = nullptr;
    int key_[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
};

// A reference-counted AVFrame that only views caller memory (nothing is freed or copied;
// swscale's frame API takes references to its inputs and would copy a plain frame).
// Free with av_frame_free; the memory must outlive the frame.
AVFrame* frameView(int width, int height, int format, uint8_t* const data[4], const int linesize[4]);

}  // namespace vela::detail
