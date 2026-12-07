#include "TimelineWidget.h"

#include "MediaCache.h"
#include "Theme.h"

#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace vela {

namespace {
constexpr int kRulerH = 26;
constexpr int kTopPad = 10;
constexpr int kConnH = 34;
constexpr int kPrimaryH = 58;
constexpr int kLaneGap = 4;
constexpr int kEdgePx = 7;
constexpr int kSnapPx = 8;
constexpr int kScrollH = 14;

std::vector<ObjectId> decodeIds(const QByteArray& data) {
    std::vector<ObjectId> ids;
    for (const auto& part : data.split(','))
        if (bool ok = false; !part.isEmpty()) {
            ObjectId id = part.toULongLong(&ok);
            if (ok) ids.push_back(id);
        }
    return ids;
}
}  // namespace

TimelineWidget::TimelineWidget(Document* doc, QWidget* parent) : QWidget(parent), doc_(doc) {
    setMouseTracking(true);
    setAcceptDrops(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumHeight(180);
    hbar_ = new QScrollBar(Qt::Horizontal, this);
    connect(hbar_, &QScrollBar::valueChanged, this, [this](int v) {
        scrollX_ = v;
        update();
    });
    connect(doc_, &Document::changed, this, [this] {
        computeLaneExtents();
        updateScrollRange();
        update();
    });
    connect(doc_, &Document::selectionChanged, this, qOverload<>(&QWidget::update));
    connect(doc_, &Document::rangeChanged, this, qOverload<>(&QWidget::update));
    computeLaneExtents();
}

// ---------------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------------

double TimelineWidget::xOf(Ticks t) const { return ticksToSeconds(t) * pxPerSecond_ - scrollX_; }

Ticks TimelineWidget::timeAt(double x) const { return secondsToTicks((x + scrollX_) / pxPerSecond_); }

Ticks TimelineWidget::frameSnap(Ticks t) const {
    return std::max<Ticks>(0, doc_->sequence().format.frameRate.roundToFrame(t));
}

void TimelineWidget::computeLaneExtents() {
    maxLaneAbove_ = 1;
    maxLaneBelow_ = 1;
    for (const auto& pc : layoutSequence(doc_->sequence())) {
        if (pc.lane > 0) maxLaneAbove_ = std::max(maxLaneAbove_, pc.lane + 1);
        if (pc.lane < 0) maxLaneBelow_ = std::max(maxLaneBelow_, -pc.lane + 1);
    }
    maxLaneAbove_ = std::min(maxLaneAbove_, 12);
    maxLaneBelow_ = std::min(maxLaneBelow_, 12);
}

int TimelineWidget::laneHeight(int lane) const { return lane == 0 ? kPrimaryH : kConnH; }

int TimelineWidget::laneY(int lane) const {
    int top = kRulerH + kTopPad;
    // Keep the primary storyline roughly centred when there is room.
    int content = maxLaneAbove_ * (kConnH + kLaneGap) + kPrimaryH + kLaneGap + maxLaneBelow_ * (kConnH + kLaneGap);
    int avail = height() - kScrollH - top;
    if (content < avail) top += (avail - content) / 3;
    if (lane > 0) return top + (maxLaneAbove_ - lane) * (kConnH + kLaneGap);
    int primaryTop = top + maxLaneAbove_ * (kConnH + kLaneGap);
    if (lane == 0) return primaryTop;
    return primaryTop + kPrimaryH + kLaneGap + (-lane - 1) * (kConnH + kLaneGap);
}

int TimelineWidget::laneAt(int y) const {
    int p0 = laneY(0);
    if (y >= p0 && y < p0 + kPrimaryH) return 0;
    if (y < p0) return std::max(1, (p0 - y + kConnH + kLaneGap - 1) / (kConnH + kLaneGap));
    int below = y - (p0 + kPrimaryH + kLaneGap);
    return -std::max(1, below / (kConnH + kLaneGap) + 1);
}

QRectF TimelineWidget::clipRect(const PlacedClip& pc) const {
    double x0 = xOf(pc.range.start), x1 = xOf(pc.range.end());
    int y = laneY(pc.lane);
    return QRectF(x0, y, std::max(1.0, x1 - x0), laneHeight(pc.lane));
}

QRectF TimelineWidget::clipRectFor(ObjectId id) const {
    for (const auto& pc : layoutSequence(doc_->sequence()))
        if (pc.clip->id == id) return clipRect(pc);
    return {};
}

std::optional<TimelineWidget::Hit> TimelineWidget::hitTest(QPointF p) const {
    auto placed = layoutSequence(doc_->sequence());
    // Connected clips are drawn on top: test them first.
    std::stable_sort(placed.begin(), placed.end(), [](const auto& a, const auto& b) { return a.depth > b.depth; });
    for (const auto& pc : placed) {
        if (pc.clip->isStoryline()) {
            QRectF r = clipRect(pc);
            if (QRectF(r.left(), r.top() - 4, r.width(), 6).contains(p)) {
                Hit h;
                h.id = pc.clip->id;
                h.placed = pc;
                return h;
            }
            continue;
        }
        QRectF r = clipRect(pc);
        if (!r.adjusted(-kEdgePx / 2.0, 0, kEdgePx / 2.0, 0).contains(p)) continue;
        Hit h;
        h.id = pc.clip->id;
        h.placed = pc;
        if (r.width() > 3 * kEdgePx) {
            if (p.x() < r.left() + kEdgePx) h.part = Hit::StartEdge;
            else if (p.x() > r.right() - kEdgePx) h.part = Hit::EndEdge;
        }
        return h;
    }
    return std::nullopt;
}

Ticks TimelineWidget::snapTime(Ticks t, ObjectId ignore, bool* snapped) const {
    if (snapped) *snapped = false;
    if (!snapping_) return frameSnap(t);
    std::vector<Ticks> candidates{playhead_};
    for (const auto& pc : layoutSequence(doc_->sequence())) {
        if (pc.clip->id == ignore || pc.parentId == ignore) continue;
        candidates.push_back(pc.range.start);
        candidates.push_back(pc.range.end());
    }
    for (const auto& m : doc_->sequence().markers) candidates.push_back(m.time);
    double x = xOf(t);
    Ticks best = t;
    double bestDist = kSnapPx + 1;
    for (Ticks c : candidates) {
        double d = std::abs(xOf(c) - x);
        if (d < bestDist) {
            bestDist = d;
            best = c;
        }
    }
    if (bestDist <= kSnapPx) {
        if (snapped) *snapped = true;
        return best;
    }
    return frameSnap(t);
}

void TimelineWidget::updateScrollRange() {
    Ticks dur = sequenceDuration(doc_->sequence());
    double contentW = ticksToSeconds(dur) * pxPerSecond_ + width() * 0.5;
    hbar_->setRange(0, std::max(0, int(contentW - width())));
    hbar_->setPageStep(width());
    hbar_->setSingleStep(std::max(1, width() / 20));
}

void TimelineWidget::resizeEvent(QResizeEvent*) {
    hbar_->setGeometry(0, height() - kScrollH, width(), kScrollH);
    updateScrollRange();
}

// ---------------------------------------------------------------------------------
// Public controls
// ---------------------------------------------------------------------------------

void TimelineWidget::setPlayhead(Ticks t) {
    if (t == playhead_) return;
    playhead_ = t;
    if (follow_) ensurePlayheadVisible();
    update();
}

void TimelineWidget::ensurePlayheadVisible() {
    double x = xOf(playhead_);
    if (x < 0 || x > width() - 20) hbar_->setValue(int(std::max(0.0, x + scrollX_ - width() * 0.1)));
}

void TimelineWidget::setTool(EditTool t) {
    tool_ = t;
    setCursor(t == EditTool::Blade ? Qt::CrossCursor : Qt::ArrowCursor);
    emit toolChanged(t);
    update();
}

void TimelineWidget::zoomIn() {
    double anchor = xOf(playhead_);
    double t = ticksToSeconds(playhead_);
    pxPerSecond_ = std::min(pxPerSecond_ * 1.5, 4000.0);
    updateScrollRange();
    hbar_->setValue(int(std::max(0.0, t * pxPerSecond_ - anchor)));
    update();
}

void TimelineWidget::zoomOut() {
    double anchor = xOf(playhead_);
    double t = ticksToSeconds(playhead_);
    pxPerSecond_ = std::max(pxPerSecond_ / 1.5, 0.5);
    updateScrollRange();
    hbar_->setValue(int(std::max(0.0, t * pxPerSecond_ - anchor)));
    update();
}

void TimelineWidget::zoomToFit() {
    double secs = std::max(1.0, ticksToSeconds(sequenceDuration(doc_->sequence())));
    pxPerSecond_ = std::clamp((width() - 40) / secs, 0.5, 4000.0);
    updateScrollRange();
    hbar_->setValue(0);
    update();
}

// ---------------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------------

void TimelineWidget::paintEvent(QPaintEvent*) {
    QElapsedTimer paintTimer;
    paintTimer.start();
    struct RecordPaint {
        PaintStats& s;
        QElapsedTimer& t;
        ~RecordPaint() {
            const double ms = double(t.nsecsElapsed()) * 1e-6;
            ++s.paints;
            s.paintSumMs += ms;
            s.paintMaxMs = std::max(s.paintMaxMs, ms);
        }
    } recordPaint{paintStats_, paintTimer};
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);
    const auto& seq = doc_->sequence();
    const FrameRate rate = seq.format.frameRate;
    p.fillRect(rect(), theme::timelineBg());

    // Lane guides
    int p0 = laneY(0);
    p.fillRect(QRect(0, p0 - 2, width(), kPrimaryH + 4), theme::primaryLaneBg());

    // Ruler
    QRect ruler(0, 0, width(), kRulerH);
    p.fillRect(ruler, theme::rulerBg());
    p.setPen(theme::rulerLine());
    p.drawLine(0, kRulerH - 1, width(), kRulerH - 1);
    // Choose a label spacing of at least ~90 px.
    static const double steps[] = {1.0 / 30, 1.0 / 10, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 1800, 3600};
    double step = steps[std::size(steps) - 1];
    for (double s : steps)
        if (s * pxPerSecond_ >= 90) {
            step = s;
            break;
        }
    if (step < 1.0) step = std::max(step, rate.frameDuration() / double(kTicksPerSecond));
    double firstSec = std::floor((scrollX_ / pxPerSecond_) / step) * step;
    QFont f = font();
    f.setPointSizeF(f.pointSizeF() * 0.85);
    p.setFont(f);
    for (double s = firstSec; ; s += step) {
        double x = s * pxPerSecond_ - scrollX_;
        if (x > width()) break;
        if (x < -100) continue;
        p.setPen(theme::rulerLine());
        p.drawLine(QPointF(x, kRulerH - 9), QPointF(x, kRulerH - 1));
        for (int k = 1; k < 5; ++k) {
            double xm = x + k * step * pxPerSecond_ / 5;
            p.drawLine(QPointF(xm, kRulerH - 4), QPointF(xm, kRulerH - 1));
        }
        p.setPen(theme::rulerText());
        p.drawText(QPointF(x + 3, 12), QString::fromStdString(formatTimecode(secondsToTicks(s), rate)));
    }

    // Clips
    auto placed = layoutSequence(seq);
    const auto& sel = doc_->selection();
    // Connected storylines: a frame around their clips (selectable by its top edge).
    for (const auto& pc : placed) {
        if (!pc.clip->isStoryline()) continue;
        QRectF r = clipRect(pc).adjusted(-2, -3, 2, 2);
        bool selected = sel.count(pc.clip->id) > 0;
        p.setPen(QPen(selected ? theme::selection() : QColor(120, 120, 130), selected ? 2.0 : 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r);
        p.fillRect(QRectF(r.left(), r.top(), r.width(), 3), selected ? theme::selection() : QColor(120, 120, 130));
    }
    for (const auto& pc : placed) {
        if (pc.clip->isStoryline()) continue;
        QRectF r = clipRect(pc);
        if (r.right() < 0 || r.left() > width()) continue;
        const Clip& c = *pc.clip;
        const Asset* a = doc_->project().findAsset(c.assetId);
        QColor fill = theme::clipVideo();
        if (c.isGap()) fill = theme::clipGap();
        else if (c.isTitle()) fill = theme::clipTitle();
        else if (c.isCompound()) fill = theme::clipCompound();
        else if (c.isMulticam()) fill = theme::clipMulticam();
        else if (a && (!a->info.hasVideo || !c.settings.videoEnabled)) fill = theme::clipAudio();
        if (a && !a->online) fill = theme::clipOffline();
        if (!c.settings.enabled) fill = fill.darker(170);
        // Connection stem for connected clips.
        if (pc.depth > 0) {
            p.setPen(QPen(theme::stem(), 1));
            double sx = r.left() + 1;
            int py = pc.lane > 0 ? laneY(0) : laneY(0) + kPrimaryH;
            p.drawLine(QPointF(sx, pc.lane > 0 ? r.bottom() : r.top()), QPointF(sx, py));
        }
        QRectF body = r.adjusted(0.5, 0.5, -0.5, -0.5);
        if (r.width() < 6) {
            // A few pixels wide (zoomed far out): the 4 px rounded corners, name, filmstrip
            // and badges cannot show; a plain rectangle is ~10x cheaper than the anti-aliased
            // path (measured: 1,100 clips repainted in ~11 ms before).
            const bool sel1 = sel.count(c.id) > 0;
            p.fillRect(body, sel1 ? theme::selection() : fill);
            continue;
        }
        p.setRenderHint(QPainter::Antialiasing, true);
        QPainterPath path;
        path.addRoundedRect(body, 4, 4);
        p.fillPath(path, fill);
        bool selected = sel.count(c.id) > 0;
        p.setPen(QPen(selected ? theme::selection() : fill.lighter(140), selected ? 2.0 : 1.0));
        p.drawPath(path);
        p.setRenderHint(QPainter::Antialiasing, false);
        if (a && !c.isGap() && r.height() > 30) paintClipContents(p, pc, body, *a);
        if (r.width() > 24) {
            p.setPen(c.isGap() ? theme::textDim() : theme::clipText());
            QString name = c.isGap() ? tr("Gap") : QString::fromStdString(c.name);
            if (c.isCompound()) name = QStringLiteral("\u29C9 ") + name;  // two joined squares: a compound clip
            if (c.isMulticam()) {
                // Grid symbol plus the active angle(s): "name: A" or "name: A / B" (video / audio).
                name = QStringLiteral("\u25A6 ") + name;
                if (const Multicam* mc = doc_->project().findMulticam(c.multicamId)) {
                    auto angleName = [&](ObjectId id) {
                        const int i = mc->angleIndex(id);
                        return i < 0 ? tr("none") : QString("%1 %2").arg(i + 1).arg(QString::fromStdString(mc->angles[size_t(i)].name));
                    };
                    name += ": " + angleName(c.videoAngle);
                    if (c.audioAngle != c.videoAngle) name += " / " + angleName(c.audioAngle);
                }
            }
            if (a && !a->online) name += tr(" (offline)");
            QRectF textRect = body.adjusted(6, 3, -6, -3);
            // Header line: name on the left, duration on the right (when there is room), so
            // neither overlaps the filmstrip or the waveform below.
            QString dur = QString::fromStdString(formatTimecode(c.duration, rate));
            const double durW = p.fontMetrics().horizontalAdvance(dur) + 12;
            const bool showDur = pc.lane == 0 && !c.isGap() && textRect.width() > durW + 60;
            QRectF nameRect = showDur ? textRect.adjusted(0, 0, -durW, 0) : textRect;
            p.drawText(nameRect, Qt::AlignLeft | Qt::AlignTop,
                       p.fontMetrics().elidedText(name, Qt::ElideRight, int(nameRect.width())));
            if (showDur) {
                p.setPen(theme::textDim().lighter(130));
                p.drawText(textRect, Qt::AlignRight | Qt::AlignTop, dur);
            }
        }
        if (!c.isGap()) paintClipBadges(p, pc, body);
    }
    // Transitions: a translucent bow-tie centred on the edit point after the clip.
    for (const auto& pc : placed) {
        const Clip& c = *pc.clip;
        if (pc.depth != 0 || c.transitionOut <= 0) continue;
        const Ticks half = c.transitionOut / 2;
        const QRectF r = clipRect(pc);
        const double x0 = xOf(pc.range.end() - half), x1 = xOf(pc.range.end() + (c.transitionOut - half));
        if (x1 < 0 || x0 > width()) continue;
        QRectF band(x0, r.top() + 1, std::max(4.0, x1 - x0), r.height() - 2);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPainterPath tie;
        tie.addRoundedRect(band, 3, 3);
        p.fillPath(tie, theme::transitionBand());
        p.setPen(QPen(theme::transitionLine(), 1.2));
        p.drawPath(tie);
        p.drawLine(band.topLeft(), band.bottomRight());
        p.drawLine(band.bottomLeft(), band.topRight());
        p.setRenderHint(QPainter::Antialiasing, false);
    }

    // Markers
    for (const auto& m : seq.markers) {
        double x = xOf(m.time);
        if (x < -6 || x > width() + 6) continue;
        QPolygonF diamond({QPointF(x, kRulerH - 12), QPointF(x + 5, kRulerH - 7), QPointF(x, kRulerH - 2),
                           QPointF(x - 5, kRulerH - 7)});
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setBrush(theme::marker());
        p.setPen(Qt::NoPen);
        p.drawPolygon(diamond);
        p.setRenderHint(QPainter::Antialiasing, false);
    }

    // Range selection (I/O or Range tool)
    if (TimeRange rs = doc_->timelineRange(); rs.duration > 0) {
        double x0 = xOf(rs.start), x1 = xOf(rs.end());
        QRectF band(x0, kRulerH, x1 - x0, height() - kScrollH - kRulerH);
        p.fillRect(band, QColor(242, 170, 60, 38));
        p.setPen(QPen(theme::selection(), 1.5));
        p.drawLine(QPointF(x0, 0), QPointF(x0, height() - kScrollH));
        p.drawLine(QPointF(x1, 0), QPointF(x1, height() - kScrollH));
        p.fillRect(QRectF(x0, kRulerH - 5, x1 - x0, 4), theme::selection());
    }
    // Drop indicator
    if (dropActive_) {
        double x = xOf(dropTime_);
        p.setPen(QPen(theme::selection(), 2));
        int y = laneY(dropLane_);
        p.drawLine(QPointF(x, y - 3), QPointF(x, y + laneHeight(dropLane_) + 3));
    }
    // Snap guide
    if (snapLine_ >= 0) {
        p.setPen(QPen(theme::snapGuide(), 1, Qt::DashLine));
        double x = xOf(snapLine_);
        p.drawLine(QPointF(x, kRulerH), QPointF(x, height() - kScrollH));
    }
    // Skimmer: full-height line while skimming, ruler tick otherwise.
    if (hoverX_ >= 0 && drag_ == Drag::None) {
        p.setPen(QPen(theme::skimmer(), 1));
        double sx = skimTime_ >= 0 ? xOf(skimTime_) : hoverX_;
        p.drawLine(QPointF(sx, 0), QPointF(sx, skimTime_ >= 0 ? height() - kScrollH : kRulerH));
    }
    // Playhead
    double px = xOf(playhead_);
    p.setPen(QPen(theme::playhead(), 1.5));
    p.drawLine(QPointF(px, 0), QPointF(px, height() - kScrollH));
    p.setBrush(theme::playhead());
    p.setRenderHint(QPainter::Antialiasing, true);
    p.drawPolygon(QPolygonF({QPointF(px - 6, 0), QPointF(px + 6, 0), QPointF(px, 9)}));

    if (seq.primary.empty()) {
        p.setPen(theme::textDim());
        p.drawText(QRect(0, laneY(0), width(), kPrimaryH), Qt::AlignCenter,
                   tr("Drag clips here from the Media browser, or select a clip and press E to append"));
    }
}

// ---------------------------------------------------------------------------------
// Mouse
// ---------------------------------------------------------------------------------

void TimelineWidget::startGesture(Drag d, const Hit& h, QPointF pos) {
    drag_ = d;
    dragHit_ = h;
    pressPos_ = pos;
    pressTime_ = timeAt(pos.x());
    doc_->beginGesture();
}

void TimelineWidget::mousePressEvent(QMouseEvent* e) {
    setFocus();
    if (e->button() != Qt::LeftButton) return;
    QPointF pos = e->position();
    if (pos.y() < kRulerH) {
        drag_ = Drag::Scrub;
        emit seekRequested(frameSnap(timeAt(pos.x())));
        return;
    }
    if (tool_ == EditTool::Range) {
        drag_ = Drag::RangeSelect;
        pressTime_ = frameSnap(timeAt(pos.x()));
        doc_->setTimelineRange({pressTime_, 0});
        return;
    }
    auto hit = hitTest(pos);
    if (tool_ == EditTool::Blade) {
        if (hit && !hit->placed.clip->isGap()) {
            Ticks t = frameSnap(timeAt(pos.x()));
            auto r = doc_->edit(tr("Blade"), [&](Timeline& tl) { return tl.bladeClip(hit->id, t); });
            if (!r) emit statusMessage(QString::fromStdString(r.error));
        }
        return;
    }
    if (!hit) {
        doc_->setSelection({});
        drag_ = Drag::Scrub;
        emit seekRequested(frameSnap(timeAt(pos.x())));
        return;
    }
    // Selection
    auto sel = doc_->selection();
    if (e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) {
        if (sel.count(hit->id)) sel.erase(hit->id);
        else sel.insert(hit->id);
    } else if (!sel.count(hit->id)) {
        sel = {hit->id};
    }
    doc_->setSelection(sel);

    const bool connected = hit->placed.depth > 0;
    if (tool_ == EditTool::Trim) {
        if (hit->part == Hit::Body && !connected)
            pendingDrag_ = (e->modifiers() & Qt::AltModifier) ? Drag::Slide : Drag::Slip;
        else if (hit->part == Hit::Body)
            pendingDrag_ = Drag::Slip;
        else
            pendingDrag_ = connected ? (hit->part == Hit::StartEdge ? Drag::TrimStart : Drag::TrimEnd) : Drag::Roll;
    } else {
        if (hit->part == Hit::StartEdge) pendingDrag_ = Drag::TrimStart;
        else if (hit->part == Hit::EndEdge) pendingDrag_ = Drag::TrimEnd;
        else pendingDrag_ = connected ? Drag::MoveConnected : Drag::MovePrimary;
    }
    drag_ = Drag::Pending;
    dragHit_ = *hit;
    pressPos_ = pos;
}

void TimelineWidget::mouseMoveEvent(QMouseEvent* e) {
    QPointF pos = e->position();
    hoverX_ = pos.x();
    if (drag_ == Drag::None) {
        if (skimming_ && pos.y() >= 0 && pos.y() < height() - kScrollH) {
            skimTime_ = frameSnap(timeAt(pos.x()));
            emit skimmed(skimTime_);
        }
        auto hit = hitTest(pos);
        if (tool_ == EditTool::Blade) setCursor(Qt::CrossCursor);
        else if (hit && hit->part != Hit::Body) setCursor(Qt::SizeHorCursor);
        else setCursor(Qt::ArrowCursor);
        update();
        return;
    }
    if (drag_ == Drag::Scrub) {
        emit seekRequested(frameSnap(timeAt(pos.x())));
        return;
    }
    if (drag_ == Drag::RangeSelect) {
        Ticks t = snapTime(timeAt(pos.x()), 0);
        doc_->setTimelineRange({std::min(pressTime_, t), std::abs(t - pressTime_)});
        update();
        return;
    }
    if (drag_ == Drag::Pending) {
        if (std::abs(pos.x() - pressPos_.x()) < 4 && std::abs(pos.y() - pressPos_.y()) < 4) return;
        startGesture(pendingDrag_, dragHit_, pressPos_);
    }
    const PlacedClip& pc = dragHit_.placed;
    const ObjectId id = dragHit_.id;
    Ticks dt = timeAt(pos.x()) - pressTime_;
    bool snapped = false;
    EditResult r;
    QString label;
    snapLine_ = -1;
    switch (drag_) {
        case Drag::TrimStart: {
            Ticks edge = snapTime(pc.range.start + dt, id, &snapped);
            Ticks delta = edge - pc.range.start;
            r = doc_->previewGesture([&](Timeline& tl) { return tl.rippleTrimStart(id, delta); });
            if (snapped) snapLine_ = edge;
            emit statusMessage(tr("Trim start %1").arg(QString::fromStdString(formatTimecode(delta, doc_->sequence().format.frameRate))));
            break;
        }
        case Drag::TrimEnd: {
            Ticks edge = snapTime(pc.range.end() + dt, id, &snapped);
            Ticks delta = edge - pc.range.end();
            r = doc_->previewGesture([&](Timeline& tl) { return tl.rippleTrimEnd(id, delta); });
            if (snapped) snapLine_ = edge;
            emit statusMessage(tr("Trim end %1").arg(QString::fromStdString(formatTimecode(delta, doc_->sequence().format.frameRate))));
            break;
        }
        case Drag::Roll: {
            // Edit point between the clicked clip and its neighbour.
            bool atStart = dragHit_.part == Hit::StartEdge;
            Ticks edgeT = atStart ? pc.range.start : pc.range.end();
            Ticks edge = snapTime(edgeT + dt, id, &snapped);
            Ticks delta = edge - edgeT;
            ObjectId leftId = id;
            if (atStart) {
                const auto& prim = doc_->sequence().primary;
                for (size_t i = 1; i < prim.size(); ++i)
                    if (prim[i].id == id) leftId = prim[i - 1].id;
                if (leftId == id) break;
            }
            r = doc_->previewGesture([&](Timeline& tl) { return tl.roll(leftId, delta); });
            if (snapped) snapLine_ = edge;
            break;
        }
        case Drag::Slip: {
            Ticks delta = frameSnap(std::abs(dt)) * (dt < 0 ? 1 : -1);  // drag right reveals earlier media
            r = doc_->previewGesture([&](Timeline& tl) { return tl.slip(id, delta); });
            emit statusMessage(tr("Slip %1").arg(QString::fromStdString(formatTimecode(-delta, doc_->sequence().format.frameRate))));
            break;
        }
        case Drag::Slide: {
            Ticks start = snapTime(pc.range.start + dt, id, &snapped);
            Ticks delta = start - pc.range.start;
            r = doc_->previewGesture([&](Timeline& tl) { return tl.slide(id, delta); });
            if (snapped) snapLine_ = start;
            break;
        }
        case Drag::MovePrimary: {
            Ticks start = pc.range.start + dt;
            r = doc_->previewGesture([&](Timeline& tl) { return tl.movePrimary(id, frameSnap(start)); });
            break;
        }
        case Drag::MoveConnected: {
            Ticks start = snapTime(pc.range.start + dt, id, &snapped);
            int lane = laneAt(int(pos.y()));
            if (lane == 0) lane = pc.lane > 0 ? 1 : -1;
            r = doc_->previewGesture([&](Timeline& tl) { return tl.moveConnected(id, start, lane); });
            if (snapped) snapLine_ = start;
            break;
        }
        default: break;
    }
    if (!r.ok && !r.error.empty()) emit statusMessage(QString::fromStdString(r.error));
    update();
}

void TimelineWidget::mouseReleaseEvent(QMouseEvent*) {
    if (doc_->inGesture()) {
        QString label;
        switch (drag_) {
            case Drag::TrimStart:
            case Drag::TrimEnd: label = tr("Ripple Trim"); break;
            case Drag::Roll: label = tr("Roll"); break;
            case Drag::Slip: label = tr("Slip"); break;
            case Drag::Slide: label = tr("Slide"); break;
            case Drag::MovePrimary:
            case Drag::MoveConnected: label = tr("Move"); break;
            default: label = tr("Edit");
        }
        doc_->commitGesture(label);
    }
    drag_ = Drag::None;
    pendingDrag_ = Drag::None;
    snapLine_ = -1;
    update();
}

void TimelineWidget::mouseDoubleClickEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton && tool_ == EditTool::Select && e->position().y() >= kRulerH) {
        if (auto hit = hitTest(e->position()); hit && hit->placed.clip->isCompound()) {
            drag_ = Drag::None;
            pendingDrag_ = Drag::None;
            if (doc_->inGesture()) doc_->cancelGesture();
            emit compoundOpenRequested(qint64(hit->id));
            return;
        }
    }
    mousePressEvent(e);
}

