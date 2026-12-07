// Timeline rendering shared by preview and export (same code path => same result).
//
// Each consumer (playback thread, scrubber, exporter, thumbnailer) owns its own
// renderer instance; instances are not thread-safe but hold bounded decoder pools.
#pragma once

#include "vela/core/Model.h"
#include "vela/core/Timeline.h"
#include "vela/media/Media.h"

#include <deque>
#include <functional>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <unordered_map>
#include <vector>

namespace vela {

// 2D placement of a clip picture: scale about the frame centre, position in normalised
// frame units (+y up), rotation in degrees (counter-clockwise), opacity 0..1, and the
// blend mode used against the destination.
struct Transform2D {
    double scale = 1.0;
    double x = 0.0;
    double y = 0.0;
    double rotationDeg = 0.0;
    double opacity = 1.0;
    BlendMode blend = BlendMode::Normal;
};

// Titles are drawn by a host-provided text rasterizer (the app/CLI install a Qt-based
// one) so this library stays free of UI toolkits. It returns a w x h RGBA image with
// alpha and must be thread-safe. Without one, title clips render as transparent.
// `visibleChars` (typewriter animation) is the number of characters to draw, counted as
// titleCharacterCount does, in text order; -1 draws everything. The layout is always that
// of the full text, so revealed characters never move.
using TitleRasterizer = std::function<ImagePtr(const TitleSettings&, int w, int h, int visibleChars)>;
void setTitleRasterizer(TitleRasterizer r);
bool hasTitleRasterizer();

// Characters of a title for the typewriter animation: Unicode code points of the UTF-8
// text, line breaks ('\n', '\r') not counted.
int titleCharacterCount(const std::string& utf8Text);

// Title in/out animation at `sinceStart` (clip-local time minus Clip::start) of a title
// clip lasting `duration`. In progress p = sinceStart / animInDuration and out progress
// q = (duration - sinceStart) / animOutDuration (both clamped to 0..1; a zero duration
// means no animation); e(p) = 1 - (1 - p)^3 (ease-out):
//   Fade        opacity * p
//   Slide Up    opacity * p, moves up into place from 0.2 frame heights below (out: up)
//   Slide Left  opacity * p, moves left into place from 0.3 frame widths right (out: left)
//   Scale       opacity * p, scale 0.3 + 0.7 e(p) about the title's anchor
//   Typewriter  floor(p * characters) characters visible (out: the same with q)
struct TitleAnimationState {
    double opacity = 1.0;
    double scale = 1.0;       // about the title anchor (TitleSettings::x/y)
    double dx = 0.0, dy = 0.0;  // offset in normalised frame units (+y up)
    int visibleChars = -1;    // -1 = all
};
TitleAnimationState titleAnimationAt(const TitleSettings& t, Ticks sinceStart, Ticks duration);

// Cumulative time spent in FrameRenderer::render (profiling; a few clock reads per clip).
struct RenderStats {
    uint64_t frames = 0;
    double totalMs = 0;       // whole render() calls
    double setupMs = 0;       // output allocation/clear and layer collection
    double decodeMs = 0;      // decoder frameAt (decode + colour conversion/scaling), titles
    double effectsMs = 0;     // copy for effects + applyEffects
    double compositeMs = 0;   // compositeTransformed of clips and transition results
    double transitionMs = 0;  // transition canvases and mixing (excludes the drawClip work inside)
    uint64_t decoderOpens = 0;  // video decoders opened (each probes and opens the file)
};

class FrameRenderer {
public:
    explicit FrameRenderer(size_t maxDecoders = 6);
    ~FrameRenderer();

    // Composite of all visible video at timeline time t, output size w x h (RGBA).
    // Clips are drawn in lane order (lowest first); the primary storyline is lane 0.
    // Applies retiming, effects, keyframed transforms, blend modes, transitions and titles.
    // Compound clips render their definition's storyline at the clip's local time onto a
    // transparent canvas (nesting limited to kMaxCompoundDepth), then get the clip's own
    // effects and transform like any other picture. Multicam clips show their active
    // video angle at multicam time (the clip's local time) minus the angle's sync offset.
    // The result is immutable and may be shared with the decoder's cache (a lone full-frame
    // clip); its pts is then the media time.
    ImagePtr render(const Project& project, const Sequence& seq, Ticks t, int w, int h);
    void clear();
    size_t decoderCount() const { return pool_.size(); }

