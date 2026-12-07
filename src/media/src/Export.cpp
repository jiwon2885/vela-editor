#include "vela/media/Export.h"

#include "vela/core/ProjectIO.h"
#include "vela/core/Timeline.h"
#include "vela/media/Render.h"

#include "Scale.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <map>
#include <mutex>
#include <thread>

namespace vela {

namespace {

std::string avErr(int code) {
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, buf, sizeof buf);
    return buf;
}

bool isProRes(VideoCodec c) {
    return c == VideoCodec::ProRes422 || c == VideoCodec::ProRes422HQ || c == VideoCodec::ProRes422Proxy;
}

AVPixelFormat choosePixelFormat(const AVCodec* codec, VideoCodec family) {
    const void* cfg = nullptr;
    int n = 0;
    std::vector<AVPixelFormat> supported;
    if (avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &cfg, &n) >= 0 && cfg) {
        auto* fmts = static_cast<const AVPixelFormat*>(cfg);
        for (int i = 0; i < n; ++i) supported.push_back(fmts[i]);
    }
    std::vector<AVPixelFormat> preference;
    if (isProRes(family))
        preference = {AV_PIX_FMT_YUV422P10LE, AV_PIX_FMT_P210LE, AV_PIX_FMT_YUV422P10};
    else if (family == VideoCodec::FFV1)
        preference = {AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUV444P};
    else
        preference = {AV_PIX_FMT_YUV420P, AV_PIX_FMT_NV12};
    if (supported.empty()) return preference.front();
    for (auto p : preference)
        if (std::find(supported.begin(), supported.end(), p) != supported.end()) return p;
    // Fall back to the first software (non-hwaccel) format.
    for (auto p : supported) {
        const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(p);
        if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL)) return p;
    }
    return supported.front();
}

int64_t autoBitrate(VideoCodec c, int w, int h, const FrameRate& r) {
    double bpp = 0.15;
    if (c == VideoCodec::HEVC) bpp = 0.09;
    if (c == VideoCodec::MPEG4) bpp = 0.30;
    return int64_t(double(w) * h * r.toDouble() * bpp);
}

}  // namespace

const char* videoCodecName(VideoCodec c) {
    switch (c) {
        case VideoCodec::H264: return "H.264";
        case VideoCodec::HEVC: return "HEVC";
        case VideoCodec::ProRes422: return "Apple ProRes 422";
        case VideoCodec::ProRes422HQ: return "Apple ProRes 422 HQ";
        case VideoCodec::ProRes422Proxy: return "Apple ProRes 422 Proxy";
        case VideoCodec::MPEG4: return "MPEG-4 Part 2";
        case VideoCodec::FFV1: return "FFV1 (lossless)";
    }
    return "?";
}

std::vector<std::string> encoderCandidates(VideoCodec c, bool preferHardware) {
    (void)preferHardware;  // all H.264/HEVC encoders in an LGPL build are platform/hardware encoders
    switch (c) {
        case VideoCodec::H264:
#if defined(__APPLE__)
            return {"h264_videotoolbox"};
#elif defined(_WIN32)
            return {"h264_nvenc", "h264_amf", "h264_qsv", "h264_mf"};
#else
            return {"h264_nvenc", "h264_vaapi", "h264_v4l2m2m"};
#endif
        case VideoCodec::HEVC:
#if defined(__APPLE__)
            return {"hevc_videotoolbox"};
#elif defined(_WIN32)
            return {"hevc_nvenc", "hevc_amf", "hevc_qsv", "hevc_mf"};
#else
            return {"hevc_nvenc", "hevc_vaapi"};
#endif
        case VideoCodec::ProRes422:
        case VideoCodec::ProRes422HQ:
        case VideoCodec::ProRes422Proxy:
#if defined(__APPLE__)
            return {"prores_videotoolbox", "prores_ks"};
#else
            return {"prores_ks"};
#endif
        case VideoCodec::MPEG4: return {"mpeg4"};
        case VideoCodec::FFV1: return {"ffv1"};
    }
    return {};
}

