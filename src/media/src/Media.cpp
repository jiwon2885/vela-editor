#include "vela/media/Media.h"

#include "HdrTone.h"
#include "ImagePool.h"
#include "Scale.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>

namespace vela {

namespace {

constexpr Ticks kSeekAheadThreshold = 3 * kTicksPerSecond;

using ProfClock = std::chrono::steady_clock;
double msSince(ProfClock::time_point t0) {
    return std::chrono::duration<double, std::milli>(ProfClock::now() - t0).count();
}

std::string avErr(int code) {
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, buf, sizeof buf);
    return buf;
}

bool isAttachedPic(const AVStream* st) { return (st->disposition & AV_DISPOSITION_ATTACHED_PIC) != 0; }

int findStream(AVFormatContext* fmt, AVMediaType type) {
    int idx = av_find_best_stream(fmt, type, -1, -1, nullptr, 0);
    if (idx >= 0 && type == AVMEDIA_TYPE_VIDEO && isAttachedPic(fmt->streams[idx])) {
        idx = -1;
        for (unsigned i = 0; i < fmt->nb_streams; ++i) {
            auto* st = fmt->streams[i];
            if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !isAttachedPic(st)) {
                idx = int(i);
                break;
            }
        }
    }
    return idx;
}

bool isStillFormat(const AVFormatContext* fmt) {
    std::string n = fmt->iformat ? fmt->iformat->name : "";
    return n.find("image2") != std::string::npos || (n.size() > 5 && n.ends_with("_pipe"));
}

// Snap measured rates (e.g. 2997/100) to the exact standard rate (30000/1001).
FrameRate snapFrameRate(AVRational r) {
    if (r.num <= 0 || r.den <= 0) return FrameRate(30, 1);
    static const Rational standard[] = {{24000, 1001}, {24, 1},   {25, 1},          {30000, 1001}, {30, 1},
                                        {48000, 1001}, {48, 1},   {50, 1},          {60000, 1001}, {60, 1},
                                        {120000, 1001}, {120, 1}, {15, 1},          {12, 1},       {100, 1},
                                        {90, 1},       {240, 1},  {10, 1}};
    // Nearest standard rate within 0.03% (30 vs 29.97 differ by 0.1%, so they never collide).
    double v = double(r.num) / double(r.den);
    const Rational* best = nullptr;
    double bestErr = 0.0003;
    for (const auto& s : standard) {
        double err = std::abs(v - s.toDouble()) / s.toDouble();
        if (err < bestErr) {
            bestErr = err;
            best = &s;
        }
    }
    return best ? FrameRate(*best) : FrameRate(Rational(r.num, r.den).reduced());
}

struct FormatHolder {
    AVFormatContext* fmt = nullptr;
    ~FormatHolder() {
        if (fmt) avformat_close_input(&fmt);
    }
};

int threadCount() {
    unsigned n = std::thread::hardware_concurrency();
    return int(std::clamp(n, 1u, 8u));  // bounded: several decoders may run at once
}

// ---- Hardware decoding ------------------------------------------------------------
// One shared device per process (D3D11VA on Windows, VideoToolbox on macOS). FFmpeg
// serialises access to the device internally. Disabled with VELA_HWDEC=0.
AVHWDeviceType platformHwType() {
#if defined(_WIN32)
    return AV_HWDEVICE_TYPE_D3D11VA;
#elif defined(__APPLE__)
    return AV_HWDEVICE_TYPE_VIDEOTOOLBOX;
#else
    return AV_HWDEVICE_TYPE_NONE;
#endif
}

AVBufferRef* sharedHwDevice() {
    static std::mutex m;
    static AVBufferRef* device = nullptr;
    static bool tried = false;
    std::lock_guard l(m);
    if (!tried) {
        tried = true;
        const char* env = std::getenv("VELA_HWDEC");
        if (!(env && std::string(env) == "0") && platformHwType() != AV_HWDEVICE_TYPE_NONE)
            if (av_hwdevice_ctx_create(&device, platformHwType(), nullptr, nullptr, 0) < 0) device = nullptr;
    }
    return device;
}

// Hardware pixel format this codec produces with the platform device, or NONE.
AVPixelFormat hwFormatFor(const AVCodec* codec) {
    for (int i = 0;; ++i) {
        const AVCodecHWConfig* cfg = avcodec_get_hw_config(codec, i);
        if (!cfg) return AV_PIX_FMT_NONE;
        if ((cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) && cfg->device_type == platformHwType())
            return cfg->pix_fmt;
    }
}

