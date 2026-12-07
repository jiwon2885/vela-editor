#include "Playback.h"

#include "vela/media/TransportAudio.h"

#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QMediaDevices>
#include <QMetaObject>

#include <algorithm>
#include <iterator>
#include <cmath>
#include <cstring>

namespace vela {

namespace {

constexpr int kRate = 48000;
constexpr int kChannels = 2;
constexpr int kAheadFrames = kRate / 4;  // keep ~250 ms of mixed audio ready
constexpr int kChunk = 1024;
constexpr int kMeterBlock = 256;               // frames per meter block (~5 ms)
constexpr int kMeterRmsWindow = kRate * 3 / 10;  // 300 ms
constexpr size_t kMaxMeterBlocks = 2048;       // ~11 s of blocks: bounded even if nobody reads

double toDb(double v) { return v > 0 ? std::max(kMeterFloorDb, 20.0 * std::log10(v)) : kMeterFloorDb; }

QImage toQImage(const ImagePtr& img) {
    if (!img) return {};
    auto* keep = new ImagePtr(img);
    return QImage(const_cast<uchar*>(img->pixels.data()), img->width, img->height, img->width * 4,
                  QImage::Format_RGBA8888, [](void* p) { delete static_cast<ImagePtr*>(p); }, keep);
}

}  // namespace

// Pull-mode audio device backed by a mutex-protected FIFO of float samples.
class AudioRing : public QIODevice {
public:
    explicit AudioRing(bool int16) : int16_(int16) {}
    void clear() {
        std::lock_guard l(m_);
        data_.clear();
    }
    size_t framesBuffered() {
        std::lock_guard l(m_);
        return data_.size() / kChannels;
    }
    void push(const float* s, size_t frames) {
        std::lock_guard l(m_);
        data_.insert(data_.end(), s, s + frames * kChannels);
    }
    // Real (non-padding) sample frames handed to the device: the basis of the clock.
    int64_t consumedFrames() const { return consumed_.load(); }
    // Without an output device: drop samples up to `total` consumed frames (wall clock).
    void discardTo(int64_t total) {
        std::lock_guard l(m_);
        const int64_t n = std::min<int64_t>(total - consumed_.load(), int64_t(data_.size() / kChannels));
        if (n <= 0) return;
        data_.erase(data_.begin(), data_.begin() + std::ptrdiff_t(n * kChannels));
        consumed_ += n;
    }
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return 4096 + QIODevice::bytesAvailable(); }

protected:
    qint64 readData(char* out, qint64 maxlen) override {
        const qint64 sampleBytes = int16_ ? 2 : 4;
        qint64 samples = maxlen / sampleBytes;
        samples -= samples % kChannels;
        std::lock_guard l(m_);
        qint64 have = std::min<qint64>(samples, qint64(data_.size()));
        if (int16_) {
            auto* o = reinterpret_cast<int16_t*>(out);
            for (qint64 i = 0; i < have; ++i) o[i] = int16_t(std::clamp(data_[size_t(i)], -1.0f, 1.0f) * 32767.0f);
        } else {
            std::copy(data_.begin(), data_.begin() + have, reinterpret_cast<float*>(out));
        }
        data_.erase(data_.begin(), data_.begin() + have);
        consumed_ += have / kChannels;
        // Underrun: pad with silence (not counted, so the clock waits for real audio).
        std::memset(out + have * sampleBytes, 0, size_t((samples - have) * sampleBytes));
        return samples * sampleBytes;
    }
    qint64 writeData(const char*, qint64) override { return -1; }

private:
    bool int16_;
    std::mutex m_;
    std::deque<float> data_;
    std::atomic<int64_t> consumed_{0};
};

