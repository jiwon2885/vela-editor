// Encoding/muxing and sequence export.
//
// Encoder policy (LGPL-only FFmpeg build, see LICENSES.md):
//   H.264 / HEVC : platform encoders only (VideoToolbox on macOS; NVENC, AMF,
//                  Media Foundation on Windows). No x264/x265 (GPL).
//   ProRes       : VideoToolbox on macOS when available, otherwise FFmpeg prores_ks.
//   MPEG-4 Part 2: FFmpeg native, always available (fallback / tests).
// Candidates are tried in order at runtime; the first encoder that opens wins.
#pragma once

#include "vela/core/Model.h"
#include "vela/media/Media.h"

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct AVFormatContext;
struct AVCodecContext;
struct AVStream;
struct AVFrame;
struct AVPacket;
struct SwsContext;

namespace vela {

// ProRes422Proxy is used for proxy media (macOS); exports offer the others.
enum class VideoCodec { H264, HEVC, ProRes422, ProRes422HQ, MPEG4, FFV1, ProRes422Proxy };
enum class AudioCodec { AAC, PCM16, None };

const char* videoCodecName(VideoCodec c);
std::vector<std::string> encoderCandidates(VideoCodec c, bool preferHardware);
// Encoders from the candidate list that can actually be opened on this machine.
std::vector<std::string> availableEncoders(VideoCodec c, int width = 1920, int height = 1080);

struct WriterParams {
    int width = 1920;
    int height = 1080;
    FrameRate frameRate{30, 1};
    VideoCodec codec = VideoCodec::H264;
    bool preferHardware = true;
    int64_t videoBitrate = 0;  // 0 = automatic from resolution and rate
    std::string forceEncoder;  // exact FFmpeg encoder name (optional)
    int rotation = 0;          // display rotation metadata, clockwise degrees (tests, camera-style output)
    int keyframeInterval = 0;  // frames between keyframes (0 = automatic); proxies use short GOPs for scrubbing
    std::string timecode;      // start timecode metadata ("HH:MM:SS:FF"; .mov writes a tmcd track), tests
    AudioCodec audioCodec = AudioCodec::AAC;
    int sampleRate = 48000;
    int channels = 2;
    int64_t audioBitrate = 192000;
};

class MediaWriter {
public:
    MediaWriter();
    ~MediaWriter();
    MediaWriter(const MediaWriter&) = delete;
    MediaWriter& operator=(const MediaWriter&) = delete;

    bool open(const std::string& utf8Path, const WriterParams& p, std::string* error = nullptr);
    // Frames must be written in order; each image is scaled to the output size if needed.
    bool writeVideo(const Image& rgba);
    // The same in two steps, so the conversion can run on other threads: convertVideo()
    // returns `rgba` as an encoder-ready frame (thread-safe after open(); `scaler` belongs to
    // the calling thread; null on failure), writeVideoFrame() encodes such frames in order
    // and frees them.
    AVFrame* convertVideo(const Image& rgba, detail::Scaler& scaler, int threads) const;
    bool writeVideoFrame(AVFrame* frame);
    // Interleaved float samples.
    bool writeAudio(const float* samples, int frames);
    bool finish(std::string* error = nullptr);
    std::string videoEncoderName() const { return encoderName_; }
    int64_t videoFramesWritten() const { return videoFrames_; }

private:
    bool convertInto(const Image& rgba, detail::Scaler& scaler, int threads, AVFrame* out) const;
    bool encodeVideo(AVFrame* f);
    bool encodeAudio(AVFrame* f);
    bool drainPackets(AVCodecContext* ctx, AVStream* st);
    bool flushAudioFifo(bool final);

    AVFormatContext* fmt_ = nullptr;
    AVCodecContext* venc_ = nullptr;
    AVCodecContext* aenc_ = nullptr;
    AVStream* vst_ = nullptr;
    AVStream* ast_ = nullptr;
    AVFrame* vframe_ = nullptr;
    AVFrame* aframe_ = nullptr;
    AVPacket* pkt_ = nullptr;
    std::unique_ptr<detail::Scaler> scaler_;  // RGBA -> encoder format (multi-threaded)
    WriterParams params_;
    std::string encoderName_;
    std::vector<float> audioFifo_;
    int64_t videoFrames_ = 0;
    int64_t audioSamples_ = 0;
    bool headerWritten_ = false;
    bool failed_ = false;
    std::string lastError_;
};

struct ExportSettings {
    std::string path;
    VideoCodec codec = VideoCodec::H264;
    bool preferHardware = true;
    std::string forceEncoder;
    int width = 0;               // 0 = sequence size
    int height = 0;
    FrameRate frameRate{0, 1};   // num 0 = sequence rate
    int64_t videoBitrate = 0;    // 0 = automatic
    AudioCodec audioCodec = AudioCodec::AAC;
    int64_t audioBitrate = 192000;
    // Optional sub-range of the sequence (duration 0 = whole sequence).
    TimeRange range{0, 0};
};

struct ExportResult {
    bool ok = false;
    bool cancelled = false;
    std::string error;
    std::string encoder;
    int64_t frames = 0;
    double seconds = 0;   // wall-clock time spent
};

// progress(fraction 0..1) is called after every frame; return false to cancel.
// On failure or cancellation the partial output file is deleted.
ExportResult exportSequence(const Project& project, const Sequence& seq, const ExportSettings& settings,
                            const std::function<bool(double)>& progress = {});

}  // namespace vela
