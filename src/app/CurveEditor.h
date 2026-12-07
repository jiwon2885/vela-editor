// Curve editor for the "curves" effect (vela/media/Effects.h CurveSet): a channel selector
// (Master / Red / Green / Blue), a reset button and a canvas showing the monotone cubic
// curves. On the canvas: drag a point to move it, double-click empty space to add a point,
// right-click a point (or select it and press Delete) to remove it.
//
// The editor only edits its own copy; the owner turns its signals into document edits:
// a drag is one gesture (dragStarted, dragMoved... for live preview, dragFinished), the
// other edits are single steps (curvesEdited).
#pragma once

#include "vela/media/Effects.h"

#include <QWidget>

class QComboBox;
class QPushButton;

namespace vela {

class CurveEditor;

// The drawing/interaction area (object name "curveCanvas").
class CurveCanvas : public QWidget {
public:
    explicit CurveCanvas(CurveEditor* editor);
    QSize sizeHint() const override { return {220, 200}; }
    QSize minimumSizeHint() const override { return {120, 120}; }

protected:
    bool event(QEvent* e) override;  // Delete/Backspace go to the canvas, not to menu shortcuts
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;

private:
    CurveEditor* ed_;
};

class CurveEditor : public QWidget {
    Q_OBJECT
public:
    enum Channel { Master = 0, Red = 1, Green = 2, Blue = 3 };
    explicit CurveEditor(QWidget* parent = nullptr);

    // Shows `set` (ignored while a drag is in progress, so live updates do not fight it).
    void setCurves(const CurveSet& set);
    const CurveSet& curves() const { return set_; }
    Channel channel() const { return channel_; }
    void setChannel(Channel c);
    bool dragging() const { return dragIndex_ >= 0; }
    int selectedPoint() const { return selected_; }
    CurveCanvas* canvas() const { return canvas_; }
    // Points of the current channel as displayed (an empty curve shows (0,0)-(1,1)).
    Curve displayedPoints() const;
    // Canvas widget coordinates of a curve point (tests, tooltips).
    QPointF toWidget(double x, double y) const;

signals:
    void dragStarted();
    void dragMoved(const vela::CurveSet& set);                  // live preview while dragging
    void dragFinished(const vela::CurveSet& set, bool changed);  // mouse release
    void curvesEdited(const vela::CurveSet& set, const QString& label);  // add / remove / reset

private:
    friend class CurveCanvas;
    Curve& curve(Channel c);
    const Curve& curve(Channel c) const;
    QPointF toCurve(const QPointF& widget) const;
    int pointAt(const QPointF& widget) const;
    void press(const QPointF& pos, Qt::MouseButton button);
    void move(const QPointF& pos);
    void release();
    void addPointAt(const QPointF& pos);
    void removePoint(int index);
    void reset();
    void paintCanvas(QPainter& p) const;

    CurveSet set_;
    Channel channel_ = Master;
    QComboBox* channelBox_;
    QPushButton* reset_;
    CurveCanvas* canvas_;
    int selected_ = -1;
    int dragIndex_ = -1;
    bool dragChanged_ = false;
};

}  // namespace vela
