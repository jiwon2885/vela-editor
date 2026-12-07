#include "ViewerWidget.h"

#include <QElapsedTimer>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QTransform>

#include <algorithm>

namespace vela {

ViewerWidget::ViewerWidget(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_OpaquePaintEvent);
    setMinimumSize(240, 135);
}

void ViewerWidget::setFrame(const QImage& img) {
    frame_ = img;
    newFrame_ = true;
    update();
}

void ViewerWidget::setAspect(int w, int h) {
    if (w <= 0 || h <= 0) return;
    aspectW_ = w;
    aspectH_ = h;
    update();
}

void ViewerWidget::setOverlayText(const QString& text) {
    overlay_ = text;
    update();
}

QRect ViewerWidget::imageRect() const {
    QRect area = rect().adjusted(8, 8, -8, -8);
    double s = std::min(double(area.width()) / aspectW_, double(area.height()) / aspectH_);
    int w = int(aspectW_ * s), h = int(aspectH_ * s);
    return {area.x() + (area.width() - w) / 2, area.y() + (area.height() - h) / 2, w, h};
}

void ViewerWidget::paintEvent(QPaintEvent*) {
    QElapsedTimer timer;
    timer.start();
    QPainter p(this);
    p.fillRect(rect(), QColor(22, 22, 24));
    QRect r = imageRect();
    p.fillRect(r, Qt::black);
    if (!frame_.isNull()) {
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawImage(r, frame_);
    }
    if (!box_.isEmpty()) {
        // Transform box: outline, corner handles and the centre, legible on any picture.
        const QPolygonF poly = boxPolygon();
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(0, 0, 0, 140), 3));
        p.drawPolygon(poly);
        p.setPen(QPen(QColor(255, 255, 255, 230), 1.2));
        p.drawPolygon(poly);
        for (const QPointF& c : poly) {
            p.setPen(QPen(QColor(20, 20, 22), 1));
            p.setBrush(QColor(250, 250, 252));
            p.drawRect(QRectF(c.x() - 4, c.y() - 4, 8, 8));
        }
        const QPointF mid = toWidget(box_.center());
        p.setPen(QPen(QColor(255, 255, 255, 220), 1.2));
        p.drawLine(mid - QPointF(6, 0), mid + QPointF(6, 0));
        p.drawLine(mid - QPointF(0, 6), mid + QPointF(0, 6));
        p.setRenderHint(QPainter::Antialiasing, false);
    }
    if (!overlay_.isEmpty()) {
        p.setPen(QColor(150, 150, 155));
        p.drawText(r, Qt::AlignCenter | Qt::TextWordWrap, overlay_);
    }
    p.end();
    if (newFrame_ && !frame_.isNull()) ++stats_.framesPainted;
    newFrame_ = false;
    const double ms = double(timer.nsecsElapsed()) * 1e-6;
    ++stats_.paints;
    stats_.paintSumMs += ms;
    stats_.paintMaxMs = std::max(stats_.paintMaxMs, ms);
}

void ViewerWidget::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    QRect r = imageRect();
    double dpr = devicePixelRatioF();
    emit resized(QSize(int(r.width() * dpr), int(r.height() * dpr)));
}

void ViewerWidget::setTransformBox(const QRectF& box, double rotationDeg) {
    if (box == box_ && rotationDeg == boxRotation_) return;
    box_ = box;
    boxRotation_ = rotationDeg;
    setCursor(box_.isEmpty() ? Qt::ArrowCursor : Qt::SizeAllCursor);
    update();
}

QPointF ViewerWidget::toWidget(QPointF f) const {
    const QRect r = imageRect();
    return {r.x() + f.x() * r.width(), r.y() + f.y() * r.height()};
}

QPointF ViewerWidget::toFrame(QPointF w) const {
    const QRect r = imageRect();
    return {(w.x() - r.x()) / std::max(1, r.width()), (w.y() - r.y()) / std::max(1, r.height())};
}

QPolygonF ViewerWidget::boxPolygon() const {
    // Rotation is about the centre and counter-clockwise for positive angles (+y up in the model).
    const QPointF c = toWidget(box_.center());
    const QRect r = imageRect();
    const double hw = box_.width() * r.width() / 2, hh = box_.height() * r.height() / 2;
    QTransform t;
    t.translate(c.x(), c.y());
    t.rotate(-boxRotation_);
    return t.map(QPolygonF({QPointF(-hw, -hh), QPointF(hw, -hh), QPointF(hw, hh), QPointF(-hw, hh)}));
}

void ViewerWidget::mousePressEvent(QMouseEvent* e) {
    if (box_.isEmpty() || e->button() != Qt::LeftButton) return QWidget::mousePressEvent(e);
    const QPointF pos = e->position();
    const QPolygonF poly = boxPolygon();
    boxDrag_ = BoxDrag::None;
    for (const QPointF& c : poly)
        if (QLineF(c, pos).length() <= 9) boxDrag_ = BoxDrag::Scale;
    if (boxDrag_ == BoxDrag::None && poly.containsPoint(pos, Qt::OddEvenFill)) boxDrag_ = BoxDrag::Move;
    if (boxDrag_ == BoxDrag::None) return;
    pressFrame_ = toFrame(pos);
    pressDistance_ = std::max(2.0, QLineF(toWidget(box_.center()), pos).length());
    emit transformStarted();
}

void ViewerWidget::mouseMoveEvent(QMouseEvent* e) {
    if (boxDrag_ == BoxDrag::None) return QWidget::mouseMoveEvent(e);
    const QPointF pos = e->position();
    if (boxDrag_ == BoxDrag::Move) {
        emit transformChanged(toFrame(pos) - pressFrame_, 1.0);
    } else {
        const double d = QLineF(toWidget(box_.center()), pos).length();
        emit transformChanged(QPointF(0, 0), std::max(0.01, d / pressDistance_));
    }
}

void ViewerWidget::mouseReleaseEvent(QMouseEvent* e) {
    if (boxDrag_ == BoxDrag::None) return QWidget::mouseReleaseEvent(e);
    boxDrag_ = BoxDrag::None;
    emit transformFinished();
}

}  // namespace vela