namespace {

AVCodecContext* openVideoEncoder(const std::string& name, const WriterParams& p, bool globalHeader,
                                 std::string* error) {
    const AVCodec* codec = avcodec_find_encoder_by_name(name.c_str());
    if (!codec) {
        if (error) *error = name + ": not compiled in";
        return nullptr;
    }
    if (p.codec == VideoCodec::MPEG4 && (p.frameRate.num > 65535 || p.frameRate.den > 65535)) {
        // MPEG-4 Part 2 stores the time base in 16 bits (119.88 fps = 1001/120000 does not fit).
        if (error) *error = "MPEG-4 Part 2 cannot represent " + p.frameRate.toString() + " fps; choose H.264, HEVC or ProRes";
        return nullptr;
    }
    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    ctx->width = p.width;
    ctx->height = p.height;
    ctx->time_base = AVRational{int(p.frameRate.den), int(p.frameRate.num)};
    ctx->framerate = AVRational{int(p.frameRate.num), int(p.frameRate.den)};
    ctx->sample_aspect_ratio = AVRational{1, 1};
    ctx->pix_fmt = choosePixelFormat(codec, p.codec);
    bool hd = p.height >= 720;
    ctx->colorspace = hd ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
    ctx->color_primaries = hd ? AVCOL_PRI_BT709 : AVCOL_PRI_SMPTE170M;
    ctx->color_trc = hd ? AVCOL_TRC_BT709 : AVCOL_TRC_SMPTE170M;
    ctx->color_range = AVCOL_RANGE_MPEG;
    if (globalHeader) ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    int fpsNominal = int(std::lround(p.frameRate.toDouble()));
    ctx->thread_count = 0;  // auto

    AVDictionary* opts = nullptr;
    if (p.codec == VideoCodec::MPEG4) {
        ctx->flags |= AV_CODEC_FLAG_QSCALE;
        ctx->global_quality = FF_QP2LAMBDA * 2;
        ctx->gop_size = p.keyframeInterval > 0 ? p.keyframeInterval : fpsNominal;
        ctx->max_b_frames = 0;
    } else if (isProRes(p.codec)) {
        ctx->profile = p.codec == VideoCodec::ProRes422HQ      ? AV_PROFILE_PRORES_HQ
                       : p.codec == VideoCodec::ProRes422Proxy ? AV_PROFILE_PRORES_PROXY
                                                               : AV_PROFILE_PRORES_STANDARD;
        if (name == "prores_ks") av_dict_set(&opts, "vendor", "apl0", 0);
        if (name == "prores_videotoolbox") av_dict_set(&opts, "allow_sw", "1", 0);  // VMs lack the HW encoder
    } else if (p.codec == VideoCodec::FFV1) {
        ctx->level = 3;
        ctx->gop_size = 1;
    } else {
        ctx->bit_rate = p.videoBitrate > 0 ? p.videoBitrate : autoBitrate(p.codec, p.width, p.height, p.frameRate);
        ctx->rc_max_rate = ctx->bit_rate * 3 / 2;
        ctx->rc_buffer_size = int(ctx->bit_rate * 2);
        ctx->gop_size = p.keyframeInterval > 0 ? p.keyframeInterval : std::max(1, fpsNominal * 2);
        if (name.find("nvenc") != std::string::npos) {
            av_dict_set(&opts, "preset", "p5", 0);
            av_dict_set(&opts, "rc", "vbr", 0);
        } else if (name.find("videotoolbox") != std::string::npos) {
            av_dict_set(&opts, "allow_sw", "1", 0);  // CI runners have no hardware encoder
        } else if (name.find("_mf") != std::string::npos) {
            av_dict_set(&opts, "rate_control", "u_vbr", 0);
            av_dict_set(&opts, "scenario", "archive", 0);
        }
    }
    int rc = avcodec_open2(ctx, codec, &opts);
    av_dict_free(&opts);
    if (rc < 0) {
        if (error) *error = name + ": " + avErr(rc);
        avcodec_free_context(&ctx);
        return nullptr;
    }
    return ctx;
}

}  // namespace

std::vector<std::string> availableEncoders(VideoCodec c, int width, int height) {
    initMediaLibrary();
    std::vector<std::string> out;
    WriterParams p;
    p.width = width;
    p.height = height;
    p.codec = c;
    for (const auto& name : encoderCandidates(c, true)) {
        if (AVCodecContext* ctx = openVideoEncoder(name, p, false, nullptr)) {
            out.push_back(name);
            avcodec_free_context(&ctx);
        }
    }
    return out;
}

