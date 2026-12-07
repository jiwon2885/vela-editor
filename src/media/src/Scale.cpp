#include "Scale.h"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cstdlib>
#include <string>
#include <thread>

namespace vela::detail {

int defaultConversionThreads() {
    static const int n = [] {
        if (const char* env = std::getenv("VELA_SWS_THREADS")) {
            const int v = std::atoi(env);
            if (v >= 1) return std::min(v, 64);
        }
        return int(std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
    }();
    return n;
}

Scaler::~Scaler() { sws_freeContext(sws_); }

SwsContext* Scaler::prepare(int srcW, int srcH, int srcFormat, int dstW, int dstH, int dstFormat, int flags,
                            int threads) {
    const int key[8] = {srcW, srcH, srcFormat, dstW, dstH, dstFormat, flags, threads};
    if (sws_ && std::equal(std::begin(key), std::end(key), std::begin(key_))) return sws_;
    sws_freeContext(sws_);
    sws_ = sws_alloc_context();
    if (!sws_) return nullptr;
    bool ok = av_opt_set_int(sws_, "srcw", srcW, 0) >= 0 && av_opt_set_int(sws_, "srch", srcH, 0) >= 0 &&
              av_opt_set_pixel_fmt(sws_, "src_format", AVPixelFormat(srcFormat), 0) >= 0 &&
              av_opt_set_int(sws_, "dstw", dstW, 0) >= 0 && av_opt_set_int(sws_, "dsth", dstH, 0) >= 0 &&
              av_opt_set_pixel_fmt(sws_, "dst_format", AVPixelFormat(dstFormat), 0) >= 0 &&
              av_opt_set_int(sws_, "sws_flags", flags, 0) >= 0 && av_opt_set_int(sws_, "threads", threads, 0) >= 0;
    if (!ok || sws_init_context(sws_, nullptr, nullptr) < 0) {
        sws_freeContext(sws_);
        sws_ = nullptr;
        return nullptr;
    }
    std::copy(std::begin(key), std::end(key), std::begin(key_));
    return sws_;
}

bool Scaler::run(const AVFrame* src, AVFrame* dst) { return sws_ && sws_scale_frame(sws_, dst, src) >= 0; }

namespace {
void noFree(void*, uint8_t*) {}
}  // namespace

AVFrame* frameView(int width, int height, int format, uint8_t* const data[4], const int linesize[4]) {
    AVFrame* f = av_frame_alloc();
    if (!f) return nullptr;
    f->width = width;
    f->height = height;
    f->format = format;
    for (int i = 0; i < 4; ++i) {
        f->data[i] = data[i];
        f->linesize[i] = linesize[i];
    }
    // One no-op buffer marks the frame as reference counted (av_frame_ref then shares the
    // data pointers instead of allocating and copying).
    f->buf[0] = av_buffer_create(data[0], size_t(std::max(1, linesize[0])) * size_t(std::max(1, height)), noFree,
                                 nullptr, 0);
    if (!f->buf[0]) av_frame_free(&f);
    return f;
}

}  // namespace vela::detail
