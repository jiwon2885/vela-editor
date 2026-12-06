#include "vela/media/Proxy.h"

#include "vela/core/ProjectIO.h"
#include "vela/media/Media.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>

namespace vela {

namespace fs = std::filesystem;

std::vector<VideoCodec> proxyCodecPlan() {
#if defined(__APPLE__)
    return {VideoCodec::ProRes422Proxy, VideoCodec::H264, VideoCodec::MPEG4};
#else
    return {VideoCodec::H264, VideoCodec::MPEG4};
#endif
}

bool proxySupported(const Asset& a) { return a.online && a.info.hasVideo && !a.info.isStill && a.info.duration > 0; }

std::string proxyFileName(const Asset& a) {
    std::string stem = pathToUtf8(pathFromUtf8(a.path).stem());
    if (stem.empty()) stem = "media";
    // Keep names short and portable: replace characters some file systems reject.
    for (char& c : stem)
        if (c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
    if (stem.size() > 80) stem.resize(80);
    return stem + "-" + std::to_string(a.id) + "-proxy.mov";
}

void proxySize(const MediaInfo& info, double scale, int* w, int* h) {
    double dw = info.width, dh = info.height;
    const bool quarter = info.rotation == 90 || info.rotation == 270;
    if (info.sampleAspect.num > 0 && info.sampleAspect.den > 0 && info.sampleAspect.num != info.sampleAspect.den) {
        // Square pixels in the proxy: apply the sample aspect to the coded width.
        const double sar = double(info.sampleAspect.num) / double(info.sampleAspect.den);
        (quarter ? dh : dw) *= sar;
    }
    scale = std::clamp(scale, 0.05, 1.0);
    *w = std::max(16, int(std::lround(dw * scale)) & ~1);
    *h = std::max(16, int(std::lround(dh * scale)) & ~1);
}

ProxyResult createProxy(const std::string& srcPath, const std::string& dstPath, const ProxyOptions& options,
                        const std::function<bool(double)>& progress) {
    initMediaLibrary();
    ProxyResult r;
    const auto t0 = std::chrono::steady_clock::now();
    const fs::path outPath = pathFromUtf8(dstPath);
    fs::path tmpPath = outPath;
    tmpPath.replace_filename(outPath.stem().u8string() + u8".vela-partial" + outPath.extension().u8string());
    std::error_code ec;
    if (outPath.has_parent_path()) fs::create_directories(outPath.parent_path(), ec);

    try {
        VideoDecoder dec;
        std::string err;
        if (!dec.open(srcPath, &err, /*hardware=*/true)) {
            r.error = err.empty() ? "Cannot open " + srcPath : err;
            return r;
        }
        const MediaInfo& info = dec.info();
        if (info.isStill || info.duration <= 0) {
            r.error = "Still images do not need proxy media";
            return r;
        }
        const FrameRate rate = info.frameRate;
        if (!rate.valid()) {
            r.error = "Unknown frame rate";
            return r;
        }
        // Every frame whose display time starts inside the source's duration.
        const int64_t total = std::max<int64_t>(1, mulDivFloor(info.duration + rate.frameDuration() - 1, rate.num,
                                                               kTicksPerSecond * rate.den));
        proxySize(info, options.scale, &r.width, &r.height);

        WriterParams p;
        p.width = r.width;
        p.height = r.height;
        p.frameRate = rate;
        p.audioCodec = AudioCodec::None;  // audio always plays from the original
        p.forceEncoder = options.forceEncoder;
        p.keyframeInterval = std::max(1, int(std::lround(rate.toDouble() / 2)));  // ~0.5 s GOP: fast scrubbing
        std::unique_ptr<MediaWriter> writer;
        std::string errors;
        const std::vector<VideoCodec> plan =
            options.useForceCodec ? std::vector<VideoCodec>{options.forceCodec} : proxyCodecPlan();
        for (VideoCodec c : plan) {
            p.codec = c;
            // MPEG-4 Part 2 at a high quality (qscale 2 is set by the writer for this codec).
            auto w = std::make_unique<MediaWriter>();
            std::string e;
            if (w->open(pathToUtf8(tmpPath), p, &e)) {
                writer = std::move(w);
                break;
            }
            w.reset();
            fs::remove(tmpPath, ec);
            errors += e + "; ";
        }
        if (!writer) {
            r.error = "No encoder could write the proxy (" + errors + ")";
            return r;
        }
        r.encoder = writer->videoEncoderName();
        bool ok = true;
        for (int64_t n = 0; n < total && ok; ++n) {
            ImagePtr img = dec.frameAt(rate.frameToTicks(n), r.width, r.height);
            ok = img && writer->writeVideo(*img);
            if (!ok && !img) err = "Cannot decode frame " + std::to_string(n);
            r.frames = n + 1;
            if (ok && progress && !progress(double(n + 1) / double(total))) {
                r.cancelled = true;
                break;
            }
        }
        if (!ok) {
            std::string e;
            writer->finish(&e);
            r.error = !err.empty() ? err : (e.empty() ? "Encoding failed" : e);
        } else if (!r.cancelled) {
            r.ok = writer->finish(&r.error);
        }
    } catch (const std::exception& e) {  // e.g. std::bad_alloc
        r.ok = false;
        r.error = std::string("Proxy creation failed: ") + e.what();
    }
    // The writer is closed here (scope above), so the file can be renamed or removed.
    if (r.ok) {
        fs::rename(tmpPath, outPath, ec);
        if (ec) {  // Windows: rename onto an existing file can fail; replace explicitly
            fs::remove(outPath, ec);
            fs::rename(tmpPath, outPath, ec);
        }
        if (ec) {
            r.ok = false;
            r.error = "Cannot write " + dstPath + ": " + ec.message();
        }
    }
    if (!r.ok) fs::remove(tmpPath, ec);
    r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return r;
}

}  // namespace vela
