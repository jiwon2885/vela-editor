// Angle Viewer (fcp-behavior.md §3.4): a grid of the angles of the multicam clip under the
// playhead, rendered at low resolution on a worker thread. Clicking an angle (or pressing
// 1-9 while the viewer has focus) cuts to it at the playhead; Alt-click switches the whole
// clip without a cut. The active video angle is framed blue, the active audio angle green,
// one angle that is both yellow.
//
// Threads: one worker std::thread owns its decoders (one per angle asset, bounded) and only
// reads an immutable Snapshot; it produces QImages (never QPixmap) that are handed to the
// GUI thread with a queued call. The latest request wins.
#pragma once

#include "Document.h"

#include <QImage>
#include <QWidget>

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
    // Grid cell of angle `index` (0-based) in widget coordinates (tests, hit testing).
    QRect cellRect(int index) const;
    // Which components clicking an angle switches (combo at the top).
    AngleSwitch switchMode() const;
    void setSwitchMode(AngleSwitch m);
    // Last frame rendered for angle `index` (null before the first one arrives).
    QImage angleImage(int index) const;
    // Increases whenever a new set of angle frames arrives (tests wait on it).
    uint64_t framesReceived() const { return received_; }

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

private:
    struct Request {
        SnapshotPtr snap;
        ObjectId multicamId = 0;
        Ticks local = 0;
        int w = 0, h = 0;
        uint64_t generation = 0;
    };
    void requestFrames();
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
    uint64_t generation_ = 0;
    uint64_t received_ = 0;
    // Last request sent (identical requests are skipped).
    ObjectId lastMulticam_ = 0;
    Ticks lastLocal_ = INT64_MIN;
    QSize lastSize_;
    const void* lastSnap_ = nullptr;

    std::thread worker_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::optional<Request> pending_;
    bool quit_ = false;
};

}  // namespace vela
