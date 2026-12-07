#include "ScrubBar.h"

#include "Theme.h"

#include <QMouseEvent>
#include <QPainter>

#include <algorithm>

namespace vela {

namespace {
constexpr double kInset = 8.0;  // the track leaves room for the playhead knob at both ends
}

ScrubBar::ScrubBar(QWidget* parent) : QWidget(parent) {
    setObjectName("scrubBar");
    setFixedHeight(14);
    setCursor(Qt::PointingHandCursor);
    setToolTip(tr("Drag to move the playhead"));
}

void ScrubBar::setDuration(Ticks d) {
    if (d == duration_) return;
    duration_ = std::max<Ticks>(0, d);
    update();
}

void ScrubBar::setPosition(Ticks t) {
    if (t == position_) return;
    position_ = t;
    update();
}

void ScrubBar::setRange(TimeRange r) {
    if (r.start == range_.start && r.duration == range_.duration) return;
    range_ = r;
    update();
}

double ScrubBar::xOf(Ticks t) const {
    if (duration_ <= 0) return kInset;
    return kInset + (width() - 2 * kInset) * std::clamp(double(t) / double(duration_), 0.0, 1.0);
}

Ticks ScrubBar::timeAt(double x) const {
    const double f = std::clamp((x - kInset) / std::max(1.0, width() - 2 * kInset), 0.0, 1.0);
    return Ticks(f * double(duration_));
}

void ScrubBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(24, 24, 26));
    const double cy = height() / 2.0;
    const QRectF track(kInset, cy - 1.5, width() - 2 * kInset, 3);
    p.fillRect(track, QColor(58, 58, 64));
    if (duration_ <= 0) return;
    if (range_.duration > 0) {  // In/Out range, as in the timeline
        const double x0 = xOf(range_.start), x1 = xOf(range_.end());
        p.fillRect(QRectF(x0, cy - 3, std::max(2.0, x1 - x0), 6), QColor(247, 196, 32, 170));
    }
    const double x = xOf(position_);
    p.fillRect(QRectF(track.left(), track.top(), x - track.left(), track.height()), QColor(120, 150, 205));
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(QColor(20, 20, 22), 1));
    p.setBrush(theme::playhead());
    p.drawEllipse(QPointF(x, cy), 4.5, 4.5);
}

void ScrubBar::mousePressEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && duration_ > 0) emit seekRequested(qint64(timeAt(e->position().x())));
}

void ScrubBar::mouseMoveEvent(QMouseEvent* e) {
    if ((e->buttons() & Qt::LeftButton) && duration_ > 0) emit seekRequested(qint64(timeAt(e->position().x())));
}

}  // namespace vela
