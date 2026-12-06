// Timeline rendering shared by preview and export (same code path => same result).
//
// Each consumer (playback thread, scrubber, exporter, thumbnailer) owns its own
// renderer instance; instances are not thread-safe but hold bounded decoder pools.
#pragma once

#include "vela/core/Model.h"
#include "vela/core/Timeline.h"
#include "vela/media/Media.h"

#include <functional>
#include <list>
#include <memory>
#include <optional>
#include <vector>

namespace vela {

// 2D placement of a clip picture: scale about the frame centre, position in normalised
// frame units (+y up), rotation in degrees (counter-clockwise), opacity 0..1.
struct Transform2D {
    double scale = 1.0;
    double x = 0.0;
    double y = 0.0;
    double rotationDeg = 0.0;
    double opacity = 1.0;
};

// Titles are drawn by a host-provided text rasterizer (the app/CLI install a Qt-based
// one) so this library stays free of UI toolkits. It returns a w x h RGBA image with
// alpha and must be thread-safe. Without one, title clips render as transparent.
using TitleRasterizer = std::function<ImagePtr(const TitleSettings&, int w, int h)>;
void setTitleRasterizer(TitleRasterizer r);
bool hasTitleRasterizer();

class FrameRenderer {
public:
    explicit FrameRenderer(size_t maxDecoders = 6);
    ~FrameRenderer();

    // Composite of all visible video at timeline time t, output size w x h (RGBA).
    // Clips are drawn in lane order (lowest first); the primary storyline is lane 0.
    // Applies retiming, effects, keyframed transforms, transitions and titles.
    ImagePtr render(const Project& project, const Sequence& seq, Ticks t, int w, int h);
    void clear();
    size_t decoderCount() const { return pool_.size(); }

private:
    struct Entry {
        ObjectId assetId = 0;
        std::unique_ptr<VideoDecoder> decoder;
        Ticks lastSourceTime = INT64_MIN;
        uint64_t lastUse = 0;
        uint64_t frameStamp = 0;  // render() call that last used it
    };
    struct TitleEntry {
        TitleSettings settings;
        int w = 0, h = 0;
        ImagePtr image;
    };
    VideoDecoder* acquire(const Asset& asset, Ticks sourceTime);
    ImagePtr titleImage(const TitleSettings& t, int w, int h);
    void drawClip(Image& canvas, const Project& project, const Clip& c, Ticks local, double weight);

    std::list<Entry> pool_;
    std::vector<TitleEntry> titleCache_;
    size_t max_;
    uint64_t clock_ = 0;
    uint64_t frame_ = 0;
};

class AudioMixer {
public:
    explicit AudioMixer(int sampleRate = 48000, int channels = 2, size_t maxDecoders = 8);
    ~AudioMixer();

    // Mixes timeline audio for samples [startSample, startSample + frames) into `out`
    // (interleaved float, `channels` wide). Output is overwritten, not accumulated.
    // Applies volume (incl. keyframes), fades, transitions (equal-power) and retiming.
    void mix(const Project& project, const Sequence& seq, int64_t startSample, int frames, float* out);
    int sampleRate() const { return rate_; }
    int channels() const { return ch_; }
    void clear();

private:
    struct Entry {
        ObjectId assetId = 0;
        std::unique_ptr<AudioDecoder> decoder;
        int64_t nextSample = INT64_MIN;
        uint64_t lastUse = 0;
        uint64_t callStamp = 0;
    };
    AudioDecoder* acquire(const Asset& asset, int64_t sourceSample);
    void readClip(const Asset& asset, const Clip& c, Ticks local0, int n, float* out);

    int rate_, ch_;
    size_t max_;
    std::list<Entry> pool_;
    std::vector<float> scratch_, scratch2_;
    uint64_t clock_ = 0;
    uint64_t call_ = 0;
};

// Blends `src` over `dst` with a transform. The source is assumed already fitted to the
// destination; `magnify` (>1) enlarges it further (clip scale above 100 %).
void compositeTransformed(Image& dst, const Image& src, const Transform2D& tr, double magnify = 1.0);
// Convenience: transform taken from static clip settings (scale is NOT applied; the
// caller decodes at the fitted size and passes the remaining factor as `magnify`).
void compositeOver(Image& dst, const Image& src, const ClipSettings& s, double magnify = 1.0);

}  // namespace vela