PlaybackEngine::PlaybackEngine(QObject* parent) : QObject(parent) {
    tick_.setTimerType(Qt::PreciseTimer);
    tick_.setInterval(4);
    connect(&tick_, &QTimer::timeout, this, &PlaybackEngine::onTick);
    meterTimer_.setTimerType(Qt::PreciseTimer);  // coarse timers round 33 ms up to ~47 ms on Windows
    meterTimer_.setInterval(33);                 // ~30 Hz
    connect(&meterTimer_, &QTimer::timeout, this, &PlaybackEngine::onMeterTick);
    videoThread_ = std::thread([this] { videoLoop(); });
    audioThread_ = std::thread([this] { audioLoop(); });
}

PlaybackEngine::~PlaybackEngine() {
    {
        std::lock_guard l(mutex_);
        quit_ = true;
        playing_ = false;
    }
    cv_.notify_all();
    if (videoThread_.joinable()) videoThread_.join();
    if (audioThread_.joinable()) audioThread_.join();
    stopAudio();
}

void PlaybackEngine::setSnapshot(SnapshotPtr s) {
    {
        std::lock_guard l(mutex_);
        snapshot_ = std::move(s);
        if (playing_) {
            // Already-rendered frames may show stale content: re-render from the clock.
            queue_.clear();
            ++generation_;
            if (snapshot_) {
                const FrameRate r = snapshot_->sequence().format.frameRate;
                nextRenderIndex_ = r.ticksToFrame(clockNow()) + direction_;
                renderExhausted_ = false;  // the edit may have lengthened the timeline
            }
        } else {
            scrubPending_ = true;
            scrubTime_ = position_;
        }
    }
    cv_.notify_all();
}

void PlaybackEngine::setPreviewSize(int w, int h) {
    {
        std::lock_guard l(mutex_);
        w = std::max(16, w & ~1);
        h = std::max(16, h & ~1);
        if (w == previewW_ && h == previewH_) return;
        previewW_ = w;
        previewH_ = h;
        playScale_ = 1.0;  // re-learn for the new size
        if (!playing_) {
            scrubPending_ = true;
            scrubTime_ = position_;
        }
    }
    cv_.notify_all();
}

void PlaybackEngine::setUseProxies(bool on) {
    {
        std::lock_guard l(mutex_);
        if (useProxies_ == on) return;
        useProxies_ = on;
        // Show the current frame from the other source (same picture content, different file).
        if (playing_) {
            queue_.clear();
            ++generation_;
            if (snapshot_) {
                const FrameRate r = snapshot_->sequence().format.frameRate;
                nextRenderIndex_ = r.ticksToFrame(clockNow()) + direction_;
                renderExhausted_ = false;
            }
        } else {
            scrubPending_ = true;
            scrubTime_ = position_;
        }
    }
    cv_.notify_all();
}

void PlaybackEngine::seek(Ticks t) {
    bool wasPlaying = playing_;
    if (wasPlaying) pause();
    {
        std::lock_guard l(mutex_);
        if (snapshot_) {
            Ticks end = sequenceDuration(snapshot_->sequence());
            t = std::clamp<Ticks>(t, 0, std::max<Ticks>(0, end));
            t = snapshot_->sequence().format.frameRate.floorToFrame(t);
        }
        position_ = t;
        scrubTime_ = t;
        scrubPending_ = true;
        ++generation_;
    }
    cv_.notify_all();
    emit positionChanged(position_);
    if (wasPlaying) play();
}

