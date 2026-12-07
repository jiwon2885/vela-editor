// Real-time playback and scrubbing.
//
// Threads:
//  * video worker  - renders frames (scrub requests coalesce: latest wins; during
//                    playback it renders ahead into a bounded queue)
//  * audio worker  - mixes timeline audio into a bounded ring buffer
//  * main thread   - QAudioSink pulls from the ring buffer; a timer reads the audio
//                    clock and presents the matching video frame (late frames drop)
// Without an audio device the clock falls back to a monotonic timer; the audio worker
// still mixes (the ring is drained at the wall-clock rate) so level meters keep working.
//
// Speeds other than 1x (J/K/L shuttle, setRate) are audible (media/TransportAudio.h):
// 0 < rate <= 4 plays the timeline time-stretched (normal pitch), faster forward speeds
// play short pitch-correct grains from the current position, reverse plays reversed
// grains (exactly the reversed audio at -1x). The device consumes output samples at 1x
// while the timeline advances at `rate`, so the clock is
//   position = play start + rate x (output time heard by the device),
// with the same buffer compensation and smoothing as at 1x (heardTicks()).
//
// Level meters: the audio worker measures every block it hands to the device (peak, sum
// of squares per channel, tagged with its output sample). A 30 Hz timer reports the
// blocks that have been *heard* by now (after the ring and device buffers), so the
// meters move with the sound, not ahead of it, at any playback speed.
#pragma once

#include "Document.h"

#include "vela/media/Render.h"

#include <QElapsedTimer>
#include <QImage>
#include <QObject>
#include <QTimer>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

class QAudioSink;
class QIODevice;

namespace vela {

class AudioRing;

// Levels of the audio being heard, dBFS (kMeterFloorDb when silent). Stereo.
struct AudioLevels {
    double peakDb[2];  // max |sample| since the previous report
    double rmsDb[2];   // RMS over the last 300 ms
};
inline constexpr double kMeterFloorDb = -120.0;

// Playback measurements since the last play() or resetStats() (benchmarks, diagnostics).
struct PlaybackStats {
    int presented = 0;          // frames handed to the viewer while playing
    int dropped = 0;            // frames skipped (rendered too late, or never rendered in time)
    int intervals = 0;          // presented-frame intervals measured
    double intervalSumMs = 0;   // wall-clock time between consecutive presented frames
    double intervalMaxMs = 0;
    int longIntervals = 0;      // intervals longer than 1.5 frame durations (visible stutter)
    int rendered = 0;           // frames rendered by the video worker for playback
    double renderSumMs = 0;     // FrameRenderer::render + QImage wrap, per frame
    double renderMaxMs = 0;
    int ticks = 0;              // presentation timer ticks
    int clockSteps = 0;         // ticks on which the playback clock advanced
    double clockStepMaxMs = 0;  // largest single advance of the clock between ticks
    int clockStepsOverFrame = 0;  // advances longer than one frame (each can drop a frame)
    int queueEmptyTicks = 0;    // ticks with no rendered frame waiting (renderer behind)
    double minPlayScale = 1.0;  // lowest adaptive playback resolution used (1 = preview size)
};

class PlaybackEngine : public QObject {
    Q_OBJECT
public:
    explicit PlaybackEngine(QObject* parent = nullptr);
    ~PlaybackEngine() override;

    void setSnapshot(SnapshotPtr s);
    void setPreviewSize(int w, int h);  // render resolution for the viewer
    // Adaptive playback resolution (default on): when frames take longer to render than the
    // frame rate allows (4K/60p, HDR, effects), playback renders at a lower resolution until it
    // keeps up, and steps back up when there is headroom. Paused and skimmed frames always use
    // the full preview size. Like Final Cut Pro's "Better Performance", but only when needed.
    void setAdaptiveResolution(bool on) { adaptive_ = on; }
    double playScale() const { return playScale_.load(); }
    // Proxy preview: video is decoded from Asset::proxyPath where available (missing proxies
    // fall back to the original). Audio and export always use the originals.
    void setUseProxies(bool on);
    bool useProxies() const { return useProxies_.load(); }