void TimelineWidget::leaveEvent(QEvent*) {
    hoverX_ = -1;
    if (skimTime_ >= 0) {
        skimTime_ = -1;
        emit skimEnded();
    }
    update();
}

void TimelineWidget::setMediaCache(MediaCache* cache) {
    cache_ = cache;
    if (cache_) connect(cache_, &MediaCache::updated, this, qOverload<>(&QWidget::update));
}

// Speed badge (retimed clips) and keyframe ticks along the bottom edge.
void TimelineWidget::paintClipBadges(QPainter& p, const PlacedClip& pc, const QRectF& body) {
    const Clip& c = *pc.clip;
    if (c.kind == ClipKind::Media && c.isRetimed() && body.width() > 30) {
        QString label;
        if (!c.speedRamp.empty()) {
            label = tr("Ramp");
        } else if (c.speed.num == 0) {
            label = tr("Freeze");
        } else {
            const Rational s = c.speed.reduced();
            label = QString::number(100.0 * std::abs(s.toDouble()), 'g', 4) + "%";
            if (s.num < 0) label = QStringLiteral("◀ ") + label;
        }
        p.save();
        QFont f = p.font();
        f.setPointSizeF(f.pointSizeF() * 0.9);
        f.setBold(true);
        p.setFont(f);
        const QFontMetricsF fm(f);
        const double bw = fm.horizontalAdvance(label) + 8, bh = fm.height() + 2;
        QRectF badge(body.right() - bw - 3, body.top() + 3, bw, bh);
        if (badge.left() > body.left() + 2) {
            const double sp = std::abs(c.speed.toDouble());
            QColor bg = c.speed.num == 0 || sp < 1.0 ? theme::speedBadgeSlow() : theme::speedBadgeFast();
            if (c.speed.num < 0) bg = theme::accent();
            if (!c.speedRamp.empty()) bg = theme::speedBadgeSlow();
            p.setRenderHint(QPainter::Antialiasing, true);
            QPainterPath path;
            path.addRoundedRect(badge, 3, 3);
            p.fillPath(path, bg);
            p.setPen(Qt::black);
            p.drawText(badge, Qt::AlignCenter, label);
        }
        p.restore();
    }
    // Keyframes of clip properties and effect parameters (clip-local times).
    std::vector<Ticks> times;
    for (const auto& [name, keys] : c.settings.keyframes)
        for (const auto& k : keys) times.push_back(k.t);
    for (const auto* list : {&c.effects, &c.audioEffects})
        for (const auto& e : *list)
            for (const auto& [name, param] : e.params)
                for (const auto& k : param.keys) times.push_back(k.t);
    if (times.empty() || body.height() < 16) return;
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(QColor(0, 0, 0, 160), 1));
    p.setBrush(theme::keyframeTick());
    const double y = body.bottom() - 5;
    for (Ticks t : times) {
        const double x = xOf(pc.range.start + (t - c.start));
        if (x < body.left() - 1 || x > body.right() + 1) continue;
        p.drawPolygon(QPolygonF({QPointF(x, y - 4), QPointF(x + 4, y), QPointF(x, y + 4), QPointF(x - 4, y)}));
    }
    p.setBrush(Qt::NoBrush);
    p.setRenderHint(QPainter::Antialiasing, false);
}