void PlaybackEngine::play() {
    if (playing_) return;
    {
        std::lock_guard l(mutex_);
        if (!snapshot_) return;
        const auto& seq = snapshot_->sequence();
        Ticks end = sequenceDuration(seq);
        if (end <= 0) return;
        const FrameRate r = seq.format.frameRate;
        if (rate_ > 0 && position_ >= end - r.frameDuration()) position_ = 0;  // play again from the start
        if (rate_ < 0 && position_ <= 0) position_ = r.floorToFrame(end - 1);  // reverse from the end
        playStart_ = position_;
        presented_ = r.floorToFrame(position_);
        playRate_ = rate_;
        direction_ = rate_ < 0 ? -1 : 1;
        renderExhausted_ = false;
        playStartIndex_ = r.ticksToFrame(position_);
        nextRenderIndex_ = playStartIndex_;
        queue_.clear();
        scrubPending_ = false;
        ++generation_;
        ++audioEpoch_;
        clockShared_ = playStart_;
        playing_ = true;
        dropped_ = 0;
        stats_ = {};
    }
    lastPresentNs_ = -1;
    lastTickClock_ = INT64_MIN;
    lastPositionNs_ = INT64_MIN / 2;
    smoothAudio_ = INT64_MIN;
    smoothAudioNs_ = 0;
    smoothStep_ = 0;
    smoothLast_ = INT64_MIN;
    smoothLastNs_ = 0;
    presentClock_.start();
    {
        std::lock_guard l(meterMutex_);
        meterBlocks_.clear();
    }
    meterReported_ = 0;
    startAudio(playStart_);  // every speed is audible (TransportAudio: stretched, scrub or reverse)
    wallClock_.start();
    cv_.notify_all();
    tick_.start();
    meterIdleTicks_ = 0;
    meterTimer_.start();
    emit playingChanged(true);
}

void PlaybackEngine::setRate(double rate) {
    if (rate == 0) return pause();
    bool was = playing_;
    if (was) pause();
    rate_ = rate;
    play();
    emit rateChanged(rate_);
}

void PlaybackEngine::shuttle(int direction) {
    // J/L: start at 1x; pressing the same key again doubles the speed (up to 32x);
    // the opposite key reverses at 1x.
    double next = direction > 0 ? 1.0 : -1.0;
    if (playing_ && ((rate_ > 0) == (direction > 0))) next = std::clamp(rate_ * 2.0, -32.0, 32.0);
    setRate(next);
}

void PlaybackEngine::preview(Ticks t) {
    if (playing_) return;
    {
        std::lock_guard l(mutex_);
        if (snapshot_) t = snapshot_->sequence().format.frameRate.floorToFrame(std::max<Ticks>(0, t));
        scrubTime_ = t;
        scrubPending_ = true;
        ++generation_;
    }
    cv_.notify_all();
}

void PlaybackEngine::endPreview() { preview(position_); }

void PlaybackEngine::pause() {
    if (!playing_) return;
    Ticks now = clockNow();
    tick_.stop();
    stopAudio();
    {
        std::lock_guard l(mutex_);
        playing_ = false;
        queue_.clear();
        ++generation_;
        if (snapshot_) now = snapshot_->sequence().format.frameRate.floorToFrame(now);
        position_ = std::max<Ticks>(0, now);
        scrubPending_ = true;  // show the exact frame we stopped on
        scrubTime_ = position_;
    }
    cv_.notify_all();
    emit positionChanged(position_);
    emit playingChanged(false);
}

void PlaybackEngine::startAudio(Ticks from) {
    stopAudio();
    QAudioDevice dev = QMediaDevices::defaultAudioOutput();
    audioOk_ = false;
    QAudioFormat fmt;
    fmt.setSampleRate(kRate);
    fmt.setChannelCount(kChannels);
    fmt.setSampleFormat(QAudioFormat::Float);
    bool int16 = false;
    bool device = !dev.isNull();
    if (device && !dev.isFormatSupported(fmt)) {
        fmt.setSampleFormat(QAudioFormat::Int16);
        int16 = true;
        device = dev.isFormatSupported(fmt);
    }
    // The ring (and so the audio worker) runs even without a device: the wall clock then
    // drains it (onTick), which keeps the mixer path and the level meters live.
    {
        std::lock_guard l(mutex_);
        ring_ = std::make_unique<AudioRing>(int16);
        ring_->open(QIODevice::ReadOnly);
    }
    (void)from;
    if (!device) {
        cv_.notify_all();
        return;
    }
    sink_ = new QAudioSink(dev, fmt, this);
    sink_->setBufferSize(int(kRate / 20) * kChannels * (int16 ? 2 : 4));  // ~50 ms device buffer
    sink_->start(ring_.get());
    audioOk_ = sink_->state() != QAudio::StoppedState || sink_->error() == QAudio::NoError;
    cv_.notify_all();
}