// =====================================================================================
// MediaWriter
// =====================================================================================

MediaWriter::MediaWriter() : scaler_(std::make_unique<detail::Scaler>()) {}

MediaWriter::~MediaWriter() {
    if (fmt_) {
        if (fmt_->pb && !(fmt_->oformat->flags & AVFMT_NOFILE)) avio_closep(&fmt_->pb);
        avformat_free_context(fmt_);
    }
    avcodec_free_context(&venc_);
    avcodec_free_context(&aenc_);
    av_frame_free(&vframe_);
    av_frame_free(&aframe_);
    av_packet_free(&pkt_);
}

bool MediaWriter::open(const std::string& path, const WriterParams& p, std::string* error) {
    initMediaLibrary();
    params_ = p;
    if (p.width <= 0 || p.height <= 0 || (p.width % 2) || (p.height % 2)) {
        if (error) *error = "Output size must be positive and even";
        return false;
    }
    int rc = avformat_alloc_output_context2(&fmt_, nullptr, nullptr, path.c_str());
    if (rc < 0 || !fmt_) {
        if (error) *error = "Unsupported output container: " + avErr(rc);
        return false;
    }
    bool globalHeader = (fmt_->oformat->flags & AVFMT_GLOBALHEADER) != 0;

    std::vector<std::string> candidates =
        p.forceEncoder.empty() ? encoderCandidates(p.codec, p.preferHardware) : std::vector<std::string>{p.forceEncoder};
    std::string errs;
    for (const auto& name : candidates) {
        std::string e;
        venc_ = openVideoEncoder(name, p, globalHeader, &e);
        if (venc_) {
            encoderName_ = name;
            break;
        }
        errs += e + "; ";
    }
    if (!venc_) {
        if (error) *error = std::string("No usable ") + videoCodecName(p.codec) + " encoder on this system (" + errs + ")";
        return false;
    }
    vst_ = avformat_new_stream(fmt_, nullptr);
    avcodec_parameters_from_context(vst_->codecpar, venc_);
    vst_->time_base = venc_->time_base;
    vst_->avg_frame_rate = venc_->framerate;
    if (p.codec == VideoCodec::HEVC) vst_->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');  // Apple players
    if (p.rotation % 360 != 0) {  // display-matrix metadata (clockwise degrees, like phone cameras)
        AVPacketSideData* sd = av_packet_side_data_new(&vst_->codecpar->coded_side_data,
                                                       &vst_->codecpar->nb_coded_side_data,
                                                       AV_PKT_DATA_DISPLAYMATRIX, sizeof(int32_t) * 9, 0);
        // _set takes the angle with the opposite sign convention to _get (which our probe reads),
        // so +rotation here round-trips to a clockwise display rotation of p.rotation.
        if (sd) av_display_rotation_set(reinterpret_cast<int32_t*>(sd->data), double(p.rotation));
    }
    if (!p.timecode.empty()) av_dict_set(&vst_->metadata, "timecode", p.timecode.c_str(), 0);

    if (p.audioCodec != AudioCodec::None) {
        const char* aname = p.audioCodec == AudioCodec::AAC ? "aac" : "pcm_s16le";
        const AVCodec* acodec = avcodec_find_encoder_by_name(aname);
        if (!acodec) {
            if (error) *error = std::string("Audio encoder missing: ") + aname;
            return false;
        }
        aenc_ = avcodec_alloc_context3(acodec);
        aenc_->sample_rate = p.sampleRate;
        av_channel_layout_default(&aenc_->ch_layout, p.channels);
        aenc_->sample_fmt = p.audioCodec == AudioCodec::AAC ? AV_SAMPLE_FMT_FLTP : AV_SAMPLE_FMT_S16;
        aenc_->bit_rate = p.audioCodec == AudioCodec::AAC ? p.audioBitrate : 0;
        aenc_->time_base = AVRational{1, p.sampleRate};
        if (globalHeader) aenc_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        rc = avcodec_open2(aenc_, acodec, nullptr);
        if (rc < 0) {
            if (error) *error = "Cannot open audio encoder: " + avErr(rc);
            return false;
        }
        ast_ = avformat_new_stream(fmt_, nullptr);
        avcodec_parameters_from_context(ast_->codecpar, aenc_);
        ast_->time_base = aenc_->time_base;
        aframe_ = av_frame_alloc();
    }

    if (!(fmt_->oformat->flags & AVFMT_NOFILE)) {
        rc = avio_open(&fmt_->pb, path.c_str(), AVIO_FLAG_WRITE);
        if (rc < 0) {
            if (error) *error = "Cannot create output file: " + avErr(rc);
            return false;
        }
    }
    AVDictionary* mux = nullptr;
    std::string oname = fmt_->oformat->name;
    if (oname.find("mp4") != std::string::npos || oname.find("mov") != std::string::npos)
        av_dict_set(&mux, "movflags", "+faststart", 0);
    rc = avformat_write_header(fmt_, &mux);
    av_dict_free(&mux);
    if (rc < 0) {
        if (error) *error = "Cannot write container header: " + avErr(rc);
        return false;
    }
    headerWritten_ = true;

    vframe_ = av_frame_alloc();
    vframe_->format = venc_->pix_fmt;
    vframe_->width = p.width;
    vframe_->height = p.height;
    vframe_->colorspace = venc_->colorspace;
    vframe_->color_range = venc_->color_range;
    vframe_->color_primaries = venc_->color_primaries;
    vframe_->color_trc = venc_->color_trc;
    if (av_frame_get_buffer(vframe_, 0) < 0) {
        if (error) *error = "Out of memory";
        return false;
    }
    pkt_ = av_packet_alloc();
    return true;
}