AVPixelFormat pickFormat(AVCodecContext* ctx, const AVPixelFormat* fmts) {
    const auto wanted = AVPixelFormat(reinterpret_cast<intptr_t>(ctx->opaque));
    for (const AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; ++p)
        if (*p == wanted) return *p;
    // Stream not supported by the hardware (profile, size, ...): decode in software.
    for (const AVPixelFormat* p = fmts; *p != AV_PIX_FMT_NONE; ++p) {
        const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(*p);
        if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *p;
    }
    return fmts[0];
}

AVCodecContext* openDecoder(AVFormatContext* fmt, int stream, std::string* error, bool hardware = false,
                            bool* usingHw = nullptr, int threads = 0) {
    if (usingHw) *usingHw = false;
    AVStream* st = fmt->streams[stream];
    const AVCodec* codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec) {
        if (error) *error = std::string("No decoder for codec ") + avcodec_get_name(st->codecpar->codec_id);
        return nullptr;
    }
    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (!ctx) return nullptr;
    if (avcodec_parameters_to_context(ctx, st->codecpar) < 0) {
        avcodec_free_context(&ctx);
        return nullptr;
    }
    if (hardware && st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
        AVPixelFormat hwFmt = hwFormatFor(codec);
        AVBufferRef* dev = hwFmt != AV_PIX_FMT_NONE ? sharedHwDevice() : nullptr;
        if (dev) {
            ctx->hw_device_ctx = av_buffer_ref(dev);
            // The decoder keeps up to two decoded surfaces (current + look-ahead) until they are
            // downloaded on demand (VideoDecoder::convert): reserve them in the surface pool.
            ctx->extra_hw_frames = 2;
            ctx->opaque = reinterpret_cast<void*>(intptr_t(hwFmt));
            ctx->get_format = pickFormat;
            if (usingHw) *usingHw = true;
        }
    }
    ctx->pkt_timebase = st->time_base;
    ctx->thread_count = threads > 0 ? std::min(threads, threadCount()) : threadCount();
    ctx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    int rc = avcodec_open2(ctx, codec, nullptr);
    if (rc < 0) {
        if (error) *error = "Cannot open decoder: " + avErr(rc);
        avcodec_free_context(&ctx);
        return nullptr;
    }
    return ctx;
}

// Shared receive/send loop. Returns 0 with a frame, AVERROR_EOF at end, other <0 on error.
int receiveFrame(AVFormatContext* fmt, AVCodecContext* dec, AVPacket* pkt, int stream, AVFrame* out, bool& eof) {
    while (true) {
        int rc = avcodec_receive_frame(dec, out);
        if (rc == 0) return 0;
        if (rc == AVERROR_EOF) {
            eof = true;
            return AVERROR_EOF;
        }
        if (rc != AVERROR(EAGAIN)) return rc;
        rc = av_read_frame(fmt, pkt);
        if (rc < 0) {
            avcodec_send_packet(dec, nullptr);  // drain
            continue;
        }
        if (pkt->stream_index == stream) {
            int s = avcodec_send_packet(dec, pkt);
            av_packet_unref(pkt);
            if (s < 0 && s != AVERROR(EAGAIN) && s != AVERROR_INVALIDDATA) return s;
        } else {
            av_packet_unref(pkt);
        }
    }
}

int openInput(const std::string& path, AVFormatContext** fmt, std::string* error) {
    int rc = avformat_open_input(fmt, path.c_str(), nullptr, nullptr);
    if (rc < 0) {
        if (error) *error = "Cannot open file: " + avErr(rc);
        return rc;
    }
    rc = avformat_find_stream_info(*fmt, nullptr);
    if (rc < 0) {
        if (error) *error = "Cannot read stream info: " + avErr(rc);
        avformat_close_input(fmt);
        return rc;
    }
    return 0;
}

}  // namespace

void initMediaLibrary() {
    static std::once_flag once;
    std::call_once(once, [] { av_log_set_level(AV_LOG_ERROR); });
}

std::string ffmpegVersionString() {
    return std::string("libavcodec ") + AV_STRINGIFY(LIBAVCODEC_VERSION) + ", libavformat " +
           AV_STRINGIFY(LIBAVFORMAT_VERSION) + " (" + avutil_license() + ")";
}

Ticks mediaTimeOrigin(AVFormatContext* fmt) {
    int v = findStream(fmt, AVMEDIA_TYPE_VIDEO);
    int a = findStream(fmt, AVMEDIA_TYPE_AUDIO);
    int ref = v >= 0 ? v : a;
    if (ref < 0) return 0;
    AVStream* st = fmt->streams[ref];
    if (st->start_time == AV_NOPTS_VALUE) return 0;
    return timebaseToTicks(st->start_time, st->time_base.num, st->time_base.den);
}

