#include "MediaCache.h"

#include "vela/media/Media.h"

#include <QPointer>
#include <QThread>
#include <QThreadPool>

#include <algorithm>
#include <cmath>
#include <map>

namespace vela {

namespace {

// More pixels per second than 1080p30: decoding a GOP per thumbnail would keep the CPU busy
// for minutes after an import (4K and 60p phone video).
bool isHeavyForThumbnails(const MediaInfo& info) {
    const double fps = info.frameRate.num > 0 && info.frameRate.den > 0 ? double(info.frameRate.num) / info.frameRate.den : 30.0;
    return !info.isStill && double(info.width) * info.height * fps > 1920.0 * 1080.0 * 30.0 * 1.05;
}



}  // namespace

MediaCache::MediaCache(QObject* parent, size_t maxThumbBytes) : QObject(parent), maxBytes_(maxThumbBytes) {
    pool_ = new QThreadPool(this);
    pool_->setMaxThreadCount(2);
    pool_->setThreadPriority(QThread::LowPriority);  // background work yields to playback and the UI
}

void MediaCache::setPlaying(bool playing) {
    {
        std::lock_guard l(pauseMutex_);
        playing_ = playing;
    }
    pauseCv_.notify_all();
}

void MediaCache::waitWhilePlaying() {
    std::unique_lock l(pauseMutex_);
    pauseCv_.wait(l, [this] { return !playing_ || stopping_.load(); });
}

MediaCache::~MediaCache() {
    stopping_ = true;  // long waveform jobs bail out; the destructor waits for running jobs
    setPlaying(false);  // wake paused jobs (they see stopping_)
    pool_->clear();
    pool_->waitForDone();
    // Decoders are freed here on the main thread. (They must never live in thread_local
    // storage: on Windows, thread-exit destructors run under the loader lock and joining
    // FFmpeg's decoder threads there deadlocks.)
    std::lock_guard l(decMutex_);
    idleDecoders_.clear();
}

// Decoders are reused across jobs so neighbouring thumbnails decode sequentially.
std::unique_ptr<VideoDecoder> MediaCache::checkoutDecoder(const std::string& path) {
    {
        std::lock_guard l(decMutex_);
        for (auto it = idleDecoders_.begin(); it != idleDecoders_.end(); ++it)
            if (it->first == path) {
                auto d = std::move(it->second);
                idleDecoders_.erase(it);
                return d;
            }
    }
    auto d = std::make_unique<VideoDecoder>();
    // Background work: few threads. Heavy long-GOP media (4K, 60p phone video) shows the
    // nearest earlier keyframe instead of decoding up to a whole GOP per thumbnail.
    d->setDecoderThreads(2);
    d->setConversionThreads(1);
    if (!d->open(path)) return nullptr;
    if (isHeavyForThumbnails(d->info())) d->setKeyframesOnly(true);
    return d;
}

void MediaCache::returnDecoder(const std::string& path, std::unique_ptr<VideoDecoder> d) {
    std::lock_guard l(decMutex_);
    idleDecoders_.emplace_back(path, std::move(d));
    while (idleDecoders_.size() > 4) idleDecoders_.pop_front();  // bounded
}

void MediaCache::clear() {
    std::lock_guard l(mutex_);
    ++epoch_;
    thumbs_.clear();
    lru_.clear();
    pendingThumbs_.clear();
    failedThumbs_.clear();
    waves_.clear();
    pendingWaves_.clear();
    bytes_ = 0;
}

size_t MediaCache::thumbnailBytes() const {
    std::lock_guard l(mutex_);
    return bytes_;
}

void MediaCache::insertThumb(const ThumbKey& k, QImage img) {
    bytes_ += size_t(img.sizeInBytes());
    thumbs_.insert(k, std::move(img));
    lru_.push_front(k);
    while (bytes_ > maxBytes_ && !lru_.empty()) {
        ThumbKey old = lru_.back();
        lru_.pop_back();
        auto it = thumbs_.find(old);
        if (it != thumbs_.end()) {
            bytes_ -= size_t(it->sizeInBytes());
            thumbs_.erase(it);
        }
    }
}

QImage MediaCache::thumbnail(const Asset& asset, Ticks t, int h, bool request) {
    if (!asset.online || !asset.info.hasVideo) return {};
    const FrameRate rate = asset.info.frameRate;
    ThumbKey key{asset.id, asset.info.isStill ? 0 : rate.ticksToFrame(std::max<Ticks>(0, t)), h};
    std::lock_guard l(mutex_);
    auto it = thumbs_.find(key);
    if (it != thumbs_.end()) {
        // Refresh LRU position (linear in the list; lists stay small relative to paint cost).
        auto pos = std::find(lru_.begin(), lru_.end(), key);
        if (pos != lru_.end()) lru_.splice(lru_.begin(), lru_, pos);
        return *it;
    }
    if (!request || pendingThumbs_.contains(key) || failedThumbs_.contains(key)) return {};
    pendingThumbs_.insert(key);
    QPointer<MediaCache> self(this);
    std::string path = asset.path;
    Ticks when = rate.frameToTicks(key.frame);
    uint64_t epoch = epoch_;
    double aspect = asset.info.height > 0 ? double(asset.info.width) / asset.info.height : 16.0 / 9.0;
    pool_->start([this, self, key, path, when, h, aspect, epoch] {
        waitWhilePlaying();
        if (stopping_) return;
        QImage result;
        if (std::unique_ptr<VideoDecoder> dec = checkoutDecoder(path)) {
            int w = std::max(2, int(std::lround(h * aspect)));
            if (ImagePtr img = dec->frameAt(when, w, h))
                result = QImage(img->pixels.data(), img->width, img->height, img->width * 4, QImage::Format_RGBA8888)
                             .convertToFormat(QImage::Format_RGB32);
            returnDecoder(path, std::move(dec));
        }
        QMetaObject::invokeMethod(
            self,
            [self, key, result, epoch] {
                if (!self) return;
                {
                    std::lock_guard l(self->mutex_);
                    if (epoch != self->epoch_) return;
                    self->pendingThumbs_.remove(key);
                    if (result.isNull()) {
                        self->failedThumbs_.insert(key);  // do not retry on every repaint
                        return;
                    }
                    self->insertThumb(key, result);
                }
                emit self->updated();
            },
            Qt::QueuedConnection);
    });
    return {};
}

WaveformPtr MediaCache::waveform(const Asset& asset) {
    if (!asset.online || !asset.info.hasAudio) return nullptr;
    std::lock_guard l(mutex_);
    if (auto it = waves_.find(asset.id); it != waves_.end()) return *it;
    if (pendingWaves_.contains(asset.id)) return nullptr;
    pendingWaves_.insert(asset.id);
    QPointer<MediaCache> self(this);
    std::string path = asset.path;
    quint64 id = asset.id;
    Ticks duration = asset.info.duration;
    uint64_t epoch = epoch_;
    std::atomic<bool>* stopping = &stopping_;  // valid until the pool is drained in ~MediaCache
    pool_->start([this, self, stopping, path, id, duration, epoch] {
        waitWhilePlaying();
        if (stopping->load()) return;
        auto wf = std::make_shared<Waveform>();
        constexpr int kRate = 8000;  // envelope only: decode at a low rate to save work
        AudioDecoder dec;
        if (dec.open(path, kRate, 1)) {
            const int per = kRate / wf->bucketsPerSecond;
            int64_t total = ticksToSamples(duration, kRate);
            std::vector<float> buf(size_t(per) * 64);
            for (int64_t s = 0; s < total; s += int64_t(buf.size())) {
                if (stopping->load()) return;  // app closing
                int n = int(std::min<int64_t>(int64_t(buf.size()), total - s));
                dec.read(s, n, buf.data());
                for (int i = 0; i < n; i += per) {
                    float peak = 0;
                    for (int j = i; j < std::min(n, i + per); ++j) peak = std::max(peak, std::abs(buf[size_t(j)]));
                    wf->peaks.push_back(std::min(peak, 1.0f));
                }
            }
        }
        QMetaObject::invokeMethod(
            self,
            [self, id, wf, epoch] {
                if (!self) return;
                {
                    std::lock_guard l(self->mutex_);
                    if (epoch != self->epoch_) return;
                    self->pendingWaves_.remove(id);
                    self->waves_.insert(id, wf);
                }
                emit self->updated();
            },
            Qt::QueuedConnection);
    });
    return nullptr;
}

}  // namespace vela