    void seek(Ticks t);  // stops playback if needed is NOT implied; keeps state
    void play();
    void pause();
    void togglePlay() {
        if (isPlaying()) return pause();
        rate_ = 1.0;
        play();
    }
    // Playback speed: 1 = normal; 0 < rate <= 4 time-stretched audio at normal pitch; faster
    // forward speeds play scrub grains; negative = reverse (reversed grains).
    void setRate(double rate);
    void shuttle(int direction);  // J (-1) / L (+1) semantics
    double rate() const { return rate_; }
    // Skimming: show the frame at t without moving the playhead; endPreview() restores it.
    void preview(Ticks t);
    void endPreview();
    bool isPlaying() const { return playing_; }
    Ticks position() const { return position_; }
    // While playing: the time of the frame on screen (the last presented frame; before the
    // first one, the play start). position() is the smoothed clock, which runs up to a frame
    // ahead of the picture. When stopped, position().
    Ticks presentedTime() const { return playing_ ? presented_ : position_; }
    int droppedFrames() const { return dropped_; }
    PlaybackStats stats();
    void resetStats();
    bool hasAudioOutput() const { return audioOk_; }
    // Latest meter reading (also emitted as levelsChanged at ~30 Hz while playing and for
    // ~2 s after stopping, so meters fall back to silence).
    AudioLevels levels() const { return levels_; }

signals:
    void frameReady(const QImage& image, qint64 time);
    void positionChanged(qint64 time);
    void playingChanged(bool playing);
    void rateChanged(double rate);
    void levelsChanged(double peakLeftDb, double peakRightDb, double rmsLeftDb, double rmsRightDb);

private:
    struct Frame {
        Ticks time;
        int64_t index;
        QImage image;
    };
    void videoLoop();
    void adaptPlayScale(double renderMs, double budgetMs);  // video worker
    void audioLoop();
    void onTick();
    Ticks clockNow() const;
    Ticks heardTicks() const;  // output (device) time heard since the play session started
    void startAudio(Ticks from);
    void stopAudio();
    void stopWorkersPlayback();
    void deliverScrubFrame(QImage img, Ticks t);
    void onMeterTick();
    void pushMeterBlocks(int64_t startSample, const float* buf, int frames);

    // shared state (guarded by mutex_)
    std::mutex mutex_;
    std::condition_variable cv_;
    SnapshotPtr snapshot_;
    int previewW_ = 960, previewH_ = 540;
    std::atomic<bool> adaptive_{true};
    std::atomic<double> playScale_{1.0};  // adaptive playback scale (video worker)
    double renderEmaMs_ = 0;              // video worker: smoothed playback render time
    int framesAtScale_ = 0;               // video worker: frames rendered since the last scale change
    double shuttleFps_ = 60.0;            // frames rendered per second while shuttling (> 1x); guarded by mutex_
    uint64_t shuttleGen_ = UINT64_MAX;    // video worker: play session shuttleFps_ belongs to
    std::atomic<bool> useProxies_{false};
    bool quit_ = false;
    bool scrubPending_ = false;
    Ticks scrubTime_ = 0;
    uint64_t generation_ = 0;     // bumps on every seek/play/pause/edit (video)
    uint64_t audioEpoch_ = 0;     // bumps when a play session starts (audio)
    int64_t nextRenderIndex_ = 0; // playback: next frame index to render
    int64_t playStartIndex_ = 0;
    std::deque<Frame> queue_;
    static constexpr size_t kMaxQueue = 8;
    static constexpr double kMinAdaptivePixels = 640.0 * 360.0;  // adaptive resolution never goes below
    static constexpr double kMaxShuttleFps = 60.0;
    static constexpr double kMinShuttleFps = 8.0;  // frames rendered per second above 1x (display rate)

    std::thread videoThread_, audioThread_;
    std::unique_ptr<AudioRing> ring_;
    QAudioSink* sink_ = nullptr;
    QIODevice* sinkDevice_ = nullptr;
    bool audioOk_ = false;

    QTimer tick_;
    QElapsedTimer wallClock_;
    std::atomic<bool> playing_{false};
    double rate_ = 1.0;
    double playRate_ = 1.0;  // rate of the current play session (written under mutex_)
    std::atomic<int> direction_{1};
    bool renderExhausted_ = false;  // guarded by mutex_
    Ticks playStart_ = 0;
    Ticks position_ = 0;
    Ticks presented_ = 0;  // main thread: time of the last presented frame while playing
    std::atomic<int> dropped_{0};
    std::atomic<Ticks> clockShared_{0};  // latest clock, read by the video worker
    // Measurements (render fields guarded by mutex_; presentation fields main thread only).
    PlaybackStats stats_;
    QElapsedTimer presentClock_;
    qint64 lastPresentNs_ = -1;
    Ticks lastTickClock_ = INT64_MIN;
    qint64 lastPositionNs_ = 0;  // presentClock_ time of the last positionChanged while playing
    // Audio clock smoothing (main thread, see clockNow): last distinct audio position, the
    // wall time it was seen, the last step size, and the last value returned.
    mutable Ticks smoothAudio_ = INT64_MIN;
    mutable qint64 smoothAudioNs_ = 0;
    mutable Ticks smoothStep_ = 0;
    mutable Ticks smoothLast_ = INT64_MIN;
    mutable qint64 smoothLastNs_ = 0;  // wall time of smoothLast_

    // Level metering (blocks written by the audio worker, read by the main thread).
    struct MeterBlock {
        int64_t end = 0;  // output sample (since the play start) after the block
        int frames = 0;
        float peak[2] = {0, 0};
        double sumSq[2] = {0, 0};
    };
    std::mutex meterMutex_;
    std::deque<MeterBlock> meterBlocks_;  // guarded by meterMutex_, bounded
    int64_t meterReported_ = 0;           // main thread: end of the last block counted for peaks
    QTimer meterTimer_;
    int meterIdleTicks_ = 0;
    AudioLevels levels_{{kMeterFloorDb, kMeterFloorDb}, {kMeterFloorDb, kMeterFloorDb}};
};

}  // namespace vela