ProbeResult probeMedia(const std::string& path) {
    initMediaLibrary();
    ProbeResult r;
    FormatHolder h;
    if (openInput(path, &h.fmt, &r.error) < 0) return r;
    AVFormatContext* fmt = h.fmt;
    MediaInfo& m = r.info;
    m.container = fmt->iformat ? fmt->iformat->name : "";
    if (fmt->pb) m.fileSize = avio_size(fmt->pb);
    Ticks origin = mediaTimeOrigin(fmt);

    int v = findStream(fmt, AVMEDIA_TYPE_VIDEO);
    int a = findStream(fmt, AVMEDIA_TYPE_AUDIO);
    if (v < 0 && a < 0) {
        r.error = "No video or audio streams";
        return r;
    }
    Ticks dur = 0;
    if (v >= 0) {
        AVStream* st = fmt->streams[v];
        auto* par = st->codecpar;
        m.hasVideo = true;
        m.width = par->width;
        m.height = par->height;
        m.videoCodec = avcodec_get_name(par->codec_id);
        m.pixelFormat = par->format >= 0 ? av_get_pix_fmt_name(AVPixelFormat(par->format)) : "";
        m.videoBitrate = par->bit_rate;
        if (par->sample_aspect_ratio.num > 0) m.sampleAspect = {par->sample_aspect_ratio.num, par->sample_aspect_ratio.den};
        // Prefer a standard rate from any of FFmpeg's estimates (the average can be skewed
        // by a short final frame); fall back to the raw guess.
        m.frameRate = snapFrameRate(av_guess_frame_rate(fmt, st, nullptr));
        for (AVRational cand : {st->r_frame_rate, st->avg_frame_rate}) {
            if (m.frameRate.isExact() && m.frameRate.den <= 1001) break;
            FrameRate s = snapFrameRate(cand);
            if (cand.num > 0 && s.isExact()) m.frameRate = s;
        }
        AVRational avg = st->avg_frame_rate, rr = st->r_frame_rate;
        if (avg.num > 0 && rr.num > 0) {
            double d = std::abs(av_q2d(avg) - av_q2d(rr)) / av_q2d(rr);
            m.variableFrameRate = d > 0.01;
        }
        if (const AVPacketSideData* sd = av_packet_side_data_get(par->coded_side_data, par->nb_coded_side_data,
                                                                 AV_PKT_DATA_DISPLAYMATRIX)) {
            double rot = av_display_rotation_get(reinterpret_cast<const int32_t*>(sd->data));
            if (!std::isnan(rot)) m.rotation = int(std::lround(-rot)) % 360;
            if (m.rotation < 0) m.rotation += 360;
        }
        if (m.rotation == 90 || m.rotation == 270) std::swap(m.width, m.height);  // display orientation
        m.isStill = isStillFormat(fmt) || (st->nb_frames == 1 && fmt->duration <= 0);
        if (st->duration != AV_NOPTS_VALUE && st->duration > 0)
            dur = timebaseToTicks(st->duration, st->time_base.num, st->time_base.den);
    }
    if (a >= 0) {
        AVStream* st = fmt->streams[a];
        auto* par = st->codecpar;
        m.hasAudio = true;
        m.sampleRate = par->sample_rate;
        m.channels = par->ch_layout.nb_channels;
        m.audioCodec = avcodec_get_name(par->codec_id);
        if (!m.hasVideo && st->duration != AV_NOPTS_VALUE && st->duration > 0)
            dur = timebaseToTicks(st->duration, st->time_base.num, st->time_base.den);
    }
    if (dur <= 0 && fmt->duration > 0) {
        Ticks containerStart =
            fmt->start_time != AV_NOPTS_VALUE ? timebaseToTicks(fmt->start_time, 1, AV_TIME_BASE) : origin;
        dur = timebaseToTicks(fmt->duration, 1, AV_TIME_BASE) - (origin - containerStart);
    }
    m.duration = m.isStill ? 0 : std::max<Ticks>(0, dur);
    // Start timecode: the video stream's tag, a timecode (tmcd) data stream's, or the file's.
    {
        const AVDictionaryEntry* tc = v >= 0 ? av_dict_get(fmt->streams[v]->metadata, "timecode", nullptr, 0) : nullptr;
        for (unsigned i = 0; !tc && i < fmt->nb_streams; ++i) tc = av_dict_get(fmt->streams[i]->metadata, "timecode", nullptr, 0);
        if (!tc) tc = av_dict_get(fmt->metadata, "timecode", nullptr, 0);
        if (tc && tc->value) m.timecode = tc->value;
    }
    if (!m.isStill && m.duration <= 0) {
        r.error = "Could not determine media duration";
        return r;
    }
    r.ok = true;
    return r;
}