bool MediaWriter::drainPackets(AVCodecContext* ctx, AVStream* st) {
    while (true) {
        int rc = avcodec_receive_packet(ctx, pkt_);
        if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) return true;
        if (rc < 0) {
            lastError_ = "Encoder error: " + avErr(rc);
            return false;
        }
        av_packet_rescale_ts(pkt_, ctx->time_base, st->time_base);
        pkt_->stream_index = st->index;
        rc = av_interleaved_write_frame(fmt_, pkt_);
        if (rc < 0) {
            lastError_ = "Write error: " + avErr(rc);
            return false;
        }
    }
}

bool MediaWriter::encodeVideo(AVFrame* f) {
    int rc = avcodec_send_frame(venc_, f);
    if (rc < 0 && rc != AVERROR_EOF) {
        lastError_ = "Video encode failed: " + avErr(rc);
        return false;
    }
    return drainPackets(venc_, vst_);
}

bool MediaWriter::encodeAudio(AVFrame* f) {
    int rc = avcodec_send_frame(aenc_, f);
    if (rc < 0 && rc != AVERROR_EOF) {
        lastError_ = "Audio encode failed: " + avErr(rc);
        return false;
    }
    return drainPackets(aenc_, ast_);
}

bool MediaWriter::writeVideo(const Image& img) {
    if (failed_ || !venc_) return false;
    if (av_frame_make_writable(vframe_) < 0) return !(failed_ = true);
    if (!convertInto(img, *scaler_, detail::defaultConversionThreads(), vframe_)) return !(failed_ = true);
    vframe_->pts = videoFrames_++;
    vframe_->duration = 1;  // one frame in the encoder time base (muxers need the last frame's length)
    if (!encodeVideo(vframe_)) return !(failed_ = true);
    return true;
}

bool MediaWriter::convertInto(const Image& img, detail::Scaler& scaler, int threads, AVFrame* out) const {
    SwsContext* sws = scaler.prepare(img.width, img.height, AV_PIX_FMT_RGBA, params_.width, params_.height, venc_->pix_fmt,
                                     SWS_BICUBIC, threads);
    if (!sws) return false;
    int cs = params_.height >= 720 ? SWS_CS_ITU709 : SWS_CS_ITU601;
    sws_setColorspaceDetails(sws, sws_getCoefficients(SWS_CS_DEFAULT), 1, sws_getCoefficients(cs), 0, 0, 1 << 16,
                             1 << 16);
    uint8_t* src[4] = {const_cast<uint8_t*>(img.pixels.data()), nullptr, nullptr, nullptr};  // read only
    const int srcStride[4] = {img.width * 4, 0, 0, 0};
    AVFrame* view = detail::frameView(img.width, img.height, AV_PIX_FMT_RGBA, src, srcStride);
    const bool converted = view && scaler.run(view, out);
    av_frame_free(&view);
    return converted;
}

