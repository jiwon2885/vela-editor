// Thin scrub bar under the viewer (like Premiere Pro's monitor): the whole duration of what
// the viewer shows, the playhead, and the In/Out range; click or drag to move the playhead.
#pragma once

#include "vela/core/Time.h"

#include <QWidget>

namespace vela {

class ScrubBar : public QWidget {
    Q_OBJECT
public:
    explicit ScrubBar(QWidget* parent = nullptr);

    void setDuration(Ticks d);
    void setPosition(Ticks t);
    void setRange(TimeRange r);  // duration 0 = none
    Ticks duration() const { return duration_; }

    QSize sizeHint() const override { return {200, 14}; }

signals:
    void seekRequested(qint64 t);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;

private:
    double xOf(Ticks t) const;
    Ticks timeAt(double x) const;

    Ticks duration_ = 0, position_ = 0;
    TimeRange range_{0, 0};
};

}  // namespace vela