void PlaybackEngine::stopAudio() {
    if (sink_) {
        sink_->stop();
        delete sink_;
        sink_ = nullptr;
    }
    std::lock_guard l(mutex_);
    ring_.reset();
    audioOk_ = false;
}

Ticks PlaybackEngine::clockNow() const {
    if (!playing_) return position_;
    // Output sample j plays timeline sample start + rate * j (TransportAudio), so the
    // timeline position heard is the play start plus rate times the output time heard.
    const Ticks heard = heardTicks();
    return playStart_ + (playRate_ == 1.0 ? heard : Ticks(std::llround(double(heard) * playRate_)));
}

Ticks PlaybackEngine::heardTicks() const {
    // Above 4x the sound is a stream of short scrub grains (TransportAudio.h): there is no
    // lip-sync to keep, and following the device position would only add its start-up and
    // period jumps (multiplied by the rate: one 120 ms re-sync at 8x skips ~30 frames). The
    // steady wall clock moves the picture evenly.
    if (std::abs(playRate_) > 4.0) return Ticks(double(wallClock_.nsecsElapsed()) * 0.7056);
    if (sink_ && audioOk_ && ring_) {
        // Audio is the master clock: count only real samples consumed by the device, minus
        // what still sits in the device buffer. Startup latency and underruns therefore
        // pause the clock instead of letting audio fall permanently behind the picture.
        const QAudioFormat f = sink_->format();
        int64_t queuedFrames = f.bytesPerFrame() > 0 ? (sink_->bufferSize() - sink_->bytesFree()) / f.bytesPerFrame() : 0;
        int64_t heard = std::max<int64_t>(0, ring_->consumedFrames() - queuedFrames);
        const Ticks audio = samplesToTicks(heard, kRate);
        // The device position only moves when the audio backend processes a period (measured
        // on Windows/WASAPI: 2048 samples = 42.7 ms steps, irregular). Between updates the
        // estimate advances with the wall clock from the moment the audio position last
        // changed, by at most ~1.25 observed steps (an underrun still stops it).
        const qint64 nowNs = wallClock_.nsecsElapsed();
        if (audio != smoothAudio_) {
            if (smoothAudio_ != INT64_MIN && audio > smoothAudio_) smoothStep_ = audio - smoothAudio_;
            smoothAudio_ = audio;
            smoothAudioNs_ = nowNs;
        }
        const Ticks maxLead = std::clamp<Ticks>(smoothStep_ + smoothStep_ / 4, kTicksPerSecond / 100, kTicksPerSecond / 10);
        const Ticks estimate = smoothAudio_ + std::min<Ticks>(Ticks(double(nowNs - smoothAudioNs_) * 0.7056), maxLead);
        // Following that estimate directly still jumps by up to two frames when an update comes
        // late, which drops frames of 50/60p media. So the clock runs at wall-clock speed and
        // slews toward the estimate (a soft phase lock): when behind it speeds up by at most
        // 25 %; when ahead it slows down and stops within ~30 ms, so the picture never runs
        // ahead of the sound when audio stalls (start-up latency, underruns). A lag beyond one
        // device period of jitter (audio starting, device change) re-syncs at once. Never
        // backwards: audio stays master.
        Ticks t = estimate;
        if (smoothLast_ != INT64_MIN) {
            const Ticks advance = Ticks(double(nowNs - smoothLastNs_) * 0.7056);
            const Ticks predicted = smoothLast_ + advance;
            const Ticks err = estimate - predicted;
            if (err < kTicksPerSecond * 6 / 100) t = predicted + std::clamp<Ticks>(err / 8, -advance, advance / 4);
        }
        t = std::max(t, smoothLast_);
        smoothLast_ = t;
        smoothLastNs_ = nowNs;
        return t;
    }
    return Ticks(double(wallClock_.nsecsElapsed()) * 0.7056);
}

