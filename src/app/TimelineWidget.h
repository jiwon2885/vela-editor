#pragma once

#include "Document.h"

#include <QScrollBar>
#include <QWidget>

#include <optional>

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
    void zoomIn();
    void zoomOut();
    void zoomToFit();
    void setFollowPlayhead(bool on) { follow_ = on; }
    void setSkimming(bool on);
    void setMediaCache(MediaCache* cache);
    bool skimming() const { return skimming_; }
    // Skimmer position while the pointer is over the timeline, else -1. Keyboard edits
    // use the skimmer when present (FCP rule), otherwise the playhead.
    Ticks skimTime() const { return skimTime_; }
    // On-screen rectangle of a clip (empty if not found); used by GUI tests and tooltips.
    QRectF clipRectFor(ObjectId id) const;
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

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void leaveEvent(QEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dragMoveEvent(QDragMoveEvent*) override;
    void dragLeaveEvent(QDragLeaveEvent*) override;
    void dropEvent(QDropEvent*) override;

private:
    PaintStats paintStats_;
    enum class Drag { None, Scrub, TrimStart, TrimEnd, Roll, MovePrimary, MoveConnected, Slip, Slide, Pending, RangeSelect };
    struct Hit {
        ObjectId id = 0;
        PlacedClip placed;
        enum Part { Body, StartEdge, EndEdge } part = Body;
    };

    double xOf(Ticks t) const;
    Ticks timeAt(double x) const;
    Ticks frameSnap(Ticks t) const;
    Ticks snapTime(Ticks t, ObjectId ignore, bool* snapped = nullptr) const;
    int laneY(int lane) const;   // top of lane row
    int laneHeight(int lane) const;
    int laneAt(int y) const;
    void paintClipContents(QPainter& p, const PlacedClip& pc, const QRectF& body, const Asset& a);
    void paintClipBadges(QPainter& p, const PlacedClip& pc, const QRectF& body);
    QRectF clipRect(const PlacedClip& pc) const;
    std::optional<Hit> hitTest(QPointF p) const;
    void updateScrollRange();
    void ensurePlayheadVisible();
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
    Ticks pressTime_ = 0;
    Ticks snapLine_ = -1;
    double hoverX_ = -1;
    bool skimming_ = true;
    Ticks skimTime_ = -1;

    // Drop preview from the media browser.
    bool dropActive_ = false;
    Ticks dropTime_ = 0;
    int dropLane_ = 0;
};

}  // namespace vela