void TimelineWidget::paintClipContents(QPainter& p, const PlacedClip& pc, const QRectF& body, const Asset& a) {
    if (!cache_ || !a.online) return;
    const Clip& c = *pc.clip;
    const double secPerPx = 1.0 / pxPerSecond_;
    QRectF visible = body.intersected(QRectF(0, 0, width(), height()));
    if (visible.width() < 2) return;
    p.save();
    p.setClipRect(body.adjusted(1, 1, -1, -1));
    const bool hasVideo = a.info.hasVideo, hasAudio = a.info.hasAudio;
    const double top = body.top() + 16;  // below the name line
    double waveH = hasAudio ? (hasVideo ? std::min(14.0, body.height() * 0.3) : body.bottom() - top - 2) : 0;
    double stripH = hasVideo ? body.bottom() - top - waveH - 2 : 0;
    // Filmstrip: tiles on a fixed grid from the clip start so they don't shimmer while scrolling.
    if (hasVideo && stripH >= 10) {
        int th = int(stripH);
        double aspect = a.info.height > 0 ? double(a.info.width) / a.info.height : 16.0 / 9.0;
        double tw = std::max(8.0, th * aspect);
        int first = int(std::floor((visible.left() - body.left()) / tw));
        for (int i = std::max(0, first); body.left() + i * tw < visible.right(); ++i) {
            double x = body.left() + i * tw;
            Ticks src = c.start + secondsToTicks((x - body.left()) * secPerPx);
            QImage img = cache_->thumbnail(a, src, th);
            QRectF tile(x, top, tw, th);
            if (!img.isNull()) p.drawImage(tile, img);
            else p.fillRect(tile.adjusted(1, 1, -1, -1), QColor(0, 0, 0, 40));
        }
    }
    // Waveform: peak envelope scaled by the clip volume.
    if (hasAudio && waveH >= 4) {
        if (WaveformPtr wf = cache_->waveform(a)) {
            double gain = std::pow(10.0, c.settings.volumeDb / 20.0);
            double base = body.bottom() - 2, mid = base - waveH / 2;
            p.setPen(QColor(150, 220, 175, 200));
            for (int x = int(visible.left()); x < int(visible.right()); ++x) {
                double t0 = ticksToSeconds(c.start) + (x - body.left()) * secPerPx;
                size_t b0 = size_t(std::max(0.0, t0 * wf->bucketsPerSecond));
                size_t b1 = std::max(b0 + 1, size_t(std::max(0.0, (t0 + secPerPx) * wf->bucketsPerSecond)));
                float peak = 0;
                for (size_t b = b0; b < b1 && b < wf->peaks.size(); ++b) peak = std::max(peak, wf->peaks[b]);
                double amp = std::min(1.0, peak * gain) * waveH / 2;
                p.drawLine(QPointF(x, mid - amp), QPointF(x, mid + amp));
            }
        }
    }
    p.restore();
}