AVFrame* MediaWriter::convertVideo(const Image& img, detail::Scaler& scaler, int threads) const {
    if (!venc_) return nullptr;
    AVFrame* f = av_frame_alloc();
    if (!f) return nullptr;
    f->format = vframe_->format;
    f->width = vframe_->width;
    f->height = vframe_->height;
    f->colorspace = vframe_->colorspace;
    f->color_range = vframe_->color_range;
    f->color_primaries = vframe_->color_primaries;
    f->color_trc = vframe_->color_trc;
    if (av_frame_get_buffer(f, 0) < 0 || !convertInto(img, scaler, threads, f)) av_frame_free(&f);
    return f;
}

bool MediaWriter::writeVideoFrame(AVFrame* f) {
    if (failed_ || !venc_ || !f) {
        av_frame_free(&f);
        return !(failed_ = true);
    }
    f->pts = videoFrames_++;
    f->duration = 1;
    const bool ok = encodeVideo(f);
    av_frame_free(&f);
    if (!ok) return !(failed_ = true);
    return true;
}

bool MediaWriter::flushAudioFifo(bool final) {
    if (!aenc_) return true;
    const int ch = params_.channels;
    int frameSize = aenc_->frame_size > 0 ? aenc_->frame_size : 1024;
    while (true) {
        int avail = int(audioFifo_.size() / size_t(ch));
        if (avail == 0 || (avail < frameSize && !final)) return true;
        int n = std::min(avail, frameSize);
        av_frame_unref(aframe_);
        aframe_->nb_samples = n;
        aframe_->format = aenc_->sample_fmt;
        aframe_->sample_rate = aenc_->sample_rate;
        av_channel_layout_copy(&aframe_->ch_layout, &aenc_->ch_layout);
        if (av_frame_get_buffer(aframe_, 0) < 0) return false;
        if (aenc_->sample_fmt == AV_SAMPLE_FMT_FLTP) {
            for (int c = 0; c < ch; ++c) {
                float* dst = reinterpret_cast<float*>(aframe_->data[c]);
                for (int i = 0; i < n; ++i) dst[i] = audioFifo_[size_t(i) * size_t(ch) + size_t(c)];
            }
        } else {
            int16_t* dst = reinterpret_cast<int16_t*>(aframe_->data[0]);
            for (int i = 0; i < n * ch; ++i)
                dst[i] = int16_t(std::lround(std::clamp(audioFifo_[size_t(i)], -1.0f, 1.0f) * 32767.0f));
        }
        aframe_->pts = audioSamples_;
        aframe_->duration = n;
        audioSamples_ += n;
        audioFifo_.erase(audioFifo_.begin(), audioFifo_.begin() + size_t(n) * size_t(ch));
        if (!encodeAudio(aframe_)) return false;
    }
}

bool MediaWriter::writeAudio(const float* samples, int frames) {
    if (failed_) return false;
    if (!aenc_ || frames <= 0) return true;
    audioFifo_.insert(audioFifo_.end(), samples, samples + size_t(frames) * size_t(params_.channels));
    if (!flushAudioFifo(false)) return !(failed_ = true);
    return true;
}

bool MediaWriter::finish(std::string* error) {
    bool ok = !failed_ && headerWritten_;
    if (ok && aenc_) ok = flushAudioFifo(true) && encodeAudio(nullptr);
    if (ok && venc_) ok = encodeVideo(nullptr);
    if (headerWritten_) {
        int rc = av_write_trailer(fmt_);
        if (rc < 0 && ok) {
            ok = false;
            lastError_ = "Cannot finalise container: " + avErr(rc);
        }
        headerWritten_ = false;
    }
    if (fmt_ && fmt_->pb && !(fmt_->oformat->flags & AVFMT_NOFILE)) avio_closep(&fmt_->pb);
    if (!ok && error) *error = lastError_.empty() ? "Encoding failed" : lastError_;
    return ok;
}

