#include "CurveEditor.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace vela {

namespace {
constexpr double kMargin = 8.0;      // canvas border (px)
constexpr double kHitRadius = 7.0;   // point grab distance (px)
constexpr double kMinGap = 2.0 / 255.0;  // keeps points apart in x (normalizeCurve merges closer ones)

const Curve kIdentity = {{0.0, 0.0}, {1.0, 1.0}};

QColor channelColor(int c, int alpha = 255) {
    switch (c) {
        case 1: return QColor(235, 80, 80, alpha);
        case 2: return QColor(90, 210, 100, alpha);
        case 3: return QColor(90, 140, 240, alpha);
        default: return QColor(225, 225, 230, alpha);
    }
}
}  // namespace

// ---- CurveCanvas -------------------------------------------------------------------------

CurveCanvas::CurveCanvas(CurveEditor* editor) : QWidget(editor), ed_(editor) {
    setObjectName("curveCanvas");
    setFocusPolicy(Qt::ClickFocus);
    setMouseTracking(false);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFixedHeight(200);
    setToolTip(tr("Drag points to shape the curve. Double-click to add a point; right-click a point "
                  "(or select it and press Delete) to remove it."));
}

bool CurveCanvas::event(QEvent* e) {
    // With a point selected, Delete/Backspace remove it instead of triggering the window's
    // Delete shortcut (which would delete the selected clip).
    if (e->type() == QEvent::ShortcutOverride) {
        auto* ke = static_cast<QKeyEvent*>(e);
        if ((ke->key() == Qt::Key_Delete || ke->key() == Qt::Key_Backspace) && ed_->selected_ >= 0) {
            e->accept();
            return true;
        }
    }
    return QWidget::event(e);
}

void CurveCanvas::paintEvent(QPaintEvent*) {
    QPainter p(this);
    ed_->paintCanvas(p);
}

