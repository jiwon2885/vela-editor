#include "ScopesWidget.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cstring>

namespace vela {

namespace {
constexpr int kMinIntervalMs = 100;  // at most ~10 scope updates per second
constexpr int kMaxSourceWidth = 480; // scopes need no more detail than this
}  // namespace

ScopesWidget::ScopesWidget(QWidget* parent) : QWidget(parent) {
    setObjectName("videoScopes");
    setMinimumSize(220, 160);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(6, 6, 6, 6);
    auto* bar = new QHBoxLayout;
    auto* label = new QLabel(tr("Scope"));
    type_ = new QComboBox;
    type_->setObjectName("scopeType");
    type_->addItem(tr("Histogram"), int(ScopeType::Histogram));
    type_->addItem(tr("Waveform"), int(ScopeType::Waveform));
    type_->addItem(tr("RGB Parade"), int(ScopeType::RGBParade));
    type_->addItem(tr("Vectorscope"), int(ScopeType::Vectorscope));
    type_->setCurrentIndex(1);
    bar->addWidget(label);
    bar->addWidget(type_, 1);
    lay->addLayout(bar);
    lay->addStretch(1);
    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    connect(timer_, &QTimer::timeout, this, &ScopesWidget::recompute);
    connect(type_, &QComboBox::currentIndexChanged, this, [this] { recompute(); });
}

ScopeType ScopesWidget::scopeType() const { return ScopeType(type_->currentData().toInt()); }

void ScopesWidget::setScopeType(ScopeType t) {
    int i = type_->findData(int(t));
    if (i >= 0) type_->setCurrentIndex(i);
}

void ScopesWidget::setFrame(const QImage& frame) {
    frame_ = frame;  // implicitly shared: no copy
    dirty_ = true;
    schedule();
}

void ScopesWidget::schedule() {
    if (!isVisible() || !dirty_) return;
    if (!sinceLast_.isValid() || sinceLast_.elapsed() >= kMinIntervalMs) {
        recompute();
    } else if (!timer_->isActive()) {
        timer_->start(int(kMinIntervalMs - sinceLast_.elapsed()));
    }
}

QRect ScopesWidget::scopeArea() const {
    int top = type_->geometry().bottom() + 8;
    return QRect(6, top, std::max(1, width() - 12), std::max(1, height() - top - 6));
}

void ScopesWidget::recompute() {
    if (!isVisible() || frame_.isNull()) return;
    sinceLast_.restart();
    dirty_ = false;
    QImage src = frame_;
    if (src.width() > kMaxSourceWidth) src = src.scaledToWidth(kMaxSourceWidth, Qt::FastTransformation);
    if (src.format() != QImage::Format_RGBA8888) src = src.convertToFormat(QImage::Format_RGBA8888);
    Image in(src.width(), src.height());
    for (int y = 0; y < src.height(); ++y) std::memcpy(in.row(y), src.constScanLine(y), size_t(src.width()) * 4);
    const QRect area = scopeArea();
    const int w = std::clamp(area.width(), 64, 768);
    const int h = std::clamp(area.height(), 64, 512);
    Image out = renderScope(in, scopeType(), w, h);
    if (out.empty()) return;
    QImage img(out.width, out.height, QImage::Format_RGBA8888);
    for (int y = 0; y < out.height; ++y) std::memcpy(img.scanLine(y), out.row(y), size_t(out.width) * 4);
    scope_ = img;
    ++updates_;
    update();
}

void ScopesWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(20, 20, 23));
    const QRect area = scopeArea();
    if (scope_.isNull()) {
        p.setPen(QColor(140, 140, 148));
        p.drawText(area, Qt::AlignCenter, tr("No picture"));
        return;
    }
    QSize s = scope_.size().scaled(area.size(), Qt::KeepAspectRatio);
    QRect target(area.left() + (area.width() - s.width()) / 2, area.top() + (area.height() - s.height()) / 2, s.width(),
                 s.height());
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.drawImage(target, scope_);
}

void ScopesWidget::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    dirty_ = true;
    QTimer::singleShot(0, this, [this] { schedule(); });
}

void ScopesWidget::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    dirty_ = true;
    schedule();
}

}  // namespace vela
