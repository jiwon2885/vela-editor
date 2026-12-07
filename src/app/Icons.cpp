#include "Icons.h"

#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

namespace vela::icons {

namespace {

// Draws icon `id` into a 24x24 logical box.
void draw(QPainter& p, Id id, const QColor& fg) {
    p.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(fg, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    auto tri = [&](QPointF a, QPointF b, QPointF c) {
        QPainterPath path;
        path.moveTo(a);
        path.lineTo(b);
        path.lineTo(c);
        path.closeSubpath();
        p.fillPath(path, fg);
    };
    switch (id) {
        case Id::Play: tri({8, 5}, {19, 12}, {8, 19}); break;
        case Id::Pause:
            p.fillRect(QRectF(7, 5, 3.5, 14), fg);
            p.fillRect(QRectF(13.5, 5, 3.5, 14), fg);
            break;
        case Id::GoStart:
            p.fillRect(QRectF(5, 6, 2.2, 12), fg);
            tri({18, 6}, {9, 12}, {18, 18});
            break;
        case Id::GoEnd:
            p.fillRect(QRectF(16.8, 6, 2.2, 12), fg);
            tri({6, 6}, {15, 12}, {6, 18});
            break;
        case Id::StepBack:
            tri({15, 7}, {9, 12}, {15, 17});
            p.drawLine(QPointF(7, 7), QPointF(7, 17));
            break;
        case Id::StepForward:
            tri({9, 7}, {15, 12}, {9, 17});
            p.drawLine(QPointF(17, 7), QPointF(17, 17));
            break;
        case Id::SelectTool: {
            QPainterPath a;
            a.moveTo(7, 4);
            a.lineTo(7, 19);
            a.lineTo(11, 15.5);
            a.lineTo(14, 21);
            a.lineTo(16.5, 20);
            a.lineTo(13.5, 14.5);
            a.lineTo(18.5, 14.5);
            a.closeSubpath();
            p.fillPath(a, fg);
            break;
        }
        case Id::TrimTool:  // two facing brackets around an edit point
            p.drawPolyline(QPolygonF({QPointF(10, 5), QPointF(6, 5), QPointF(6, 19), QPointF(10, 19)}));
            p.drawPolyline(QPolygonF({QPointF(14, 5), QPointF(18, 5), QPointF(18, 19), QPointF(14, 19)}));
            p.drawLine(QPointF(12, 8), QPointF(12, 16));
            break;
        case Id::BladeTool: {
            QPainterPath b;  // razor blade
            b.moveTo(5, 19);
            b.lineTo(15, 5);
            b.lineTo(19, 8);
            b.lineTo(9, 21);
            b.closeSubpath();
            p.drawPath(b);
            p.drawLine(QPointF(10, 13), QPointF(13.5, 15.5));
            break;
        }
        case Id::RangeTool:
            p.drawLine(QPointF(5, 6), QPointF(5, 18));
            p.drawLine(QPointF(19, 6), QPointF(19, 18));
            p.fillRect(QRectF(7, 10, 10, 4), fg);
            break;
        case Id::Snapping: {  // magnet
            QPainterPath m;
            m.moveTo(7, 5);
            m.lineTo(7, 13);
            m.arcTo(QRectF(7, 8, 10, 10), 180, 180);
            m.lineTo(17, 5);
            p.setPen(QPen(fg, 3, Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin));
            p.drawPath(m);
            p.fillRect(QRectF(5.5, 4, 3, 3), fg.darker(160));
            p.fillRect(QRectF(15.5, 4, 3, 3), fg.darker(160));
            break;
        }
        case Id::Skimming:
            p.drawLine(QPointF(12, 4), QPointF(12, 20));
            p.drawRect(QRectF(5, 8, 14, 8));
            break;
        case Id::ZoomIn:
        case Id::ZoomOut:
            p.drawEllipse(QRectF(5, 5, 10, 10));
            p.drawLine(QPointF(13.5, 13.5), QPointF(19, 19));
            p.drawLine(QPointF(7.5, 10), QPointF(12.5, 10));
            if (id == Id::ZoomIn) p.drawLine(QPointF(10, 7.5), QPointF(10, 12.5));
            break;
        case Id::ColorAdjust: {  // palette: a rounded blob with three colour dots
            QPainterPath pal;
            pal.addEllipse(QRectF(3.5, 4.5, 17, 15));
            QPainterPath hole;
            hole.addEllipse(QRectF(13, 13, 5, 5));
            p.drawPath(pal.subtracted(hole));
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(236, 96, 84));
            p.drawEllipse(QRectF(7, 8, 3.4, 3.4));
            p.setBrush(QColor(245, 197, 66));
            p.drawEllipse(QRectF(11.5, 6.8, 3.4, 3.4));
            p.setBrush(QColor(84, 160, 240));
            p.drawEllipse(QRectF(7.5, 13, 3.4, 3.4));
            break;
        }
        case Id::Transform:  // a box with corner handles
            p.drawRect(QRectF(6, 6, 12, 12));
            for (QPointF c : {QPointF(6, 6), QPointF(18, 6), QPointF(18, 18), QPointF(6, 18)}) p.fillRect(QRectF(c.x() - 2, c.y() - 2, 4, 4), fg);
            break;
        case Id::ZoomFit:
            p.drawPolyline(QPolygonF({QPointF(5, 9), QPointF(5, 5), QPointF(9, 5)}));
            p.drawPolyline(QPolygonF({QPointF(15, 5), QPointF(19, 5), QPointF(19, 9)}));
            p.drawPolyline(QPolygonF({QPointF(19, 15), QPointF(19, 19), QPointF(15, 19)}));
            p.drawPolyline(QPolygonF({QPointF(9, 19), QPointF(5, 19), QPointF(5, 15)}));
            break;
        case Id::Append:  // block added at the end of a row
            p.drawRect(QRectF(3, 9, 6, 6));
            p.drawRect(QRectF(10, 9, 5, 6));
            p.fillRect(QRectF(16.5, 9, 5, 6), fg);
            break;
        case Id::Insert:
            p.drawRect(QRectF(3, 9, 5, 6));
            p.fillRect(QRectF(9.5, 9, 5, 6), fg);
            p.drawRect(QRectF(16, 9, 5, 6));
            tri({10, 4}, {14, 4}, {12, 7});
            break;
        case Id::Connect:
            p.drawRect(QRectF(3, 13, 18, 6));
            p.fillRect(QRectF(9, 5, 8, 5), fg);
            p.drawLine(QPointF(10, 10), QPointF(10, 13));
            break;
        case Id::Overwrite:
            p.drawRect(QRectF(3, 13, 18, 6));
            p.fillRect(QRectF(8, 13, 8, 6), fg);
            tri({10, 6}, {14, 6}, {12, 10});
            break;
    }
}

class Engine : public QIconEngine {
public:
    explicit Engine(Id id) : id_(id) {}
    void paint(QPainter* p, const QRect& rect, QIcon::Mode mode, QIcon::State state) override {
        QColor fg = mode == QIcon::Disabled ? QColor(100, 100, 108)
                    : state == QIcon::On    ? QColor(242, 170, 60)
                    : mode == QIcon::Active ? QColor(255, 255, 255)
                                            : QColor(214, 214, 222);
        p->save();
        p->translate(rect.topLeft());
        p->scale(rect.width() / 24.0, rect.height() / 24.0);
        draw(*p, id_, fg);
        p->restore();
    }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        return scaledPixmap(size, mode, state, 1.0);
    }
    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state, qreal scale) override {
        QPixmap pm(size * scale);
        pm.setDevicePixelRatio(scale);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(0, 0), size), mode, state);
        return pm;
    }
    QIconEngine* clone() const override { return new Engine(id_); }

private:
    Id id_;
};

}  // namespace

QIcon icon(Id id) { return QIcon(new Engine(id)); }

}  // namespace vela::icons
