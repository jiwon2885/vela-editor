#pragma once

#include <QImage>
#include <QWidget>

namespace vela {

// Displays the current preview frame letterboxed on a neutral background.
class ViewerWidget : public QWidget {
    Q_OBJECT
public:
    explicit ViewerWidget(QWidget* parent = nullptr);
    void setFrame(const QImage& img);
    void setAspect(int w, int h);
    void setOverlayText(const QString& text);
    QSize sizeHint() const override { return {640, 360}; }
    QRect imageRect() const;
    // Paint measurements (benchmarks): frames actually painted and time spent painting.
    struct PaintStats {
        int framesPainted = 0;  // paints that showed a frame not painted before
        int paints = 0;
        double paintSumMs = 0;
        double paintMaxMs = 0;
    };
    PaintStats paintStats() const { return stats_; }
    void resetPaintStats() { stats_ = {}; }

    // On-screen transform controls (Final Cut Pro's Transform, Shift+T): a box around the
    // selected clip's picture in frame units (0..1, origin top-left, +y down), rotated by
    // `rotationDeg` about its centre; drag inside to move it, drag a corner to scale it.
    // Hidden when `box` is empty.
    void setTransformBox(const QRectF& box, double rotationDeg);
    QRectF transformBox() const { return box_; }

signals:
    void resized(QSize devicePixels);
    // Drag of the transform box: started, moved (offset of the box centre in frame units, +y
    // down, and the scale factor relative to the start), finished.
    void transformStarted();
    void transformChanged(QPointF offset, double scaleFactor);
    void transformFinished();

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;

private:
    QPointF toWidget(QPointF frame) const;  // frame units -> widget pixels
    QPointF toFrame(QPointF widget) const;
    QPolygonF boxPolygon() const;           // the box's corners in widget pixels
    QRectF box_;
    double boxRotation_ = 0;
    enum class BoxDrag { None, Move, Scale } boxDrag_ = BoxDrag::None;
    QPointF pressFrame_;
    double pressDistance_ = 1;

    QImage frame_;
    int aspectW_ = 16, aspectH_ = 9;
    QString overlay_;
    bool newFrame_ = false;
    PaintStats stats_;
};

}  // namespace vela
