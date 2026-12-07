// Media I/O built on FFmpeg (LGPL build): probing and frame/sample-accurate decoding.
//
// Source-local time: 0 is the first frame of the file's reference stream (video if
// present, otherwise audio). Clip::start values are expressed in this local time.
#pragma once

#include "vela/core/Model.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

struct AVFormatContext;
struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwsContext;
struct SwrContext;

extern "C" {
#include <libavutil/channel_layout.h>
}

namespace vela {

namespace detail {
class Scaler;
class ImagePool;
}

// 8-bit RGBA image, tightly packed (stride = width * 4).
struct Image {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels;
    Ticks pts = 0;  // source-local time of the frame (decoders) or timeline time (renderer)
    bool hasAlpha = false;  // false => every alpha value is 255

    Image() = default;
    Image(int w, int h) : width(w), height(h), pixels(size_t(w) * size_t(h) * 4, 0) {}
    uint8_t* row(int y) { return pixels.data() + size_t(y) * size_t(width) * 4; }
    const uint8_t* row(int y) const { return pixels.data() + size_t(y) * size_t(width) * 4; }
    bool empty() const { return width == 0 || height == 0; }
};
using ImagePtr = std::shared_ptr<const Image>;

struct ProbeResult {
    bool ok = false;
    std::string error;
    MediaInfo info;
};
ProbeResult probeMedia(const std::string& utf8Path);
// Rotates an image clockwise by 0/90/180/270 degrees.
Image rotateClockwise(const Image& src, int degrees);

// Initialise FFmpeg logging once (quiet by default). Safe to call repeatedly.
void initMediaLibrary();
std::string ffmpegVersionString();

class VideoDecoder {
public:
    VideoDecoder();
    ~VideoDecoder();
    VideoDecoder(const VideoDecoder&) = delete;
    VideoDecoder& operator=(const VideoDecoder&) = delete;

    // hardware: use the platform decoder (D3D11VA / VideoToolbox) when the codec supports it;
    // falls back to software transparently. Results are identical frames either way.
    bool open(const std::string& utf8Path, std::string* error = nullptr, bool hardware = false);
    bool isOpen() const;
    bool usingHardware() const { return hw_; }
    // Threads used for colour conversion/scaling (0 = default: one per hardware thread, up
    // to 8). The output does not depend on it.
    void setConversionThreads(int n) { convThreads_ = n; }
    // Decoder threads (0 = default: one per hardware thread, up to 8). Set before open().
    // Fewer threads hold fewer frames in flight (less memory, e.g. thumbnails). The decoded
    // frames do not depend on it.
    void setDecoderThreads(int n) { decThreads_ = n; }
    // Decode keyframes only (before or after open()): frameAt(t) then returns the last
    // keyframe at or before t. Approximate but far cheaper on long-GOP media (thumbnails of
    // 4K/60p phone video would otherwise decode up to a whole GOP per picture).
    void setKeyframesOnly(bool on);
    const MediaInfo& info() const { return info_; }

    // Returns the frame displayed at source-local time t (the last frame whose
    // presentation time is <= t), scaled to fit within maxW x maxH preserving the
    // display aspect ratio (pass 0 for native size). Null on failure.
    ImagePtr frameAt(Ticks t, int maxW = 0, int maxH = 0);
    // Statistics for performance checks.
    int seekCount() const { return seeks_; }
    int decodedCount() const { return decoded_; }
    // Cumulative wall time (profiling): packet read + decode, GPU->CPU download of hardware
    // frames, colour conversion/scaling to RGBA (incl. rotation).
    struct Timing {
        double decodeMs = 0, transferMs = 0, convertMs = 0;
        int transfers = 0, conversions = 0;
    };
    const Timing& timing() const { return timing_; }

private:
    bool seekTo(Ticks t);
    AVFrame* decodeNext();  // returns owned frame or null at EOF/error
    const AVFrame* downloadFrame(const AVFrame* f);  // system-memory pixels of f (hardware frames)
    ImagePtr convert(AVFrame* f, int maxW, int maxH);
    Ticks framePts(const AVFrame* f) const;

    AVFormatContext* fmt_ = nullptr;
    AVCodecContext* dec_ = nullptr;
    AVPacket* pkt_ = nullptr;
    std::unique_ptr<detail::Scaler> scaler_;
    std::shared_ptr<detail::ImagePool> images_;  // recycled RGBA output buffers
    int convThreads_ = 0;
    int decThreads_ = 0;
    bool keyframesOnly_ = false;
    int stream_ = -1;
    Ticks origin_ = 0;  // stream pts (ticks) of local time 0
    MediaInfo info_;

    AVFrame* current_ = nullptr;  // last frame with pts <= requested time
    AVFrame* pending_ = nullptr;  // decoded look-ahead frame (pts > requested time)
    AVFrame* swFrame_ = nullptr;  // downloaded copy of a hardware frame (reused buffer)
    const void* swFramesCtx_ = nullptr;  // surface pool swFrame_'s buffer was sized for
    std::vector<uint8_t> hdrBuffer_;  // 16-bit planar R'G'B' of an HDR frame before tone mapping
    bool eof_ = false;
    ImagePtr cachedImage_;
    int cachedW_ = -1, cachedH_ = -1;
    Ticks cachedPts_ = INT64_MIN;
    int seeks_ = 0, decoded_ = 0;
    Timing timing_;
    Ticks tolerance_ = 0;  // timestamp slack for coarse container time bases
    bool hw_ = false;
};

// Decodes and resamples audio to interleaved float32 at a fixed output rate/layout.
class AudioDecoder {
public:
    AudioDecoder();
    ~AudioDecoder();
    AudioDecoder(const AudioDecoder&) = delete;
    AudioDecoder& operator=(const AudioDecoder&) = delete;

    bool open(const std::string& utf8Path, int outRate, int outChannels, std::string* error = nullptr);
    bool isOpen() const;
    // Fills `frames` sample frames starting at source-local output sample index
    // `startSample` (at outRate). Missing audio is filled with silence.
    void read(int64_t startSample, int frames, float* out);
    int seekCount() const { return seeks_; }
    // Forgets the decoded position and resets the codec: the next read() seeks and decodes
    // exactly like the first read of a newly opened decoder (same samples), without opening
    // and probing the file again.
    void forgetPosition();

private:
    bool openCodec(std::string* error);
    bool seekTo(int64_t sample);
    bool decodeMore();  // appends to fifo_; false at EOF

    AVFormatContext* fmt_ = nullptr;
    AVCodecContext* dec_ = nullptr;
    AVPacket* pkt_ = nullptr;
    AVFrame* frame_ = nullptr;
    SwrContext* swr_ = nullptr;
    int stream_ = -1;
    Ticks origin_ = 0;
    int outRate_ = 48000, outCh_ = 2;
    int inRate_ = 0, inFormat_ = -1;  // resampler input configuration
    AVChannelLayout inLayout_{};
    std::vector<float> fifo_;   // interleaved
    int64_t fifoStart_ = 0;     // sample index of fifo_[0]
    bool positioned_ = false;
    bool eof_ = false;
    int seeks_ = 0;
};

// Time origin shared by video and audio decoders of the same file (ticks).
Ticks mediaTimeOrigin(AVFormatContext* fmt);

}  // namespace vela