// =====================================================================================
// VideoDecoder
// =====================================================================================

VideoDecoder::VideoDecoder()
    : scaler_(std::make_unique<detail::Scaler>()), images_(detail::ImagePool::create(1)) {}

VideoDecoder::~VideoDecoder() {
    av_frame_free(&current_);
    av_frame_free(&pending_);
    av_frame_free(&swFrame_);
    av_packet_free(&pkt_);
    avcodec_free_context(&dec_);
    if (fmt_) avformat_close_input(&fmt_);
}

bool VideoDecoder::isOpen() const { return dec_ != nullptr; }

bool VideoDecoder::open(const std::string& path, std::string* error, bool hardware) {
    initMediaLibrary();
    auto pr = probeMedia(path);
    if (!pr.ok) {
        if (error) *error = pr.error;
        return false;
    }
    info_ = pr.info;
    if (!info_.hasVideo) {
        if (error) *error = "File has no video stream";
        return false;
    }
    if (openInput(path, &fmt_, error) < 0) return false;
    stream_ = findStream(fmt_, AVMEDIA_TYPE_VIDEO);
    origin_ = mediaTimeOrigin(fmt_);
    dec_ = openDecoder(fmt_, stream_, error, hardware, &hw_, decThreads_);
    if (!dec_ && hardware) dec_ = openDecoder(fmt_, stream_, error, false, &hw_, decThreads_);  // HW refused: software
    if (!dec_) return false;
    if (keyframesOnly_) dec_->skip_frame = AVDISCARD_NONKEY;
    pkt_ = av_packet_alloc();
    // Containers with coarse time bases (Matroska: 1 ms) round frame times; compare with
    // half a time-base unit of slack, never more than a quarter frame.
    const AVRational tb = fmt_->streams[stream_]->time_base;
    tolerance_ = std::min(timebaseToTicks(1, tb.num, tb.den) / 2, info_.frameRate.frameDuration() / 4);
    return true;
}

void VideoDecoder::setKeyframesOnly(bool on) {
    keyframesOnly_ = on;
    if (dec_) dec_->skip_frame = on ? AVDISCARD_NONKEY : AVDISCARD_DEFAULT;
}

Ticks VideoDecoder::framePts(const AVFrame* f) const {
    int64_t ts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
    if (ts == AV_NOPTS_VALUE) return 0;
    const AVRational tb = fmt_->streams[stream_]->time_base;
    return timebaseToTicks(ts, tb.num, tb.den) - origin_;
}

bool VideoDecoder::seekTo(Ticks t) {
    ++seeks_;
    av_frame_free(&current_);
    av_frame_free(&pending_);
    eof_ = false;
    const AVRational tb = fmt_->streams[stream_]->time_base;
    int64_t ts = ticksToTimebase(std::max<Ticks>(0, t) + origin_, tb.num, tb.den);
    int rc = av_seek_frame(fmt_, stream_, ts, AVSEEK_FLAG_BACKWARD);
    if (rc < 0) rc = av_seek_frame(fmt_, stream_, ts, AVSEEK_FLAG_BACKWARD | AVSEEK_FLAG_ANY);
    avcodec_flush_buffers(dec_);
    return rc >= 0;
}

AVFrame* VideoDecoder::decodeNext() {
    if (eof_) return nullptr;
    auto t0 = ProfClock::now();
    AVFrame* f = av_frame_alloc();
    int rc = receiveFrame(fmt_, dec_, pkt_, stream_, f, eof_);
    timing_.decodeMs += msSince(t0);
    if (rc < 0) {
        av_frame_free(&f);
        if (rc != AVERROR_EOF) eof_ = true;
        return nullptr;
    }
    ++decoded_;
    return f;  // hardware surfaces are downloaded only when shown (downloadFrame)
}