// =====================================================================================
// Sequence export
// =====================================================================================

namespace {

// Renders the export frames on several worker threads, each with its own FrameRenderer
// (own decoders) and colour converter: worker k renders frames k, k+K, k+2K..., converts them
// to the encoder's pixel format, and the encoder takes them back in order, at most kDepth
// frames per worker ahead of it. Decoding is duplicated (each worker's decoder still reads
// every frame), which is cheap with hardware decoding, while the costly per-frame work (GPU
// download, colour conversion, HDR tone mapping, effects, compositing, conversion to the
// encoder format) runs in parallel; the encoder thread only encodes. Every frame is exactly
// what a serial loop renders (FrameRenderer output does not depend on which renderer or
// decode order produced it).
class RenderAhead {
public:
    RenderAhead(const Project& project, const Sequence& seq, Ticks start, FrameRate rate, int w, int h, int64_t total,
                int workers, const MediaWriter& writer)
        : project_(project), seq_(seq), start_(start), rate_(rate), w_(w), h_(h), total_(total), writer_(writer) {
        const int k = int(std::clamp<int64_t>(workers, 1, std::max<int64_t>(1, total)));
        running_ = k;
        for (int i = 0; i < k; ++i) workers_.emplace_back([this, i, k] { run(i, k); });
    }
    ~RenderAhead() {
        {
            std::lock_guard l(m_);
            stop_ = true;
        }
        cv_.notify_all();
        for (auto& t : workers_) t.join();
        for (auto& [n, f] : ready_) av_frame_free(&f);
    }
    RenderAhead(const RenderAhead&) = delete;
    RenderAhead& operator=(const RenderAhead&) = delete;

    // The next encoder-ready frame, owned by the caller (null if it could not be rendered or
    // converted). Rethrows a worker exception.
    AVFrame* next() {
        std::unique_lock l(m_);
        cv_.wait(l, [&] { return error_ || ready_.count(next_) || running_ == 0; });
        if (error_) std::rethrow_exception(error_);
        auto it = ready_.find(next_);
        if (it == ready_.end()) return nullptr;
        AVFrame* frame = it->second;
        ready_.erase(it);
        ++next_;
        l.unlock();
        cv_.notify_all();
        return frame;
    }

    static int defaultWorkers() {
        if (const char* env = std::getenv("VELA_EXPORT_WORKERS")) return std::max(1, std::atoi(env));
        // Two workers: measured on a 6-core PC (Windows, hardware decoding) the same CPU time and
        // ~20 % less wall time than one; three gained nothing (the conversions inside each
        // worker are threaded too, and software decoding is duplicated per worker).
        return std::thread::hardware_concurrency() >= 4 ? 2 : 1;
    }

private:
    static constexpr int64_t kDepth = 2;
    void run(int first, int step) {
        try {
            FrameRenderer renderer;
            detail::Scaler scaler;
            const int threads = std::max(1, detail::defaultConversionThreads() / step);
            for (int64_t n = first; n < total_; n += step) {
                {
                    std::unique_lock l(m_);
                    cv_.wait(l, [&] { return stop_ || error_ || n < next_ + kDepth * step; });
                    if (stop_ || error_) break;
                }
                ImagePtr img = renderer.render(project_, seq_, start_ + rate_.frameToTicks(n), w_, h_);
                AVFrame* frame = img ? writer_.convertVideo(*img, scaler, threads) : nullptr;
                img.reset();  // back to the renderer's pool
                {
                    std::lock_guard l(m_);
                    ready_[n] = frame;
                }
                cv_.notify_all();
            }
        } catch (...) {
            std::lock_guard l(m_);
            if (!error_) error_ = std::current_exception();
        }
        {
            std::lock_guard l(m_);
            --running_;
        }
        cv_.notify_all();
    }

    const Project& project_;
    const Sequence& seq_;
    const Ticks start_;
    const FrameRate rate_;
    const int w_, h_;
    const int64_t total_;
    std::mutex m_;
    std::condition_variable cv_;
    const MediaWriter& writer_;
    std::map<int64_t, AVFrame*> ready_;
    int64_t next_ = 0;
    int running_ = 0;
    bool stop_ = false;
    std::exception_ptr error_;
    std::vector<std::thread> workers_;
};

}  // namespace