void PlaybackEngine::onTick() {
    if (!playing_) return;
    Ticks now = clockNow();
    clockShared_ = now;
    Frame show{-1, -1, {}};
    Ticks end = 0;
    {
        std::lock_guard l(mutex_);
        if (!snapshot_) return;
        end = sequenceDuration(snapshot_->sequence());
        ++stats_.ticks;
        if (queue_.empty()) ++stats_.queueEmptyTicks;
        if (lastTickClock_ != INT64_MIN && now != lastTickClock_) {
            const double stepMs = double(std::abs(now - lastTickClock_)) * 1000.0 / double(kTicksPerSecond);
            ++stats_.clockSteps;
            stats_.clockStepMaxMs = std::max(stats_.clockStepMaxMs, stepMs);
            if (std::abs(now - lastTickClock_) > snapshot_->sequence().format.frameRate.frameDuration())
                ++stats_.clockStepsOverFrame;
        }
        lastTickClock_ = now;
        while (!queue_.empty() && (direction_ > 0 ? queue_.front().time <= now : queue_.front().time >= now)) {
            if (show.index >= 0) {
                ++dropped_;
                // Shuttle: the viewer cannot show frames this fast (slow main thread); render
                // fewer of them.
                if (std::abs(playRate_) > 1.0) shuttleFps_ = std::max(kMinShuttleFps, shuttleFps_ * 0.9);
            }
            show = std::move(queue_.front());
            queue_.pop_front();
        }
    }
    cv_.notify_all();
    // No audio device (or it failed): consume the output audio at the wall-clock rate.
    if (!audioOk_ && ring_) ring_->discardTo(std::max<int64_t>(0, ticksToSamples(heardTicks(), kRate)));
    if (show.index >= 0) {
        const qint64 ns = presentClock_.nsecsElapsed();
        {
            std::lock_guard l(mutex_);
            ++stats_.presented;
            if (lastPresentNs_ >= 0) {
                const double ms = double(ns - lastPresentNs_) * 1e-6;
                ++stats_.intervals;
                stats_.intervalSumMs += ms;
                stats_.intervalMaxMs = std::max(stats_.intervalMaxMs, ms);
                if (ms > 1.5 * 1000.0 * double(snapshot_->sequence().format.frameRate.frameDuration()) / double(kTicksPerSecond))
                    ++stats_.longIntervals;
            }
        }
        lastPresentNs_ = ns;
        presented_ = show.time;
        emit frameReady(show.image, show.time);
    }
    position_ = std::clamp<Ticks>(now, 0, end);
    // The playhead (timeline, timecode, Inspector) follows the picture: update it with each
    // presented frame, or every 40 ms when no frame is due (e.g. empty timeline regions), not
    // on every 4 ms tick (the smoothed clock moves on every tick: 250 repaints/s otherwise).
    const qint64 tickNs = presentClock_.nsecsElapsed();
    if (show.index >= 0 || tickNs - lastPositionNs_ >= 40'000'000) {
        lastPositionNs_ = tickNs;
        emit positionChanged(position_);
    }
    if (direction_ > 0 && now >= end) {
        pause();
        seek(end > 0 && snapshot_ ? snapshot_->sequence().format.frameRate.floorToFrame(end - 1) : 0);
    } else if (direction_ < 0 && now <= 0) {
        pause();
        seek(0);
    }
}