// GPU surface (NV12/P010) -> system memory for the CPU compositor, done lazily: frames that
// a seek decodes on the way to its target are never shown, so they are never downloaded.
// The destination buffer is reused while the surface pool is unchanged. Zero-copy GPU
// compositing replaces this step in Phase 2.
const AVFrame* VideoDecoder::downloadFrame(const AVFrame* f) {
    const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(AVPixelFormat(f->format));
    if (!d || !(d->flags & AV_PIX_FMT_FLAG_HWACCEL) || !f->hw_frames_ctx) return f;
    const auto t0 = ProfClock::now();
    if (!swFrame_) swFrame_ = av_frame_alloc();
    if (!swFrame_) return nullptr;
    const auto* frames = reinterpret_cast<const AVHWFramesContext*>(f->hw_frames_ctx->data);
    if (swFramesCtx_ != frames || swFrame_->width != f->width || swFrame_->height != f->height ||
        !av_frame_is_writable(swFrame_)) {
        av_frame_unref(swFrame_);  // (re)allocated by the transfer
        swFramesCtx_ = frames;
    }
    if (av_hwframe_transfer_data(swFrame_, f, 0) < 0) {
        // Retry once into a fresh buffer (e.g. the surface format changed after a decoder
        // reinit that reused the same pool address), then give up for this frame.
        av_frame_unref(swFrame_);
        swFramesCtx_ = nullptr;
        if (av_hwframe_transfer_data(swFrame_, f, 0) < 0) {
            av_frame_unref(swFrame_);
            return nullptr;
        }
        swFramesCtx_ = frames;
    }
    timing_.transferMs += msSince(t0);
    ++timing_.transfers;
    return swFrame_;
}

ImagePtr VideoDecoder::frameAt(Ticks t, int maxW, int maxH) {
    if (!isOpen()) return nullptr;
    if (info_.isStill) {
        if (!current_) {
            seekTo(0);
            current_ = decodeNext();
        }
        return current_ ? convert(current_, maxW, maxH) : nullptr;
    }
    const Ticks seekT = t;
    t += tolerance_;
    // Fast path: the current frame is still the one displayed at t.
    if (current_ && framePts(current_) <= t && (pending_ ? framePts(pending_) > t : eof_))
        return convert(current_, maxW, maxH);

    Ticks known = pending_ ? framePts(pending_) : (current_ ? framePts(current_) : INT64_MIN);
    bool backward = current_ && t < framePts(current_);
    bool farAhead = !current_ || t > known + kSeekAheadThreshold;
    if (backward || farAhead) seekTo(seekT);

    while (true) {
        AVFrame* f = pending_ ? pending_ : decodeNext();
        pending_ = nullptr;
        if (!f) break;  // EOF: hold the last frame
        if (framePts(f) <= t) {
            av_frame_free(&current_);
            current_ = f;
            continue;
        }
        if (!current_) {  // requested time precedes the first decodable frame
            current_ = f;
            break;
        }
        pending_ = f;
        break;
    }
    return current_ ? convert(current_, maxW, maxH) : nullptr;
}

namespace {

// Brightest level to keep when tone mapping: HLG is display-relative (nominal 1000 cd/m²);
// PQ uses the content light level or the mastering display peak when the file carries them.
double hdrPeakNits(const AVFrame* f, detail::HdrTransfer t) {
    if (t != detail::HdrTransfer::PQ) return 1000.0;
    if (const AVFrameSideData* sd = av_frame_get_side_data(f, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL)) {
        const auto* cll = reinterpret_cast<const AVContentLightMetadata*>(sd->data);
        if (cll->MaxCLL > 0) return std::clamp(double(cll->MaxCLL), 200.0, 10000.0);
    }
    if (const AVFrameSideData* sd = av_frame_get_side_data(f, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA)) {
        const auto* md = reinterpret_cast<const AVMasteringDisplayMetadata*>(sd->data);
        if (md->has_luminance && md->max_luminance.den > 0) return std::clamp(av_q2d(md->max_luminance), 200.0, 10000.0);
    }
    return 1000.0;
}

}  // namespace