void TimelineWidget::setSkimming(bool on) {
    skimming_ = on;
    if (!on && skimTime_ >= 0) {
        skimTime_ = -1;
        emit skimEnded();
    }
    update();
}

void TimelineWidget::wheelEvent(QWheelEvent* e) {
    if (e->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) {
        double mx = e->position().x();
        double t = (mx + scrollX_) / pxPerSecond_;
        double factor = e->angleDelta().y() > 0 ? 1.25 : 0.8;
        pxPerSecond_ = std::clamp(pxPerSecond_ * factor, 0.5, 4000.0);
        updateScrollRange();
        hbar_->setValue(int(std::max(0.0, t * pxPerSecond_ - mx)));
        update();
        e->accept();
        return;
    }
    int delta = e->pixelDelta().x() != 0 ? -e->pixelDelta().x()
                : e->angleDelta().x() != 0 ? -e->angleDelta().x()
                                           : -e->angleDelta().y();
    hbar_->setValue(hbar_->value() + delta);
    e->accept();
}

// ---------------------------------------------------------------------------------
// Drag and drop from the media browser
// ---------------------------------------------------------------------------------

void TimelineWidget::dragEnterEvent(QDragEnterEvent* e) {
    if (e->mimeData()->hasFormat(kAssetMime)) {
        e->acceptProposedAction();
        dropActive_ = true;
    }
}