void PlaybackEngine::adaptPlayScale(double renderMs, double budgetMs) {
    renderEmaMs_ = renderEmaMs_ <= 0 ? renderMs : renderEmaMs_ * 0.8 + renderMs * 0.2;
    ++framesAtScale_;
    if (!adaptive_ || framesAtScale_ < 4) return;
    static constexpr double kSteps[] = {1.0, 0.75, 0.5, 0.375, 0.25};
    constexpr int kLast = int(std::size(kSteps)) - 1;
    const double cur = playScale_.load();
    int i = 0;
    while (i < kLast && kSteps[i] > cur + 1e-9) ++i;
    int next = i;
    // Render time grows with the pixel count (one step up costs up to ~1.8x): step down as
    // soon as frames are late, step up only with clear headroom, so the scale does not oscillate.
    if (renderEmaMs_ > budgetMs * 0.85 && i < kLast) next = i + 1;
    else if (renderEmaMs_ < budgetMs * 0.4 && i > 0 && framesAtScale_ >= 30) next = i - 1;
    if (next != i) {
        playScale_ = kSteps[next];
        renderEmaMs_ = 0;
        framesAtScale_ = 0;
    }
}

void PlaybackEngine::videoLoop() {
    FrameRenderer renderer;
    uint64_t epoch = UINT64_MAX;
    uint64_t adaptGen = UINT64_MAX;  // play session the adaptive scale statistics belong to
    int warmup = 0;
    auto renderSafe = [&](const Snapshot& snap, Ticks t, int w, int h) -> QImage {
        try {
            return toQImage(renderer.render(snap.project, snap.sequence(), t, w, h));
        } catch (const std::exception&) {  // e.g. out of memory: show nothing rather than terminate
            renderer.clear();
            return {};
        }
    };
    while (true) {
        std::unique_lock l(mutex_);
        cv_.wait(l, [&] { return quit_ || scrubPending_ || (playing_ && !renderExhausted_ && queue_.size() < kMaxQueue && snapshot_); });
        if (quit_) return;
        SnapshotPtr snap = snapshot_;
        int w = previewW_, h = previewH_;
        uint64_t gen = generation_;
        if (!snap) {
            scrubPending_ = false;
            continue;
        }
        if (snap->projectEpoch != epoch) {  // different project: asset ids mean different files
            epoch = snap->projectEpoch;
            renderer.clear();
        }
        renderer.setUseProxies(useProxies_.load());
        const auto& seq = snap->sequence();
        // Fit the preview size to the sequence aspect ratio.
        double s = std::min(double(w) / seq.format.width, double(h) / seq.format.height);
        s = std::min(s, 1.0);
        int rw = std::max(16, int(seq.format.width * s) & ~1), rh = std::max(16, int(seq.format.height * s) & ~1);
        if (scrubPending_ && !playing_) {
            Ticks t = scrubTime_;
            scrubPending_ = false;
            l.unlock();
            QImage q = renderSafe(*snap, t, rw, rh);
            l.lock();
            if (gen == generation_ || !scrubPending_)
                QMetaObject::invokeMethod(this, [this, q, t] { emit frameReady(q, t); }, Qt::QueuedConnection);
            continue;
        }
        if (playing_) {
            // Never render frames whose time has already passed: skip ahead to the clock
            // so that slow rendering drops frames instead of drifting behind the audio.
            const int dir = direction_;
            const bool shuttle = std::abs(playRate_) > 1.0;
            if (gen != shuttleGen_) {  // new play session or seek
                shuttleGen_ = gen;
                shuttleFps_ = kMaxShuttleFps;
            }
            int64_t due = seq.format.frameRate.ticksToFrame(clockShared_.load());
            if ((dir > 0 && nextRenderIndex_ < due) || (dir < 0 && nextRenderIndex_ > due)) {
                dropped_ += int(std::abs(due - nextRenderIndex_));
                nextRenderIndex_ = due;
                if (shuttle) shuttleFps_ = std::max(kMinShuttleFps, shuttleFps_ * 0.85);  // late: fewer frames
            } else if (shuttle && queue_.size() + 1 >= kMaxQueue) {
                shuttleFps_ = std::min(kMaxShuttleFps, shuttleFps_ * 1.01);  // well ahead: slowly more frames
            }
            int64_t idx = nextRenderIndex_;
            // Shuttle faster than the display can show (e.g. 8x of 30 fps = 240 frames/s):
            // render every n-th frame so at most kMaxShuttleFps are rendered; the skipped
            // ones could never be seen and are not counted as dropped. When frames cannot be
            // rendered and shown that fast (slow machine or viewer), every late frame lowers the
            // rate by 15 % (a frame skipped at presentation by 10 %) and a full queue raises it
            // by 1 %, so the picture moves in even steps
            // instead of rendering late and jumping. 1x is unchanged.
            int64_t stride = 1;
            if (shuttle)
                stride = std::max<int64_t>(
                    1, int64_t(std::ceil(std::abs(playRate_) * seq.format.frameRate.toDouble() / shuttleFps_ - 1e-9)));
            nextRenderIndex_ += dir * stride;
            Ticks t = seq.format.frameRate.frameToTicks(idx);
            if (idx < 0 || t >= sequenceDuration(seq)) {  // ran off either end: wait for onTick to stop
                renderExhausted_ = true;
                continue;
            }
            // Small pictures are decode-bound: rendering them smaller saves nothing and every size
            // change costs new scaler contexts, so adaptation stops at 640x360 worth of pixels.
            const double minScale = std::sqrt(kMinAdaptivePixels / std::max(1.0, double(rw) * rh));
            const bool canAdapt = adaptive_ && minScale < 1.0;
            const double scale = canAdapt ? std::max(playScale_.load(), minScale) : 1.0;
            const int pw = std::max(16, int(rw * scale) & ~1), ph = std::max(16, int(rh * scale) & ~1);
            l.unlock();
            QElapsedTimer rt;
            rt.start();
            QImage q = renderSafe(*snap, t, pw, ph);
            const double renderMs = double(rt.nsecsElapsed()) * 1e-6;
            if (gen != adaptGen) {  // new play session or seek: skip the decoder warm-up frames
                adaptGen = gen;
                warmup = 3;
                renderEmaMs_ = 0;
                framesAtScale_ = 0;
            }
            if (warmup > 0) --warmup;
            else if (canAdapt) adaptPlayScale(renderMs, 1000.0 / std::max(1.0, seq.format.frameRate.toDouble() * std::abs(playRate_) / double(stride)));
            l.lock();
            stats_.minPlayScale = std::min(stats_.minPlayScale, scale);
            ++stats_.rendered;
            stats_.renderSumMs += renderMs;
            stats_.renderMaxMs = std::max(stats_.renderMaxMs, renderMs);
            if (gen == generation_ && playing_) queue_.push_back({t, idx, q});
        }
    }
}