    // Preview only (export never enables it): decode video from Asset::proxyPath when it is
    // set and opens, otherwise from the original. Proxies have the original's frame rate,
    // frame count and start (vela/media/Proxy.h), so a local time shows the same frame.
    // A proxy that cannot be opened (missing, damaged) falls back to the original; it is
    // retried after a while, so a recreated proxy is picked up.
    void setUseProxies(bool on) { useProxies_ = on; }
    bool useProxies() const { return useProxies_; }
    // Open decoders reading proxy files (diagnostics and tests).
    size_t proxyDecoderCount() const;
    // Profiling counters since construction or the last resetStats().
    const RenderStats& stats() const { return stats_; }
    void resetStats() { stats_ = {}; }

private:
    struct Entry {
        ObjectId assetId = 0;
        std::string path;   // file this decoder reads (original or proxy)
        bool proxy = false;
        std::unique_ptr<VideoDecoder> decoder;
        Ticks lastSourceTime = INT64_MIN;
        uint64_t lastUse = 0;
        uint64_t frameStamp = 0;  // render() call that last used it
    };
    struct TitleEntry {
        TitleSettings settings;
        int w = 0, h = 0;
        int visibleChars = -1;
        ImagePtr image;
    };
    VideoDecoder* acquire(const Asset& asset, Ticks sourceTime);
    VideoDecoder* acquireFile(const Asset& asset, const std::string& path, bool proxy, Ticks sourceTime);
    ImagePtr titleImage(const TitleSettings& t, int w, int h, int visibleChars);
    void drawClip(Image& canvas, const Project& project, const Clip& c, Ticks local, double weight, int depth);
    // Composites every visible clip of `seq` at t over `out` (compound clips recurse).
    void renderInto(Image& out, const Project& project, const Sequence& seq, Ticks t, int depth);
    // The decoded picture itself when it alone is the frame (see render()), else null.
    ImagePtr directFrame(const Project& project, const Sequence& seq, Ticks t, int w, int h);

    std::list<Entry> pool_;
    // Clips of the current top-level frame per video asset (decoder sharing, acquireFile);
    // unknown when a compound clip is visible (its contents are resolved while drawing).
    std::unordered_map<ObjectId, int> frameAssetUses_;
    bool frameUsesUnknown_ = false;
    std::vector<TitleEntry> titleCache_;
    size_t max_;
    uint64_t clock_ = 0;
    uint64_t frame_ = 0;
    bool useProxies_ = false;
    std::unordered_map<std::string, uint64_t> badProxies_;  // proxy path -> render call to retry at
    RenderStats stats_;
    std::shared_ptr<detail::ImagePool> outputs_;  // recycled output frames (bounded)
    struct Scratch {
        Image effect;  // copy of a decoded frame that effects modify
        Image a, b;    // transition sides
    };
    std::vector<Scratch> scratch_;  // per compound nesting level (renderInto recursion)
};

class AudioFxChain;
class TimeStretcher;

// True when the mixer plays the clip's audio through the pitch-preserving time-stretcher
// (Clip::preservePitch on a forward retime: a constant speed other than 100 %, or a speed
// ramp with a segment that is neither 100 % nor a hold). Reverse, freeze frames, 100 %
// and preservePitch off use linear resampling (pitch follows the speed).
bool usesPitchPreservingRetime(const Clip& c);

class AudioMixer {
public:
    explicit AudioMixer(int sampleRate = 48000, int channels = 2, size_t maxDecoders = 8);
    ~AudioMixer();

