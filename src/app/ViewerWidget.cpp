#include "ViewerWidget.h"

#include <QElapsedTimer>
#include <QPainter>
#include <QResizeEvent>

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

}  // namespace vela