PlaybackStats PlaybackEngine::stats() {
    std::lock_guard l(mutex_);
    PlaybackStats s = stats_;
    s.dropped = dropped_;
    return s;
}

void PlaybackEngine::resetStats() {
    std::lock_guard l(mutex_);
    stats_ = {};
    dropped_ = 0;
    lastPresentNs_ = -1;
}

void PlaybackEngine::audioLoop() {
    AudioMixer mixer(kRate, kChannels);
    TransportAudio transport(kRate, kChannels);
    std::vector<float> buf(size_t(kChunk) * kChannels);
    uint64_t lastGen = UINT64_MAX;
    uint64_t projectEpoch = UINT64_MAX;
    const Snapshot* lastSnap = nullptr;
    int64_t outPos = 0;  // output samples since the play start
    while (true) {
        std::unique_lock l(mutex_);
        if (quit_) return;
        // Idle or buffer full: sleep until notified or 5 ms pass (no predicate, so no busy spin).
        if (!playing_ || !ring_ || !snapshot_ || ring_->framesBuffered() >= size_t(kAheadFrames)) {
            cv_.wait_for(l, std::chrono::milliseconds(5));
            continue;
        }
        if (audioEpoch_ != lastGen) {  // new play session: start at the play position and speed
            lastGen = audioEpoch_;
            transport.start(ticksToSamples(playStart_, kRate), playRate_);
            outPos = 0;
        }
        SnapshotPtr snap = snapshot_;
        AudioRing* ring = ring_.get();
        uint64_t epoch = audioEpoch_;
        l.unlock();
        if (snap->projectEpoch != projectEpoch) {
            projectEpoch = snap->projectEpoch;
            mixer.clear();
        }
        if (snap.get() != lastSnap) {  // edited: cached reverse audio is stale
            lastSnap = snap.get();
            transport.invalidate();
        }
        try {
            transport.render(mixer, snap->project, snap->sequence(), kChunk, buf.data());
        } catch (const std::exception&) {
            std::fill(buf.begin(), buf.end(), 0.0f);
            mixer.clear();
        }
        l.lock();
        if (epoch != audioEpoch_ || ring_.get() != ring) continue;
        ring->push(buf.data(), kChunk);
        pushMeterBlocks(outPos, buf.data(), kChunk);
        outPos += kChunk;
    }
}

}  // namespace vela

