// Proxy media: lower-resolution, video-only copies of source files for faster preview.
//
// A proxy has exactly the source's frame rate, frame count and start: proxy frame n is the
// source frame displayed at local time n / rate, written at presentation time n / rate.
// So the same source-local time shows the same picture in both files, and edits made
// while previewing proxies are frame-identical when exported from the originals.
// Audio is never taken from a proxy (the mixer always reads the original, sample-exact).
//
// Codec plan (LGPL): macOS ProRes 422 Proxy (prores_videotoolbox, else prores_ks);
// elsewhere H.264 with the platform encoder (NVENC / Media Foundation); MPEG-4 Part 2
// (FFmpeg native, high quality) when no H.264 encoder opens. Container: QuickTime (.mov).
#pragma once

#include "vela/core/Model.h"
#include "vela/media/Export.h"

#include <functional>
#include <string>
#include <vector>

namespace vela {

struct ProxyOptions {
    double scale = 0.5;           // of the source's display size (even dimensions, at least 16 px)
    std::string forceEncoder;     // exact FFmpeg encoder (tests); empty = codec plan
    VideoCodec forceCodec = VideoCodec::H264;
    bool useForceCodec = false;   // true: only `forceCodec` is tried
};

struct ProxyResult {
    bool ok = false;
    bool cancelled = false;
    std::string error;
    std::string encoder;   // FFmpeg encoder that wrote the proxy
    int64_t frames = 0;
    int width = 0, height = 0;
    double seconds = 0;    // wall-clock time spent
};

// Codecs tried in order on this platform.
std::vector<VideoCodec> proxyCodecPlan();
// True when a proxy is useful for this asset: online video that is not a still image.
bool proxySupported(const Asset& a);
// "<file stem>-<asset id>-proxy.mov": unique per asset inside one proxies folder.
std::string proxyFileName(const Asset& a);
// Proxy picture size for a source (display orientation, even, >= 16).
void proxySize(const MediaInfo& info, double scale, int* w, int* h);

// Creates the proxy of `srcPath` at `dstPath` (the parent folder is created). The file is
// written under a temporary name and renamed when complete; on failure or cancellation
// (progress returning false) nothing is left behind and an existing `dstPath` is kept.
// progress(fraction 0..1) is called after every frame.
ProxyResult createProxy(const std::string& srcPath, const std::string& dstPath, const ProxyOptions& options = {},
                        const std::function<bool(double)>& progress = {});

}  // namespace vela