ImagePtr VideoDecoder::convert(AVFrame* f, int maxW, int maxH) {
    Ticks pts = framePts(f);
    // Display size honours the sample aspect ratio.
    double sar = (f->sample_aspect_ratio.num > 0 && f->sample_aspect_ratio.den > 0) ? av_q2d(f->sample_aspect_ratio)
                                                                                     : 1.0;
    double dispW = f->width * sar, dispH = f->height;
    // Display rotation (phone video): fit the *rotated* picture into the requested box.
    const int rot = info_.rotation;
    const bool quarter = rot == 90 || rot == 270;
    double s = 1.0;
    if (maxW > 0 && maxH > 0)
        s = quarter ? std::min(double(maxW) / dispH, double(maxH) / dispW) : std::min(double(maxW) / dispW, double(maxH) / dispH);
    int w = std::max(2, int(std::lround(dispW * s)) & ~1);  // pre-rotation size
    int h = std::max(2, int(std::lround(dispH * s)) & ~1);
    if (cachedImage_ && cachedPts_ == pts && cachedW_ == (quarter ? h : w) && cachedH_ == (quarter ? w : h))
        return cachedImage_;

    // Pixels come from the downloaded copy of a hardware frame; timing, aspect and colour
    // metadata from the decoded frame itself.
    const AVFrame* px = downloadFrame(f);
    if (!px) return cachedImage_;  // GPU transfer failed (device reset...): hold the last picture
    const auto t0 = ProfClock::now();
    const int threads = convThreads_ > 0 ? convThreads_ : detail::defaultConversionThreads();
    // HDR (PQ/HLG) is converted to 16-bit planar R'G'B' first and tone mapped to SDR BT.709 (HdrTone.h).
    // Colour tags: the frame's, else the stream's (some codecs, e.g. FFV1, leave the frame's
    // unset and only the container carries them).
    const AVCodecParameters* par = fmt_->streams[stream_]->codecpar;
    const int trc = f->color_trc != AVCOL_TRC_UNSPECIFIED ? f->color_trc : par->color_trc;
    const int space = f->colorspace != AVCOL_SPC_UNSPECIFIED ? f->colorspace : par->color_space;
    const int range = f->color_range != AVCOL_RANGE_UNSPECIFIED ? f->color_range : par->color_range;
    const detail::HdrTransfer hdr = detail::hdrTransferOf(trc);
    const bool toneMap = hdr != detail::HdrTransfer::None;
    SwsContext* sws = scaler_->prepare(px->width, px->height, px->format, w, h, toneMap ? AV_PIX_FMT_GBRP16 : AV_PIX_FMT_RGBA,
                                       SWS_BICUBIC, threads);
    if (!sws) return nullptr;
    int cs = space == AVCOL_SPC_BT709 || (space == AVCOL_SPC_UNSPECIFIED && f->height >= 720) ? SWS_CS_ITU709 : SWS_CS_DEFAULT;
    if (space == AVCOL_SPC_BT2020_NCL || space == AVCOL_SPC_BT2020_CL || (space == AVCOL_SPC_UNSPECIFIED && hdr != detail::HdrTransfer::None))
        cs = SWS_CS_BT2020;
    const int* coeffs = sws_getCoefficients(cs);
    int srcRange = range == AVCOL_RANGE_JPEG ? 1 : 0;
    switch (px->format) {  // "J" formats are full range by definition (MJPEG, some phone stills)
    case AV_PIX_FMT_YUVJ420P: case AV_PIX_FMT_YUVJ422P: case AV_PIX_FMT_YUVJ444P: case AV_PIX_FMT_YUVJ440P:
    case AV_PIX_FMT_YUVJ411P: srcRange = 1; break;
    default: break;
    }
    const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(AVPixelFormat(px->format));
    if (desc && (desc->flags & AV_PIX_FMT_FLAG_RGB)) srcRange = 1;
    sws_setColorspaceDetails(sws, coeffs, srcRange, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16);

    // swscale writes every byte (alpha = 255 for opaque sources), so a recycled buffer is fine.
    std::shared_ptr<Image> img = images_->acquire(w, h);
    img->pts = pts;
    img->hasAlpha = desc && (desc->flags & AV_PIX_FMT_FLAG_ALPHA);
    const size_t plane = size_t(w) * size_t(h) * 2;
    if (toneMap) hdrBuffer_.resize(plane * 3);
    uint8_t* dst[4] = {img->pixels.data(), nullptr, nullptr, nullptr};
    int dstStride[4] = {w * 4, 0, 0, 0};
    if (toneMap) {  // GBRP16 plane order: G, B, R
        for (int i = 0; i < 3; ++i) {
            dst[i] = hdrBuffer_.data() + plane * size_t(i);
            dstStride[i] = w * 2;
        }
    }
    AVFrame* view = detail::frameView(w, h, toneMap ? AV_PIX_FMT_GBRP16 : AV_PIX_FMT_RGBA, dst, dstStride);
    const bool ok = view && scaler_->run(px, view);
    av_frame_free(&view);
    if (!ok) return nullptr;
    if (toneMap) {
        const uint8_t* rgb[3] = {dst[2], dst[0], dst[1]};
        const int strides[3] = {w * 2, w * 2, w * 2};
        detail::toneMapToSdr(rgb, strides, img->pixels.data(), w * 4, w, h, hdr, hdrPeakNits(f, hdr));
        img->hasAlpha = false;
    }
    if (rot != 0) img = std::make_shared<Image>(rotateClockwise(*img, rot));
    timing_.convertMs += msSince(t0);
    ++timing_.conversions;
    cachedImage_ = img;
    cachedPts_ = pts;
    cachedW_ = img->width;
    cachedH_ = img->height;
    return img;
}

