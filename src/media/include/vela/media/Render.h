// Timeline rendering shared by preview and export (same code path => same result).
//
// Each consumer (playback thread, scrubber, exporter, thumbnailer) owns its own
// renderer instance; instances are not thread-safe but hold bounded decoder pools.
#pragma once

#include "vela/core/Model.h"
#include "vela/core/Timeline.h"
#include "vela/media/Media.h"

#include <list>
#include <memory>

namespace vela {

class FrameRenderer {
public:
    explicit FrameRenderer(size_t maxDecoders = 6);
    ~FrameRenderer();

    // Composite of all visible video at timeline time t, output size w x h (RGBA).
    // Clips are drawn in lane order (lowest first); the primary storyline is lane 0.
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
    VideoDecoder* acquire(const Asset& asset, Ticks sourceTime);

    std::list<Entry> pool_;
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

    int rate_, ch_;
    size_t max_;
    std::list<Entry> pool_;
    std::vector<float> scratch_;
    uint64_t clock_ = 0;
    uint64_t call_ = 0;
};

// Blends `src` over `dst` with the clip's transform (scale/position/opacity).
// The source is fitted (aspect preserved) into the destination before the transform.
// magnify (>1) enlarges the fitted source further (clip scale above 100%).
void compositeOver(Image& dst, const Image& src, const ClipSettings& s, double magnify = 1.0);

}  // namespace vela
