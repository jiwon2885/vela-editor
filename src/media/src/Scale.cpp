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

Scaler::~Scaler() {
    for (auto& e : entries_) sws_freeContext(e.sws);
}

SwsContext* Scaler::prepare(int srcW, int srcH, int srcFormat, int dstW, int dstH, int dstFormat, int flags,
                            int threads) {
    const int key[7] = {srcW, srcH, srcFormat, dstW, dstH, dstFormat, flags};
    ++clock_;
    for (auto& e : entries_)
        if (e.sws && std::equal(std::begin(key), std::end(key), std::begin(e.key))) {
            e.lastUse = clock_;
            return current_ = e.sws;
        }
    // New parameters. Single-threaded when the output is small or when contexts are being
    // created back to back (size animation): creating a threaded context spawns a thread
    // pool and redoes filter setup per thread, which costs more than it saves there.
    const bool churn = lastCreate_ != 0 && clock_ - lastCreate_ < 8;
    const bool small = int64_t(dstW) * dstH < 500'000;
    const int useThreads = (churn || small) ? 1 : std::max(1, threads);
    lastCreate_ = clock_;
    Entry* slot = &entries_[0];
    for (auto& e : entries_)
        if (!e.sws || e.lastUse < slot->lastUse) slot = &e;
    sws_freeContext(slot->sws);
    slot->sws = sws_alloc_context();
    current_ = nullptr;
    if (!slot->sws) return nullptr;
    bool ok = av_opt_set_int(slot->sws, "srcw", srcW, 0) >= 0 && av_opt_set_int(slot->sws, "srch", srcH, 0) >= 0 &&
              av_opt_set_pixel_fmt(slot->sws, "src_format", AVPixelFormat(srcFormat), 0) >= 0 &&
              av_opt_set_int(slot->sws, "dstw", dstW, 0) >= 0 && av_opt_set_int(slot->sws, "dsth", dstH, 0) >= 0 &&
              av_opt_set_pixel_fmt(slot->sws, "dst_format", AVPixelFormat(dstFormat), 0) >= 0 &&
              av_opt_set_int(slot->sws, "sws_flags", flags, 0) >= 0 &&
              av_opt_set_int(slot->sws, "threads", useThreads, 0) >= 0;
    if (!ok || sws_init_context(slot->sws, nullptr, nullptr) < 0) {
        sws_freeContext(slot->sws);
        slot->sws = nullptr;
        return nullptr;
    }
    std::copy(std::begin(key), std::end(key), std::begin(slot->key));
    slot->lastUse = clock_;
    return current_ = slot->sws;
}

bool Scaler::run(const AVFrame* src, AVFrame* dst) { return current_ && sws_scale_frame(current_, dst, src) >= 0; }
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
