#pragma once

#include "Document.h"
#include "Motion.h"

#include <QColor>
#include <QScrollBar>
#include <QWidget>

#include <optional>
#include <set>
#include <unordered_map>
#include <vector>

namespace vela {

class MediaCache;

enum class EditTool { Select, Trim, Blade, Range };

class TimelineWidget : public QWidget {
    Q_OBJECT
public:
    explicit TimelineWidget(Document* doc, QWidget* parent = nullptr);

    void setPlayhead(Ticks t);
    Ticks playhead() const { return playhead_; }
    void setTool(EditTool t);
    EditTool tool() const { return tool_; }
    void setSnapping(bool on) { snapping_ = on; update(); }
    bool snapping() const { return snapping_; }
    // Zoom around the playhead (animated when interface animations are on).
    void zoomIn();
    void zoomOut();
    // `animated`: from the View menu; programmatic fits (project opened) are instant.
    void zoomToFit(bool animated = false);
    void setFollowPlayhead(bool on) { follow_ = on; }
    void setSkimming(bool on);
    void setMediaCache(MediaCache* cache);
    bool skimming() const { return skimming_; }
    // Skimmer position while the pointer is over the timeline, else -1. Keyboard edits
    // use the skimmer when present (FCP rule), otherwise the playhead.
    Ticks skimTime() const { return skimTime_; }
    // On-screen rectangle of a clip (empty if not found); used by GUI tests and tooltips.
    // This is the final (model) layout that hit-testing uses, also while clips animate.
    QRectF clipRectFor(ObjectId id) const;

    // ---- motion (painting only; see Motion.h) ----
    // Where the clip is painted right now: differs from clipRectFor only while it glides.
    QRectF paintedClipRect(ObjectId id) const;
    double pixelsPerSecond() const { return pxPerSecond_; }
    // Zoom to `px` pixels per second around the playhead (toolbar zoom slider), unanimated.
    void setZoom(double px);
    static constexpr double kMinZoom = 0.5, kMaxZoom = 4000.0;  // pixels per second
    double scrollPosition() const { return scrollX_; }
    // Zoom and scroll as painted right now (equal to the above when no view animation runs).
    double paintedPixelsPerSecond() const;
    double paintedScrollPosition() const;
    // True while the frame timer runs; it stops as soon as nothing animates (idle: no timer).
    bool isAnimating() const { return ticker_ && ticker_->isActive(); }
    // Ends every running animation at its final state (e.g. the preference was turned off).
    void finishAnimations();
    // Paint measurements (benchmarks).
    struct PaintStats {
        int paints = 0;
        double paintSumMs = 0;
        double paintMaxMs = 0;
    };
    PaintStats paintStats() const { return paintStats_; }
    void resetPaintStats() { paintStats_ = {}; }

