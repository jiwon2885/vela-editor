// Angle Viewer (fcp-behavior.md §3.4): a grid of the angles of the multicam clip under the
// playhead, rendered at low resolution on a worker thread. Clicking an angle (or pressing
// 1-9 while the viewer has focus) cuts to it at the playhead; Alt-click switches the whole
// clip without a cut. The active video angle is framed blue, the active audio angle green,
// one angle that is both yellow.
//
// Threads: one worker std::thread owns its decoders (one per angle file, bounded) and only
// reads an immutable Snapshot; it produces QImages (never QPixmap) that are handed to the
// GUI thread with a queued call, one per angle as soon as it is decoded. A set of angles is
// always finished; then the newest waiting request is taken (older ones are dropped
// unprocessed), so thumbnails keep moving during playback however many angles there are
// (B-032). While playing, requests are throttled to ~15 Hz. Hiding the viewer releases
// every decoder (B-033).
#pragma once

#include "Document.h"

#include <QElapsedTimer>
#include <QImage>
#include <QTimer>
#include <QWidget>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

class QComboBox;
class QLabel;

namespace vela {

class AngleViewer : public QWidget {
    Q_OBJECT
public:
    explicit AngleViewer(Document* doc, QWidget* parent = nullptr);
    ~AngleViewer() override;

    // Shows the angles of multicam clip `clipId` of the current timeline at timeline time
    // `t` (0 = no multicam clip there).
    void setTarget(ObjectId clipId, Ticks t);
    ObjectId targetClip() const { return clipId_; }
    int angleCount() const { return int(names_.size()); }
    // Playback state: while playing, frame requests are limited to kPlayingIntervalMs.
    void setPlaying(bool playing);
    // Grid cell of angle `index` (0-based) in widget coordinates (tests, hit testing).
    QRect cellRect(int index) const;
    // Which components clicking an angle switches (combo at the top).
    AngleSwitch switchMode() const;
    void setSwitchMode(AngleSwitch m);
    // Last frame rendered for angle `index` (null before the first one arrives).
    QImage angleImage(int index) const;
    // Increases whenever a set of angle frames has been completed (tests wait on it).
    uint64_t framesReceived() const { return received_; }
    // Angle images accepted by the GUI (benchmarks: thumbnail update rate).
    uint64_t imagesReceived() const { return imagesReceived_; }
    // Media time each angle's image shows (tests: thumbnails follow the playhead).
    Ticks angleImageTime(int index) const;
    // Video decoders the worker holds open (tests, benchmarks).
    int openDecoders() const { return openDecoders_.load(); }

    static constexpr int kPlayingIntervalMs = 66;  // <= 15 requests per second while playing
    static constexpr size_t kMaxIdleDecoders = 8;  // pool size kept when the current set uses fewer
    static constexpr int kDecoderThreads = 2;      // per thumbnail decoder

signals:
    // An angle was chosen: `cut` = cut at the playhead and switch (click, 1-9), otherwise
    // switch the whole clip (Alt-click, Alt+1-9).
    void angleActivated(int index, bool cut);
    void playPauseRequested();

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;

private:
    struct Request {
        SnapshotPtr snap;
        ObjectId multicamId = 0;
        Ticks local = 0;
        int w = 0, h = 0;
        uint64_t generation = 0;
    };
    void requestFrames();
    void sendRequest();
    void run();
    QRect gridRect() const;
    QSize thumbSize() const;

    Document* doc_;
    QComboBox* mode_ = nullptr;
    QLabel* info_ = nullptr;
    ObjectId clipId_ = 0;
    ObjectId multicamId_ = 0;
    Ticks local_ = 0;
    ObjectId videoAngle_ = 0, audioAngle_ = 0;
    std::vector<ObjectId> angleIds_;
    std::vector<QString> names_;
    std::vector<QImage> images_;
    std::vector<uint64_t> imageGen_;  // request generation of each shown image
    std::vector<Ticks> imageTime_;    // media time of each shown image
    uint64_t minGen_ = 0;             // images of older requests (another multicam) are ignored
    uint64_t generation_ = 0;
    uint64_t received_ = 0;
    uint64_t imagesReceived_ = 0;
    // Last request sent (identical requests are skipped).
    ObjectId lastMulticam_ = 0;
    Ticks lastLocal_ = INT64_MIN;
    QSize lastSize_;
    const void* lastSnap_ = nullptr;
    // Throttling while playing.
    bool playing_ = false;
    QTimer throttle_;
    QElapsedTimer sinceSend_;

    std::thread worker_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::optional<Request> pending_;
    bool flush_ = false;  // release every decoder (viewer hidden)
    bool quit_ = false;
    std::atomic<int> openDecoders_{0};
};

}  // namespace vela