void CurveCanvas::mousePressEvent(QMouseEvent* e) { ed_->press(e->position(), e->button()); }
void CurveCanvas::mouseMoveEvent(QMouseEvent* e) {
    if (e->buttons() & Qt::LeftButton) ed_->move(e->position());
}
void CurveCanvas::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton) ed_->release();
}
void CurveCanvas::mouseDoubleClickEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && ed_->pointAt(e->position()) < 0) ed_->addPointAt(e->position());
}
void CurveCanvas::keyPressEvent(QKeyEvent* e) {
    if ((e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && ed_->selected_ >= 0) {
        ed_->removePoint(ed_->selected_);
        e->accept();
        return;
    }
    QWidget::keyPressEvent(e);
}

// ---- CurveEditor -------------------------------------------------------------------------

CurveEditor::CurveEditor(QWidget* parent) : QWidget(parent) {
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(4);
    auto* row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    channelBox_ = new QComboBox;
    channelBox_->setObjectName("curveChannel");
    channelBox_->addItems({tr("Master (RGB)"), tr("Red"), tr("Green"), tr("Blue")});
    channelBox_->setToolTip(tr("Curve to edit: the master curve applies to R, G and B, then each channel's own curve"));
    reset_ = new QPushButton(tr("Reset"));
    reset_->setObjectName("curveReset");
    reset_->setToolTip(tr("Reset the selected channel's curve to a straight line"));
    row->addWidget(channelBox_, 1);
    row->addWidget(reset_);
    lay->addLayout(row);
    canvas_ = new CurveCanvas(this);
    lay->addWidget(canvas_);
    connect(channelBox_, &QComboBox::currentIndexChanged, this, [this](int i) {
        channel_ = Channel(std::clamp(i, 0, 3));
        selected_ = -1;
        canvas_->update();
    });
    connect(reset_, &QPushButton::clicked, this, &CurveEditor::reset);
}

void CurveEditor::setCurves(const CurveSet& set) {
    if (dragging()) return;
    if (set_ == set) return;
    set_ = set;
    if (selected_ >= int(displayedPoints().size())) selected_ = -1;
    canvas_->update();
}

void CurveEditor::setChannel(Channel c) { channelBox_->setCurrentIndex(int(c)); }

Curve& CurveEditor::curve(Channel c) {
    switch (c) {
        case Red: return set_.red;
        case Green: return set_.green;
        case Blue: return set_.blue;
        default: return set_.master;
    }
}
const Curve& CurveEditor::curve(Channel c) const { return const_cast<CurveEditor*>(this)->curve(c); }

Curve CurveEditor::displayedPoints() const {
    const Curve& c = curve(channel_);
    return c.empty() ? kIdentity : c;
}

QPointF CurveEditor::toWidget(double x, double y) const {
    const double w = canvas_->width() - 2 * kMargin, h = canvas_->height() - 2 * kMargin;
    return {kMargin + x * w, kMargin + (1.0 - y) * h};
}

QPointF CurveEditor::toCurve(const QPointF& p) const {
    const double w = std::max(1.0, canvas_->width() - 2 * kMargin), h = std::max(1.0, canvas_->height() - 2 * kMargin);
    return {std::clamp((p.x() - kMargin) / w, 0.0, 1.0), std::clamp(1.0 - (p.y() - kMargin) / h, 0.0, 1.0)};
}

int CurveEditor::pointAt(const QPointF& pos) const {
    const Curve pts = displayedPoints();
    int best = -1;
    double bestD = kHitRadius;
    for (int i = 0; i < int(pts.size()); ++i) {
        const QPointF q = toWidget(pts[size_t(i)].x, pts[size_t(i)].y);
        const double d = std::hypot(q.x() - pos.x(), q.y() - pos.y());
        if (d <= bestD) {
            bestD = d;
            best = i;
        }
    }
    return best;
}

void CurveEditor::press(const QPointF& pos, Qt::MouseButton button) {
    const int i = pointAt(pos);
    if (button == Qt::RightButton) {
        if (i >= 0) removePoint(i);
        return;
    }
    if (button != Qt::LeftButton) return;
    selected_ = i;
    canvas_->update();
    if (i < 0) return;
    if (curve(channel_).empty()) curve(channel_) = kIdentity;  // start editing the shown default
    dragIndex_ = i;
    dragChanged_ = false;
    emit dragStarted();
}

void CurveEditor::move(const QPointF& pos) {
    if (dragIndex_ < 0) return;
    Curve& c = curve(channel_);
    if (dragIndex_ >= int(c.size())) return;
    const QPointF v = toCurve(pos);
    const size_t i = size_t(dragIndex_);
    // Points keep their order: x stays between the neighbours.
    const double lo = i > 0 ? c[i - 1].x + kMinGap : 0.0;
    const double hi = i + 1 < c.size() ? c[i + 1].x - kMinGap : 1.0;
    CurvePoint np{lo <= hi ? std::clamp(v.x(), lo, hi) : c[i].x, v.y()};
    if (np == c[i]) return;
    c[i] = np;
    dragChanged_ = true;
    canvas_->update();
    emit dragMoved(set_);
}

void CurveEditor::release() {
    if (dragIndex_ < 0) return;
    dragIndex_ = -1;
    emit dragFinished(set_, dragChanged_);
    dragChanged_ = false;
}

void CurveEditor::addPointAt(const QPointF& pos) {
    Curve& c = curve(channel_);
    if (c.empty()) c = kIdentity;
    if (int(c.size()) >= kMaxCurvePoints) return;
    const QPointF v = toCurve(pos);
    for (const auto& q : c)
        if (std::abs(q.x - v.x()) < kMinGap) return;  // too close to an existing point
    CurvePoint np{v.x(), v.y()};
    auto it = std::lower_bound(c.begin(), c.end(), np.x, [](const CurvePoint& a, double x) { return a.x < x; });
    selected_ = int(it - c.begin());
    c.insert(it, np);
    canvas_->update();
    emit curvesEdited(set_, tr("Add Curve Point"));
}

void CurveEditor::removePoint(int index) {
    Curve& c = curve(channel_);
    if (c.empty()) c = kIdentity;
    if (index < 0 || index >= int(c.size()) || c.size() <= 2) return;  // a curve keeps two points
    c.erase(c.begin() + index);
    selected_ = -1;
    canvas_->update();
    emit curvesEdited(set_, tr("Remove Curve Point"));
}

void CurveEditor::reset() {
    Curve& c = curve(channel_);
    if (c.empty()) return;
    c.clear();
    selected_ = -1;
    canvas_->update();
    emit curvesEdited(set_, tr("Reset Curve"));
}

void CurveEditor::paintCanvas(QPainter& p) const {
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF area(kMargin, kMargin, canvas_->width() - 2 * kMargin, canvas_->height() - 2 * kMargin);
    p.fillRect(canvas_->rect(), QColor(24, 24, 28));
    p.setPen(QPen(QColor(56, 56, 64), 1));
    for (int k = 0; k <= 4; ++k) {
        const double fx = area.left() + area.width() * k / 4.0, fy = area.top() + area.height() * k / 4.0;
        p.drawLine(QPointF(fx, area.top()), QPointF(fx, area.bottom()));
        p.drawLine(QPointF(area.left(), fy), QPointF(area.right(), fy));
    }
    p.setPen(QPen(QColor(70, 70, 80), 1, Qt::DashLine));
    p.drawLine(area.bottomLeft(), area.topRight());
    auto drawCurve = [&](const Curve& c, const QColor& col, double width) {
        QPainterPath path;
        constexpr int kSteps = 128;
        for (int s = 0; s <= kSteps; ++s) {
            const double x = double(s) / kSteps;
            const QPointF q = toWidget(x, evalCurve(c, x));
            if (s == 0) path.moveTo(q);
            else path.lineTo(q);
        }
        p.setPen(QPen(col, width));
        p.drawPath(path);
    };
    // Other channels faintly, the edited one on top with its points.
    for (int ch = 0; ch < 4; ++ch)
        if (ch != int(channel_) && !curve(Channel(ch)).empty()) drawCurve(curve(Channel(ch)), channelColor(ch, 90), 1.0);
    const Curve pts = displayedPoints();
    drawCurve(pts, channelColor(int(channel_)), 1.8);
    for (int i = 0; i < int(pts.size()); ++i) {
        const QPointF q = toWidget(pts[size_t(i)].x, pts[size_t(i)].y);
        const QRectF r(q.x() - 4, q.y() - 4, 8, 8);
        p.setPen(QPen(channelColor(int(channel_)), 1.5));
        p.setBrush(i == selected_ ? channelColor(int(channel_)) : QColor(24, 24, 28));
        p.drawRect(r);
    }
}

}  // namespace vela