void TimelineWidget::dragMoveEvent(QDragMoveEvent* e) {
    if (!e->mimeData()->hasFormat(kAssetMime)) return;
    QPointF pos = e->position();
    dropLane_ = laneAt(int(pos.y()));
    Ticks t = frameSnap(timeAt(pos.x()));
    if (dropLane_ == 0) {
        // Insert happens at the nearest edit point (magnetic storyline).
        Ticks best = 0;
        double bestD = 1e18;
        Timeline tl = doc_->timeline();
        for (Ticks ep : tl.editPoints()) {
            double d = std::abs(xOf(ep) - pos.x());
            if (d < bestD) {
                bestD = d;
                best = ep;
            }
        }
        t = best;
    } else {
        t = snapTime(t, 0);
    }
    dropTime_ = t;
    e->acceptProposedAction();
    update();
}

void TimelineWidget::dragLeaveEvent(QDragLeaveEvent*) {
    dropActive_ = false;
    update();
}

void TimelineWidget::dropEvent(QDropEvent* e) {
    dropActive_ = false;
    auto ids = decodeIds(e->mimeData()->data(kAssetMime));
    if (ids.empty()) return;
    Ticks at = dropTime_;
    int lane = dropLane_;
    auto r = doc_->edit(lane == 0 ? tr("Insert") : tr("Connect"), [&](Timeline& tl) -> EditResult {
        for (ObjectId aid : ids) {
            const Asset* a = doc_->project().findAsset(aid);
            if (!a) continue;
            Ticks dur = a->info.isStill ? 5 * kTicksPerSecond : a->info.duration;
            Clip c = tl.makeMediaClip(*a, 0, dur);
            Ticks clipDur = c.duration;
            int l = lane;
            if (l != 0 && !a->info.hasVideo && l > 0) l = -1;  // audio-only goes below
            EditResult res = l == 0 ? tl.insert(std::move(c), at) : tl.connect(std::move(c), at, l);
            if (!res) return res;
            at += clipDur;
        }
        return {};
    });
    if (!r) emit statusMessage(QString::fromStdString(r.error));
    e->acceptProposedAction();
    update();
}

}  // namespace vela