    static constexpr const char* kAssetMime = "application/x-vela-asset-ids";

signals:
    void seekRequested(qint64 t);
    void statusMessage(const QString& msg);
    void toolChanged(EditTool t);
    void skimmed(qint64 t);
    void skimEnded();
    // Double-click on a compound clip (FCP: opens it in the timeline).
    void compoundOpenRequested(qint64 clipId);
    void zoomChanged(double pixelsPerSecond);  // final value of every zoom change
    void contextMenuRequested(const QPoint& globalPos, bool onClip);  // right-click (clip selected first)
    // An effects browser item ("<page>:<id>") dropped on clip `clipId` (0: none) at time `t`.
    void effectDropped(const QString& item, qint64 clipId, qint64 t);

protected:
    bool event(QEvent*) override;  // native gestures: trackpad pinch zoom (macOS)
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void leaveEvent(QEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dragMoveEvent(QDragMoveEvent*) override;
    void dragLeaveEvent(QDragLeaveEvent*) override;
    void dropEvent(QDropEvent*) override;

private:
    PaintStats paintStats_;
    enum class Drag {
        None, Scrub, TrimStart, TrimEnd, Roll, MovePrimary, MoveConnected, Slip, Slide, Pending, RangeSelect,
        MarqueePending, Marquee,     // box selection from an empty area
        Volume, FadeIn, FadeOut,     // volume line and audio fade handles on a clip
    };
    struct Hit {
        ObjectId id = 0;
        PlacedClip placed;
        enum Part { Body, StartEdge, EndEdge, VolumeLine, FadeInHandle, FadeOutHandle } part = Body;
    };

    double xOf(Ticks t) const;
    Ticks timeAt(double x) const;
    Ticks frameSnap(Ticks t) const;
    Ticks snapTime(Ticks t, ObjectId ignore, bool* snapped = nullptr) const;
    int laneY(int lane) const;   // top of lane row
    int laneContentHeight() const;  // all lanes, without the ruler
    int maxScrollY() const;         // > 0 when the lanes do not fit vertically
    void setScrollY(int y);
    int scrollY_ = 0;               // vertical scroll of the lanes (pixels)
    int laneHeight(int lane) const;
    int laneAt(int y) const;
    void paintClipContents(QPainter& p, const PlacedClip& pc, const QRectF& body, const Asset& a, bool requestThumbs,
                           const QRect& dirty);
    void paintClipBadges(QPainter& p, const PlacedClip& pc, const QRectF& body);
    QRectF clipRect(const PlacedClip& pc) const;
    std::optional<Hit> hitTest(QPointF p) const;
    void updateScrollRange();
    bool ensurePlayheadVisible();  // true if it scrolled
    void computeLaneExtents();
    void startGesture(Drag d, const Hit& h, QPointF pos);

    Document* doc_;
    MediaCache* cache_ = nullptr;
    QScrollBar* hbar_;
    double pxPerSecond_ = 60.0;
    double scrollX_ = 0;
    Ticks playhead_ = 0;
    EditTool tool_ = EditTool::Select;
    bool snapping_ = true;
    bool follow_ = true;
    int maxLaneAbove_ = 1, maxLaneBelow_ = 1;

    Drag drag_ = Drag::None;
    Drag pendingDrag_ = Drag::None;
    Hit dragHit_;
    QPointF pressPos_;
    QString dragInfo_;             // feedback next to the pointer while dragging (delta, duration, dB)
    QPointF dragInfoPos_;
    QRectF marquee_;               // box selection being dragged (empty when none)
    std::set<ObjectId> marqueeBase_;  // selection kept while box-selecting with Ctrl/Shift
    // Audio band of a clip as painted (bottom part of clips with video, all of audio-only
    // clips below the name line); false when the clip has no audio band.
    bool audioBand(const PlacedClip& pc, const QRectF& body, QRectF* band) const;
    static double volumeY(const QRectF& band, double db);
    static double dbAtY(const QRectF& band, double y);
    Ticks pressTime_ = 0;
    Ticks snapLine_ = -1;
    double hoverX_ = -1;
    bool skimming_ = true;
    Ticks skimTime_ = -1;

    // Drop preview from the media browser.
    bool dropActive_ = false;
    Ticks dropTime_ = 0;
    int dropLane_ = 0;
    double dropGapSec_ = 0;  // length of the dragged media: the storyline opens a gap for it

    // ---- motion -------------------------------------------------------------------------
    // Clip animations are offsets from the model layout that decay to zero, keyed by clip
    // id. Painting adds them; hit-testing, snapping and edits never see them.
    struct ClipAnim {
        motion::Tween dStart, dEnd;  // seconds added to the clip's start / end
        motion::Tween dTop;          // pixels added to the lane top
        motion::Tween appear{1, 1};  // 0 -> 1 opacity of an inserted clip
        bool running(double now) const {
            return dStart.running(now) || dEnd.running(now) || dTop.running(now) || appear.running(now);
        }
    };
    // Target geometry of a clip at the last layout sync (model plus drop gap).
    struct Shown {
        double start = 0, end = 0;  // seconds
        int lane = 0;
        double top = 0;  // px
    };
    // A deleted clip fading out where it was.
    struct Ghost {
        ObjectId id = 0;
        double start = 0, end = 0, top = 0, height = 0;
        QColor fill;
        QString name;
        motion::Tween fade;
    };
    // Zoom/scroll animation: painting interpolates from (px0, sc0) to the final zoom and
    // scroll, keeping the time under anchorX in place.
    struct ViewAnim {
        bool active = false;
        double px0 = 0, sc0 = 0, anchorX = 0;
        motion::Tween s;  // eased progress 0 -> 1
    };
    void syncLayout();
    void syncSelection();
    std::unordered_map<ObjectId, double> dropShifts(const std::vector<PlacedClip>& placed) const;
    double maxDropGapSec() const { return 0.4 * width() / pxPerSecond_; }  // the gap opens at most 40 % of the view
    QRectF paintRect(const PlacedClip& pc, double now, double shiftSec, double px, double sc, double* opacity) const;
    double selectionAmount(ObjectId id, bool selected, double now) const;
    double hoverAmount(ObjectId id, double now) const;
    void setHoverClip(ObjectId id);
    void setSnapLine(Ticks t);
    void displayView(double now, double* px, double* sc) const;
    void setView(double px, double scroll, double anchorX, double animMs);
    void zoomBy(double factor, double anchorX, double animMs);
    void setScroll(double value, double animMs);
    void startTicker();
    void animationTick();
    QRect playheadStrip(double x) const;

    motion::Ticker* ticker_ = nullptr;
    std::unordered_map<ObjectId, ClipAnim> clipAnims_;
    std::unordered_map<ObjectId, Shown> shown_;
    std::vector<Ghost> ghosts_;
    SnapshotPtr shownSnapshot_;   // model of shown_ (deleted clips' colour and name for their ghosts)
    ObjectId shownSequence_ = 0;  // the layout in shown_ belongs to this sequence ...
    uint64_t shownEpoch_ = 0;     // ... of this project
    std::set<ObjectId> shownSelection_;
    std::unordered_map<ObjectId, motion::Tween> selectionFade_;
    std::unordered_map<ObjectId, motion::Tween> hoverFade_;
    ObjectId hoverId_ = 0;
    Ticks fadingSnapLine_ = -1;
    motion::Tween snapFade_;
    ViewAnim view_;
    bool programmaticScroll_ = false;
};

}  // namespace vela
