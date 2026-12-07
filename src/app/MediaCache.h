// Asynchronous, memory-bounded caches for timeline thumbnails and audio waveforms.
// Requests return immediately (null if not ready) and schedule background work on a
// small thread pool; `updated()` fires when new data arrives so views can repaint.
#pragma once

#include "vela/core/Model.h"
#include "vela/media/Media.h"

#include <QHash>
#include <QImage>
#include <QObject>
#include <QSet>

#include <atomic>
#include <condition_variable>
#include <list>
#include <memory>
#include <mutex>
#include <vector>

class QThreadPool;

namespace vela {
class VideoDecoder;
}

namespace vela {

// Peak envelope: one value (0..1, max |sample| of all channels) per bucket.
struct Waveform {
    int bucketsPerSecond = 100;
    std::vector<float> peaks;
};
using WaveformPtr = std::shared_ptr<const Waveform>;

class MediaCache : public QObject {
    Q_OBJECT
public:
    explicit MediaCache(QObject* parent = nullptr, size_t maxThumbBytes = 48u << 20);
    ~MediaCache() override;

    // Thumbnail of `asset` at source time `t` (snapped to the asset's frame grid), height `h`.
    // request = false only looks in the cache (the timeline during a zoom animation, whose
    // in-between zoom levels would otherwise queue decodes nobody needs).
    QImage thumbnail(const Asset& asset, Ticks t, int h, bool request = true);
    WaveformPtr waveform(const Asset& asset);
    void clear();  // e.g. when another project is opened
    size_t thumbnailBytes() const;
    // While playing, queued jobs wait (a job already running finishes) so thumbnails and
    // waveforms never take CPU from playback; they resume when playback stops.
    void setPlaying(bool playing);

signals:
    void updated();

private:
    struct ThumbKey {
        quint64 asset;
        qint64 frame;
        int height;
        bool operator==(const ThumbKey& o) const { return asset == o.asset && frame == o.frame && height == o.height; }
    };
    friend size_t qHash(const ThumbKey& k, size_t seed) { return qHashMulti(seed, k.asset, k.frame, k.height); }
    void insertThumb(const ThumbKey& k, QImage img);
    std::unique_ptr<VideoDecoder> checkoutDecoder(const std::string& path);
    void returnDecoder(const std::string& path, std::unique_ptr<VideoDecoder> d);

    QThreadPool* pool_;
    mutable std::mutex mutex_;
    QHash<ThumbKey, QImage> thumbs_;
    std::list<ThumbKey> lru_;  // front = most recent
    QSet<ThumbKey> pendingThumbs_;
    QSet<ThumbKey> failedThumbs_;
    QHash<quint64, WaveformPtr> waves_;
    QSet<quint64> pendingWaves_;
    size_t maxBytes_;
    size_t bytes_ = 0;
    uint64_t epoch_ = 0;  // bumps on clear(): results from older jobs are dropped
    std::atomic<bool> stopping_{false};
    void waitWhilePlaying();  // job side of setPlaying()
    std::mutex pauseMutex_;
    std::condition_variable pauseCv_;
    bool playing_ = false;
    std::mutex decMutex_;
    std::list<std::pair<std::string, std::unique_ptr<VideoDecoder>>> idleDecoders_;
};

}  // namespace vela