ExportResult exportSequence(const Project& project, const Sequence& seq, const ExportSettings& s,
                            const std::function<bool(double)>& progress) {
    ExportResult r;
    auto t0 = std::chrono::steady_clock::now();
    WriterParams p;
    p.width = s.width > 0 ? s.width : seq.format.width;
    p.height = s.height > 0 ? s.height : seq.format.height;
    p.frameRate = s.frameRate.num > 0 ? s.frameRate : seq.format.frameRate;
    p.codec = s.codec;
    p.preferHardware = s.preferHardware;
    p.forceEncoder = s.forceEncoder;
    p.videoBitrate = s.videoBitrate;
    p.audioCodec = s.audioCodec;
    p.audioBitrate = s.audioBitrate;
    p.sampleRate = seq.audioSampleRate;
    p.channels = seq.audioChannels;

    TimeRange range = s.range;
    if (range.duration <= 0) range = {0, sequenceDuration(seq)};
    if (range.duration <= 0) {
        r.error = "The timeline is empty";
        return r;
    }
    const int64_t totalFrames = mulDivFloor(range.duration + p.frameRate.frameDuration() - 1, p.frameRate.num,
                                            kTicksPerSecond * p.frameRate.den);

    // Render into a temporary file next to the destination (same extension so the muxer
    // is chosen correctly) and rename on success: a failed or cancelled export never
    // deletes or corrupts an existing file at the destination.
    namespace fs = std::filesystem;
    const fs::path outPath = pathFromUtf8(s.path);
    fs::path tmpPath = outPath;
    tmpPath.replace_filename(outPath.stem().u8string() + u8".vela-partial" + outPath.extension().u8string());
    try {
        MediaWriter w;
        std::string err;
        if (!w.open(pathToUtf8(tmpPath), p, &err)) {
            r.error = err;
        } else {
            r.encoder = w.videoEncoderName();
            RenderAhead frames(project, seq, range.start, p.frameRate, p.width, p.height, totalFrames, RenderAhead::defaultWorkers(), w);
            AudioMixer mixer(p.sampleRate, p.channels);
            const int64_t audioStart = ticksToSamples(range.start, p.sampleRate);
            int64_t audioPos = 0;  // samples written, relative to range start
            std::vector<float> abuf;
            bool ok = true;
            for (int64_t n = 0; n < totalFrames && ok; ++n) {
                ok = w.writeVideoFrame(frames.next());  // null (render/convert failure) fails the export
                if (ok && p.audioCodec != AudioCodec::None) {
                    int64_t audioEnd = ticksToSamples(p.frameRate.frameToTicks(n + 1), p.sampleRate);
                    int count = int(audioEnd - audioPos);
                    if (count > 0) {
                        abuf.resize(size_t(count) * size_t(p.channels));
                        mixer.mix(project, seq, audioStart + audioPos, count, abuf.data());
                        ok = w.writeAudio(abuf.data(), count);
                        audioPos = audioEnd;
                    }
                }
                r.frames = n + 1;
                if (ok && progress && !progress(double(n + 1) / double(totalFrames))) {
                    r.cancelled = true;
                    break;
                }
            }
            if (!ok) {
                std::string e;
                w.finish(&e);
                r.error = e.empty() ? "Rendering failed" : e;
            } else if (!r.cancelled) {
                r.ok = w.finish(&r.error);
            }
        }
    } catch (const std::exception& e) {  // e.g. std::bad_alloc: report instead of terminating
        r.ok = false;
        r.error = std::string("Export failed: ") + e.what();
    }
    // The writer is destroyed here, so the file handle is closed before rename/remove.
    std::error_code ec;
    if (r.ok) {
        fs::rename(tmpPath, outPath, ec);
        if (ec) {  // Windows: rename onto an existing file can fail; replace explicitly
            fs::remove(outPath, ec);
            fs::rename(tmpPath, outPath, ec);
        }
        if (ec) {
            r.ok = false;
            r.error = "Cannot write " + s.path + ": " + ec.message();
        }
    }
    if (!r.ok) fs::remove(tmpPath, ec);
    r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return r;
}

}  // namespace vela