namespace vela {

// Audio worker: per-block peak and energy of what goes to the device (before it is heard),
// tagged with output samples since the play start.
void PlaybackEngine::pushMeterBlocks(int64_t startSample, const float* buf, int frames) {
    std::lock_guard l(meterMutex_);
    for (int b = 0; b < frames; b += kMeterBlock) {
        MeterBlock m;
        m.frames = std::min(kMeterBlock, frames - b);
        m.end = startSample + b + m.frames;
        for (int i = b; i < b + m.frames; ++i)
            for (int c = 0; c < kChannels; ++c) {
                const float v = buf[size_t(i) * kChannels + size_t(c)];
                m.peak[c] = std::max(m.peak[c], std::abs(v));
                m.sumSq[c] += double(v) * v;
            }
        meterBlocks_.push_back(m);
    }
    while (meterBlocks_.size() > kMaxMeterBlocks) meterBlocks_.pop_front();
}

// Main thread, ~30 Hz: levels of the blocks heard by now (the audio clock).
void PlaybackEngine::onMeterTick() {
    AudioLevels lv{{kMeterFloorDb, kMeterFloorDb}, {kMeterFloorDb, kMeterFloorDb}};
    if (playing_) {
        meterIdleTicks_ = 0;
        const int64_t heard = ticksToSamples(heardTicks(), kRate);  // output samples
        double peak[2] = {0, 0}, sum[2] = {0, 0};
        int64_t frames = 0;
        {
            std::lock_guard l(meterMutex_);
            while (!meterBlocks_.empty() && meterBlocks_.front().end <= heard - kMeterRmsWindow) meterBlocks_.pop_front();
            for (const auto& m : meterBlocks_) {
                if (m.end > heard) break;  // mixed but not heard yet
                for (int c = 0; c < kChannels; ++c) {
                    if (m.end > meterReported_) peak[c] = std::max(peak[c], double(m.peak[c]));
                    sum[c] += m.sumSq[c];
                }
                frames += m.frames;
            }
        }
        meterReported_ = std::max(meterReported_, heard);
        for (int c = 0; c < kChannels; ++c) {
            lv.peakDb[c] = toDb(peak[c]);
            lv.rmsDb[c] = frames > 0 ? toDb(std::sqrt(sum[c] / double(frames))) : kMeterFloorDb;
        }
    } else if (++meterIdleTicks_ > 60) {  // ~2 s of silence after stopping: meters have fallen
        meterTimer_.stop();
    }
    levels_ = lv;
    emit levelsChanged(lv.peakDb[0], lv.peakDb[1], lv.rmsDb[0], lv.rmsDb[1]);
}

}  // namespace vela