Image rotateClockwise(const Image& src, int degrees) {
    degrees = ((degrees % 360) + 360) % 360;
    if (degrees == 0) return src;
    const bool quarter = degrees == 90 || degrees == 270;
    Image out(quarter ? src.height : src.width, quarter ? src.width : src.height);
    out.pts = src.pts;
    out.hasAlpha = src.hasAlpha;
    const auto* in = reinterpret_cast<const uint32_t*>(src.pixels.data());
    auto* o = reinterpret_cast<uint32_t*>(out.pixels.data());
    const int W = src.width, H = src.height;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            uint32_t px = in[size_t(y) * W + x];
            int nx, ny;
            if (degrees == 90) { nx = H - 1 - y; ny = x; }
            else if (degrees == 180) { nx = W - 1 - x; ny = H - 1 - y; }
            else { nx = y; ny = W - 1 - x; }  // 270
            o[size_t(ny) * out.width + nx] = px;
        }
    return out;
}

// =====================================================================================
// AudioDecoder
// =====================================================================================

AudioDecoder::AudioDecoder() = default;

AudioDecoder::~AudioDecoder() {
    av_channel_layout_uninit(&inLayout_);
    av_frame_free(&frame_);
    av_packet_free(&pkt_);
    avcodec_free_context(&dec_);
    if (fmt_) avformat_close_input(&fmt_);
    swr_free(&swr_);
}

bool AudioDecoder::isOpen() const { return dec_ != nullptr && swr_ != nullptr; }

bool AudioDecoder::open(const std::string& path, int outRate, int outChannels, std::string* error) {
    initMediaLibrary();
    outRate_ = outRate;
    outCh_ = outChannels;
    if (openInput(path, &fmt_, error) < 0) return false;
    stream_ = findStream(fmt_, AVMEDIA_TYPE_AUDIO);
    if (stream_ < 0) {
        if (error) *error = "File has no audio stream";
        return false;
    }
    origin_ = mediaTimeOrigin(fmt_);
    if (!openCodec(error)) return false;
    pkt_ = av_packet_alloc();
    frame_ = av_frame_alloc();
    return true;
}

// Decoder and resampler in their initial state (open(), forgetPosition()).
bool AudioDecoder::openCodec(std::string* error) {
    avcodec_free_context(&dec_);
    swr_free(&swr_);
    av_channel_layout_uninit(&inLayout_);
    dec_ = openDecoder(fmt_, stream_, error);
    if (!dec_) return false;
    if (dec_->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) {
        int n = dec_->ch_layout.nb_channels;
        av_channel_layout_uninit(&dec_->ch_layout);
        av_channel_layout_default(&dec_->ch_layout, n > 0 ? n : 2);
    }
    AVChannelLayout outLayout;
    av_channel_layout_default(&outLayout, outCh_);
    int rc = swr_alloc_set_opts2(&swr_, &outLayout, AV_SAMPLE_FMT_FLT, outRate_, &dec_->ch_layout, dec_->sample_fmt,
                                 dec_->sample_rate, 0, nullptr);
    av_channel_layout_uninit(&outLayout);
    if (rc < 0 || swr_init(swr_) < 0) {
        if (error) *error = "Cannot initialise audio resampler";
        swr_free(&swr_);
        return false;
    }
    inRate_ = dec_->sample_rate;
    inFormat_ = dec_->sample_fmt;
    av_channel_layout_copy(&inLayout_, &dec_->ch_layout);
    return true;
}

void AudioDecoder::forgetPosition() {
    // A fresh codec state too: decoders keep state across a flush (e.g. AAC's noise
    // substitution generator), so only a new codec context decodes exactly like a newly
    // opened decoder. Cheap next to opening the file (no probing, no stream info).
    if (fmt_ && !openCodec(nullptr)) {
        avcodec_free_context(&dec_);
        swr_free(&swr_);
    }
    fifo_.clear();
    fifoStart_ = 0;
    positioned_ = false;
    eof_ = false;
}