    // Mixes timeline audio for samples [startSample, startSample + frames) into `out`
    // (interleaved float, `channels` wide). Output is overwritten, not accumulated.
    // Per clip: decode + retime -> audio effects (Clip::audioEffects) -> volume (incl.
    // keyframes), fades and transition crossfades. Master bus: optional peak limiter at
    // -1 dBFS (Sequence::masterLimiter), then a hard clip to [-1, 1].
    //
    // Audio effects and the master limiter keep state between calls. Consecutive calls
    // (startSample == previous end) continue that state, so the output does not depend on
    // the chunk size. Any other start (a seek) resets it; a clip's effect chain is then
    // primed with up to ~1.2 s of preceding clip audio so it settles to the same output
    // as uninterrupted rendering. Effect latency (noise reduction) is compensated by
    // reading the clip that many samples ahead: output stays sample-aligned.
    //
    // Pitch-preserving retime (usesPitchPreservingRetime): output sample t of a clip is
    // WSOLA-stretched audio centred on media time mediaTime(local(t)) (bounded deviation,
    // no drift; see TimeStretch.h). The stretcher state continues across consecutive calls
    // (chunk-size independent); any other start re-anchors it at that position, so a seek
    // gives the same positions and spectrum but may splice at different points than
    // uninterrupted playback (not bit-identical). Holds in ramps stay silent.
    void mix(const Project& project, const Sequence& seq, int64_t startSample, int frames, float* out);
    int sampleRate() const { return rate_; }
    int channels() const { return ch_; }
    void clear();
    size_t effectChainCount() const { return fx_.size(); }
    size_t stretchCount() const { return stretch_.size(); }
    // Decoders opened for pitch-preserved clips so far (tests, diagnostics).
    uint64_t stretchDecoderOpens() const { return stretchOpens_; }
    // Random-access callers (shuttle scrub grains) may cap the pre-roll used to prime clip
    // effect chains after a seek (samples; -1 = the chain's full pre-roll, the default).
    void setPrerollLimit(int frames) { prerollLimit_ = frames; }

private:
    struct Entry {
        ObjectId assetId = 0;
        std::unique_ptr<AudioDecoder> decoder;
        int64_t nextSample = INT64_MIN;
        uint64_t lastUse = 0;
        uint64_t callStamp = 0;
    };
    struct FxEntry {
        std::unique_ptr<AudioFxChain> chain;
        int64_t nextSample = INT64_MIN;  // timeline sample that continues the stream
        Ticks nextLocal = INT64_MIN;     // clip-local time of that sample
        uint64_t lastCall = 0;
    };
    // Pitch-preserving retime state per clip instance: the stretcher and its own decoder
    // (the stretcher reads the media as one continuous stream).
    struct StretchEntry {
        std::unique_ptr<TimeStretcher> stretcher;
        std::unique_ptr<AudioDecoder> decoder;
        ObjectId assetId = 0;
        Ticks anchorLocal = 0;           // clip-local time of the stretcher's output sample 0
        Ticks nextLocal = INT64_MIN;     // clip-local time that continues the stream
        uint64_t lastCall = 0;
    };
    AudioDecoder* acquire(const Asset& asset, int64_t sourceSample);
    void readClip(const Asset& asset, const Clip& c, uint64_t key, Ticks local0, int n, float* out);
    void readRamp(const Asset& asset, const Clip& c, Ticks local0, int n, float* out);  // speed ramps
    void readStretched(const Asset& asset, const Clip& c, uint64_t key, Ticks local0, int n, float* out);
    // A clip's own audio for local times from local0: decoded media, or the mix of a
    // compound clip's contents (recursive, `key` identifies this instance).
    void readSource(const Project& project, const Clip& c, uint64_t key, Ticks local0, int n, float* out, int depth);
    // readSource followed by the clip's audio effects (state per instance key, see mix()).
    void readClipWithEffects(const Project& project, const Clip& c, uint64_t key, int64_t fromSample, Ticks local0,
                             Ticks streamBegin, int n, float* out, int depth);
    // Adds the audio of `seq` for its samples [startSample, +frames) to `out` (no master
    // bus). `instance` is 0 at the top level, else the key of the compound instance.
    void mixSequence(const Project& project, const Sequence& seq, int64_t startSample, int frames, float* out,
                     int depth, uint64_t instance);
    void masterLimit(int64_t startSample, int frames, float* out);

    int rate_, ch_;
    size_t max_;
    std::list<Entry> pool_;
    std::vector<float> scratch2_;
    struct LevelBuffers {
        std::vector<float> clip, fx;  // per nesting level: compound mixing recurses
    };
    std::vector<LevelBuffers> levels_;
    std::unordered_map<uint64_t, FxEntry> fx_;  // key: clip id (top level) or instance path hash
    std::unordered_map<uint64_t, StretchEntry> stretch_;  // same keys
    // Decoders of stretch entries that ended (their clip was not rendered), kept for the next
    // pitch-preserved clip of the same file: a cut to another clip of the same recording
    // reuses one instead of opening the file again (bounded, oldest dropped first).
    std::deque<std::pair<ObjectId, std::unique_ptr<AudioDecoder>>> spareDecoders_;
    static constexpr size_t kMaxSpareDecoders = 4;
    uint64_t stretchOpens_ = 0;
    int prerollLimit_ = -1;
    double limiterEnv_ = 0;
    int64_t limiterNext_ = INT64_MIN;
    uint64_t clock_ = 0;
    uint64_t call_ = 0;
};

// Blends `src` over `dst` with a transform. The source is assumed already fitted to the
// destination; `magnify` (>1) enlarges it further (clip scale above 100 %). Both images
// use straight (non-premultiplied) alpha; `dst` may be transparent (compound canvases):
// the result is the exact straight-alpha "source over" (with the blend mode applied
// against the backdrop as in the W3C compositing spec).
void compositeTransformed(Image& dst, const Image& src, const Transform2D& tr, double magnify = 1.0);
// Convenience: transform taken from static clip settings (scale is NOT applied; the
// caller decodes at the fitted size and passes the remaining factor as `magnify`).
void compositeOver(Image& dst, const Image& src, const ClipSettings& s, double magnify = 1.0);

}  // namespace vela