bool AudioDecoder::seekTo(int64_t sample) {
    ++seeks_;
    fifo_.clear();
    positioned_ = false;
    eof_ = false;
    const AVRational tb = fmt_->streams[stream_]->time_base;
    Ticks t = samplesToTicks(std::max<int64_t>(0, sample), outRate_);
    int64_t ts = ticksToTimebase(t + origin_, tb.num, tb.den);
    int rc = av_seek_frame(fmt_, stream_, ts, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(dec_);
    swr_close(swr_);
    swr_init(swr_);
    if (rc < 0) {  // unseekable: rewind to start
        av_seek_frame(fmt_, stream_, 0, AVSEEK_FLAG_BACKWARD);
    }
    return rc >= 0;
}

bool AudioDecoder::decodeMore() {
    if (eof_) return false;
    int rc = receiveFrame(fmt_, dec_, pkt_, stream_, frame_, eof_);
    if (rc < 0) {
        eof_ = true;
        // flush resampler tail
        int pending = swr_get_out_samples(swr_, 0);
        if (pending > 0) {
            std::vector<float> tail(size_t(pending) * size_t(outCh_));
            uint8_t* outPtr = reinterpret_cast<uint8_t*>(tail.data());
            int n = swr_convert(swr_, &outPtr, pending, nullptr, 0);
            if (n > 0) fifo_.insert(fifo_.end(), tail.begin(), tail.begin() + n * outCh_);
        }
        return false;
    }
    if (!positioned_) {
        int64_t ts = frame_->best_effort_timestamp != AV_NOPTS_VALUE ? frame_->best_effort_timestamp : frame_->pts;
        const AVRational tb = fmt_->streams[stream_]->time_base;
        Ticks local = ts == AV_NOPTS_VALUE ? 0 : timebaseToTicks(ts, tb.num, tb.den) - origin_;
        fifoStart_ = mulDivRound(local, outRate_, kTicksPerSecond);
        positioned_ = true;
    }
    // Mid-stream format changes (e.g. broadcast AC-3 switching 5.1 <-> 2.0): reconfigure.
    if (frame_->sample_rate != inRate_ || frame_->format != inFormat_ ||
        av_channel_layout_compare(&frame_->ch_layout, &inLayout_) != 0) {
        AVChannelLayout outLayout;
        av_channel_layout_default(&outLayout, outCh_);
        swr_free(&swr_);
        const int cfg = swr_alloc_set_opts2(&swr_, &outLayout, AV_SAMPLE_FMT_FLT, outRate_, &frame_->ch_layout,
                                            AVSampleFormat(frame_->format), frame_->sample_rate, 0, nullptr);
        av_channel_layout_uninit(&outLayout);
        if (cfg < 0 || swr_init(swr_) < 0) {
            av_frame_unref(frame_);
            eof_ = true;
            return false;
        }
        inRate_ = frame_->sample_rate;
        inFormat_ = frame_->format;
        av_channel_layout_uninit(&inLayout_);
        av_channel_layout_copy(&inLayout_, &frame_->ch_layout);
    }
    int maxOut = swr_get_out_samples(swr_, frame_->nb_samples);
    std::vector<float> buf(size_t(std::max(maxOut, 0)) * size_t(outCh_));
    uint8_t* outPtr = reinterpret_cast<uint8_t*>(buf.data());
    int n = swr_convert(swr_, &outPtr, maxOut, const_cast<const uint8_t**>(frame_->extended_data), frame_->nb_samples);
    av_frame_unref(frame_);
    if (n > 0) fifo_.insert(fifo_.end(), buf.begin(), buf.begin() + n * outCh_);
    return true;
}

void AudioDecoder::read(int64_t startSample, int frames, float* out) {
    std::fill(out, out + size_t(frames) * size_t(outCh_), 0.0f);
    if (!isOpen() || frames <= 0) return;
    auto fifoEnd = [&] { return fifoStart_ + int64_t(fifo_.size() / size_t(outCh_)); };
    bool needSeek = !positioned_ || startSample < fifoStart_ || startSample > fifoEnd() + outRate_ / 2;
    if (needSeek && !(eof_ && positioned_ && startSample >= fifoStart_)) {
        seekTo(startSample);
        while (!positioned_ && decodeMore()) {
        }
        if (!positioned_) {  // nothing decodable at/after this point
            fifoStart_ = startSample;
            positioned_ = true;
        }
    }
    int64_t want = startSample + frames;
    while (fifoEnd() < want && decodeMore()) {
    }
    int64_t from = std::max(startSample, fifoStart_);
    int64_t to = std::min(want, fifoEnd());
    if (to > from) {
        const float* src = fifo_.data() + size_t(from - fifoStart_) * size_t(outCh_);
        std::memcpy(out + size_t(from - startSample) * size_t(outCh_), src,
                    size_t(to - from) * size_t(outCh_) * sizeof(float));
    }
    // Drop consumed samples to bound memory (keep a little history for small rewinds).
    int64_t keepFrom = startSample - outRate_ / 10;
    if (keepFrom > fifoStart_) {
        int64_t drop = std::min<int64_t>(keepFrom - fifoStart_, int64_t(fifo_.size() / size_t(outCh_)));
        fifo_.erase(fifo_.begin(), fifo_.begin() + drop * outCh_);
        fifoStart_ += drop;
    }
}

}  // namespace vela
