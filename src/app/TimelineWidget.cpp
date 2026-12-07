#include "TimelineWidget.h"

#include "EffectsBrowser.h"
#include "MediaCache.h"
#include "Theme.h"

#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QMimeData>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QContextMenuEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace vela {

namespace {
constexpr int kRulerH = 26;
constexpr int kTopPad = 10;
constexpr int kConnH = 46;
constexpr int kPrimaryH = 72;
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

QColor clipFill(const Clip& c, const Asset* a) {
    QColor fill = theme::clipVideo();
    if (c.isGap()) fill = theme::clipGap();
    else if (c.isTitle()) fill = theme::clipTitle();
    else if (c.isCompound()) fill = theme::clipCompound();
    else if (c.isMulticam()) fill = theme::clipMulticam();
    else if (a && (!a->info.hasVideo || !c.settings.videoEnabled)) fill = theme::clipAudio();
    if (a && !a->online) fill = theme::clipOffline();
    if (!c.settings.enabled) fill = fill.darker(170);
    return fill;
}

QColor mix(const QColor& a, const QColor& b, double t) {
    if (t <= 0) return a;
    if (t >= 1) return b;
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t), float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t), float(a.alphaF() + (b.alphaF() - a.alphaF()) * t));
}
}  // namespace

TimelineWidget::TimelineWidget(Document* doc, QWidget* parent) : QWidget(parent), doc_(doc) {
    setMouseTracking(true);
    setAcceptDrops(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumHeight(180);
    ticker_ = new motion::Ticker(this, [this] { animationTick(); });
    hbar_ = new QScrollBar(Qt::Horizontal, this);
    connect(hbar_, &QScrollBar::valueChanged, this, [this](int v) {
        scrollX_ = v;
        if (!programmaticScroll_) view_.active = false;  // the scroll bar itself was moved: follow it at once
        update();
    });
    connect(doc_, &Document::changed, this, [this] {
        computeLaneExtents();
        updateScrollRange();
        syncLayout();
        update();
    });
    connect(doc_, &Document::selectionChanged, this, [this] {
        syncSelection();
        update();
    });
    connect(doc_, &Document::rangeChanged, this, qOverload<>(&QWidget::update));
    computeLaneExtents();
    syncLayout();
    shownSelection_ = doc_->selection();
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

int TimelineWidget::laneContentHeight() const {
    return maxLaneAbove_ * (kConnH + kLaneGap) + kPrimaryH + kLaneGap + maxLaneBelow_ * (kConnH + kLaneGap);
}

int TimelineWidget::maxScrollY() const {
    return std::max(0, laneContentHeight() - (height() - kScrollH - kRulerH - kTopPad));
}

void TimelineWidget::setScrollY(int y) {
    const int v = std::clamp(y, 0, maxScrollY());
    if (v == scrollY_) return;
    scrollY_ = v;
    update();
}

int TimelineWidget::laneY(int lane) const {
    int top = kRulerH + kTopPad;
    // Keep the primary storyline roughly centred when there is room; otherwise the lanes
    // scroll vertically (scrollY_) under the ruler.
    int content = laneContentHeight();
    int avail = height() - kScrollH - top;
    if (content < avail) top += (avail - content) / 3;
    else top -= std::min(scrollY_, content - avail);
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

bool TimelineWidget::audioBand(const PlacedClip& pc, const QRectF& body, QRectF* band) const {
    const Clip& c = *pc.clip;
    if (c.kind != ClipKind::Media || body.height() <= 30) return false;
    const Asset* a = doc_->project().findAsset(c.assetId);
    if (!a || !a->online || !a->info.hasAudio) return false;
    const double top = a->info.hasVideo ? body.top() + 1 : body.top() + 16;
    const double waveH = a->info.hasVideo ? std::round(body.height() * 0.34) : body.bottom() - top - 1;
    if (waveH < 8) return false;
    *band = QRectF(body.left(), body.bottom() - 1 - waveH, body.width(), waveH);
    return true;
}

// Volume line position: 0 dB at three quarters of the band, +12 dB at the top, -36 dB and
// below at the bottom (linear in dB, like Final Cut Pro's line).
double TimelineWidget::volumeY(const QRectF& band, double db) {
    const double norm = std::clamp(0.75 + db / 48.0, 0.0, 1.0);
    return band.bottom() - 2 - norm * (band.height() - 4);
}

double TimelineWidget::dbAtY(const QRectF& band, double y) {
    const double norm = std::clamp((band.bottom() - 2 - y) / std::max(1.0, band.height() - 4), 0.0, 1.0);
    return norm <= 0.0 ? -96.0 : (norm - 0.75) * 48.0;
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
        // Select tool: the fade handles (top corners of the audio band) and the volume line.
        QRectF band;
        if (tool_ == EditTool::Select && audioBand(pc, r.adjusted(0.5, 0.5, -0.5, -0.5), &band) && band.adjusted(0, -4, 0, 0).contains(p)) {
            const Clip& c = *pc.clip;
            const double xin = r.left() + ticksToSeconds(c.settings.fadeIn) * pxPerSecond_ + 4;
            const double xout = r.right() - ticksToSeconds(c.settings.fadeOut) * pxPerSecond_ - 4;
            if (std::abs(p.y() - (band.top() + 4)) <= 6) {
                if (std::abs(p.x() - xin) <= 6) {
                    h.part = Hit::FadeInHandle;
                    return h;
                }
                if (std::abs(p.x() - xout) <= 6) {
                    h.part = Hit::FadeOutHandle;
                    return h;
                }
            }
            if (std::abs(p.y() - volumeY(band, c.settings.volumeDb)) <= 3 && p.x() > r.left() + kEdgePx && p.x() < r.right() - kEdgePx) {
                h.part = Hit::VolumeLine;
                return h;
            }
        }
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
    scrollY_ = std::clamp(scrollY_, 0, maxScrollY());
    hbar_->setGeometry(0, height() - kScrollH, width(), kScrollH);
    updateScrollRange();
    // Lane tops depend on the height; a later edit must not animate the resize.
    for (auto& [id, s] : shown_) s.top = laneY(s.lane);
}

// ---------------------------------------------------------------------------------
// Public controls
// ---------------------------------------------------------------------------------

QRect TimelineWidget::playheadStrip(double x) const { return QRect(int(std::floor(x)) - 8, 0, 18, height()); }

void TimelineWidget::setPlayhead(Ticks t) {
    if (t == playhead_) return;
    const double oldX = xOf(playhead_);
    playhead_ = t;
    if (follow_ && ensurePlayheadVisible()) return;  // scrolled: everything repaints
    if (view_.active) {
        update();
        return;
    }
    // Only the strips under the old and the new playhead change (playback moves it on
    // every presented frame), so a long timeline does not repaint all its clips.
    update(playheadStrip(oldX));
    update(playheadStrip(xOf(playhead_)));
}

bool TimelineWidget::ensurePlayheadVisible() {
    double x = xOf(playhead_);
    if (x >= 0 && x <= width() - 20) return false;
    // Page turn: glides when animations are on, so following playback never jumps.
    setScroll(x + scrollX_ - width() * 0.1, motion::kPageMs);
    return true;
}

void TimelineWidget::setTool(EditTool t) {
    tool_ = t;
    setCursor(t == EditTool::Blade ? Qt::CrossCursor : Qt::ArrowCursor);
    emit toolChanged(t);
    update();
}

// The playhead stays where it is on screen (as painted now, also mid-animation).
void TimelineWidget::zoomIn() {
    double px, sc;
    displayView(motion::nowMs(), &px, &sc);
    zoomBy(1.5, ticksToSeconds(playhead_) * px - sc, motion::kZoomMs);
}

void TimelineWidget::zoomOut() {
    double px, sc;
    displayView(motion::nowMs(), &px, &sc);
    zoomBy(1.0 / 1.5, ticksToSeconds(playhead_) * px - sc, motion::kZoomMs);
}

void TimelineWidget::zoomToFit(bool animated) {
    double secs = std::max(1.0, ticksToSeconds(sequenceDuration(doc_->sequence())));
    setView(std::clamp((width() - 40) / secs, 0.5, 4000.0), 0, 0, animated ? motion::kZoomMs : 0);
}

// ---- view transform (zoom and scroll) ---------------------------------------------
// pxPerSecond_ / scrollX_ are always the final values: hit-testing, snapping and edits use
// them. Only painting interpolates (displayView).

void TimelineWidget::displayView(double now, double* px, double* sc) const {
    *px = pxPerSecond_;
    *sc = scrollX_;
    if (!view_.active || !view_.s.running(now)) return;
    const double e = view_.s.value(now);
    const double p = view_.px0 == pxPerSecond_ ? pxPerSecond_
                                                : std::exp(motion::lerp(std::log(view_.px0), std::log(pxPerSecond_), e));
    // The time under the anchor moves linearly from the start to the end value (they are
    // equal unless the scroll range clamped the end), so the anchor stays put while zooming.
    const double a = view_.anchorX;
    const double t0 = (a + view_.sc0) / view_.px0, t1 = (a + scrollX_) / pxPerSecond_;
    *px = p;
    *sc = motion::lerp(t0, t1, e) * p - a;
}

double TimelineWidget::paintedPixelsPerSecond() const {
    double px, sc;
    displayView(motion::nowMs(), &px, &sc);
    return px;
}

double TimelineWidget::paintedScrollPosition() const {
    double px, sc;
    displayView(motion::nowMs(), &px, &sc);
    return sc;
}

void TimelineWidget::setView(double px, double scroll, double anchorX, double animMs) {
    const double now = motion::nowMs();
    double px0, sc0;
    displayView(now, &px0, &sc0);
    programmaticScroll_ = true;
    const double oldPx = pxPerSecond_;
    pxPerSecond_ = std::clamp(px, kMinZoom, kMaxZoom);
    updateScrollRange();
    hbar_->setValue(int(std::max(0.0, scroll)));
    scrollX_ = hbar_->value();
    programmaticScroll_ = false;
    if (animMs > 0 && motion::enabled() && (px0 != pxPerSecond_ || sc0 != scrollX_)) {
        view_.active = true;
        view_.px0 = px0;
        view_.sc0 = sc0;
        view_.anchorX = anchorX;
        view_.s.animate(0, 1, now, animMs);
        startTicker();
    } else {
        view_.active = false;
    }
    update();
    if (pxPerSecond_ != oldPx) emit zoomChanged(pxPerSecond_);
}

void TimelineWidget::setZoom(double px) {
    zoomBy(std::clamp(px, kMinZoom, kMaxZoom) / pxPerSecond_, ticksToSeconds(playhead_) * pxPerSecond_ - scrollX_, 0);
}

// Animated steps (menu, mouse-wheel notch) multiply the final zoom, so quick repeats add
// up; continuous input (pinch, trackpad) multiplies what is shown.
void TimelineWidget::zoomBy(double factor, double anchorX, double animMs) {
    double px0, sc0;
    displayView(motion::nowMs(), &px0, &sc0);
    const double anchorT = (anchorX + sc0) / px0;  // time under the anchor as painted now
    const double px = std::clamp((animMs > 0 ? pxPerSecond_ : px0) * factor, 0.5, 4000.0);
    setView(px, anchorT * px - anchorX, anchorX, animMs);
}

void TimelineWidget::setScroll(double value, double animMs) { setView(pxPerSecond_, value, 0, animMs); }

// ---------------------------------------------------------------------------------
// Motion: the model changes at once; painting glides from the old layout to the new one
// ---------------------------------------------------------------------------------

std::unordered_map<ObjectId, double> TimelineWidget::dropShifts(const std::vector<PlacedClip>& placed) const {
    std::unordered_map<ObjectId, double> out;
    if (!dropActive_ || dropLane_ != 0 || dropGapSec_ <= 0) return out;
    const double gap = std::min(dropGapSec_, maxDropGapSec());
    // Storyline clips from the insertion point on move right, with their connected clips
    // (layoutSequence lists every parent before its children).
    for (const auto& pc : placed) {
        double shift = 0;
        if (pc.depth == 0) shift = pc.range.start >= dropTime_ ? gap : 0;
        else if (auto it = out.find(pc.parentId); it != out.end()) shift = it->second;
        if (shift != 0) out[pc.clip->id] = shift;
    }
    return out;
}

QRectF TimelineWidget::paintRect(const PlacedClip& pc, double now, double shiftSec, double px, double sc,
                                 double* opacity) const {
    double s = ticksToSeconds(pc.range.start) + shiftSec, e = ticksToSeconds(pc.range.end()) + shiftSec;
    double top = laneY(pc.lane);
    if (opacity) *opacity = 1;
    if (!clipAnims_.empty())
        if (auto it = clipAnims_.find(pc.clip->id); it != clipAnims_.end()) {
            const ClipAnim& a = it->second;
            s += a.dStart.value(now);
            e += a.dEnd.value(now);
            top += a.dTop.value(now);
            if (opacity) *opacity = std::clamp(a.appear.value(now), 0.0, 1.0);
        }
    const double x0 = s * px - sc, x1 = e * px - sc;
    return QRectF(x0, top, std::max(1.0, x1 - x0), laneHeight(pc.lane));
}

QRectF TimelineWidget::paintedClipRect(ObjectId id) const {
    const double now = motion::nowMs();
    double px, sc;
    displayView(now, &px, &sc);
    const auto placed = layoutSequence(doc_->sequence());
    const auto shifts = dropShifts(placed);
    for (const auto& pc : placed)
        if (pc.clip->id == id) {
            const auto it = shifts.find(id);
            return paintRect(pc, now, it == shifts.end() ? 0.0 : it->second, px, sc, nullptr);
        }
    return {};
}

// Called whenever the model layout (or the drop gap) may have changed. Compares it with the
// layout shown before, by clip id, and starts the glides, fade-ins and fade-outs.
void TimelineWidget::syncLayout() {
    if (!motion::enabled()) {
        // Animations off (preference, automation, benchmarks): nothing to remember, no cost.
        // The first edit after turning them on only records the layout.
        clipAnims_.clear();
        ghosts_.clear();
        shown_.clear();
        shownSnapshot_.reset();
        shownSequence_ = 0;
        shownEpoch_ = 0;
        return;
    }
    const Sequence& seq = doc_->sequence();
    const auto placed = layoutSequence(seq);
    const auto shifts = dropShifts(placed);
    std::unordered_map<ObjectId, Shown> next;
    next.reserve(placed.size());
    for (const auto& pc : placed) {
        const auto it = shifts.find(pc.clip->id);
        const double shift = it == shifts.end() ? 0.0 : it->second;
        next[pc.clip->id] = {ticksToSeconds(pc.range.start) + shift, ticksToSeconds(pc.range.end()) + shift, pc.lane,
                             double(laneY(pc.lane))};
    }
    const SnapshotPtr before = std::move(shownSnapshot_);
    shownSnapshot_ = doc_->snapshot();
    // Another sequence, compound clip or project: nothing to animate from.
    const bool sameTimeline = before && seq.id == shownSequence_ && doc_->projectEpoch() == shownEpoch_;
    shownSequence_ = seq.id;
    shownEpoch_ = doc_->projectEpoch();
    if (!sameTimeline) {
        clipAnims_.clear();
        ghosts_.clear();
        shown_ = std::move(next);
        return;
    }
    const double now = motion::nowMs();
    // Trim, roll, slip and slide drags: the clips follow the pointer exactly (a glide would
    // lag behind it). A clip dragged along the storyline follows the pointer while its
    // neighbours glide out of the way.
    const bool direct = doc_->inGesture() && (drag_ == Drag::TrimStart || drag_ == Drag::TrimEnd || drag_ == Drag::Roll ||
                                              drag_ == Drag::Slip || drag_ == Drag::Slide);
    const ObjectId pinned =
        doc_->inGesture() && (drag_ == Drag::MovePrimary || drag_ == Drag::MoveConnected) ? dragHit_.id : 0;

    std::vector<ObjectId> added, removed;
    for (const auto& [id, g] : next)
        if (!shown_.count(id)) added.push_back(id);
    for (const auto& [id, g] : shown_)
        if (!next.count(id)) removed.push_back(id);

    // A blade (a new clip cut out of a clip that became shorter) and its undo (a clip
    // merging back) change clips in place: no glide, no fade.
    std::unordered_set<ObjectId> inPlace;
    auto within = [](const Shown& a, const Shown& b) { return a.start >= b.start - 1e-9 && a.end <= b.end + 1e-9; };
    auto overlap = [](const Shown& a, const Shown& b) { return a.start < b.end - 1e-9 && b.start < a.end - 1e-9; };
    if ((added.size() + removed.size()) * shown_.size() <= 4000000) {
        for (ObjectId id : added) {
            const Shown& piece = next.at(id);
            for (const auto& [oid, was] : shown_) {
                const auto is = next.find(oid);
                if (is == next.end() || was.lane != piece.lane) continue;
                if (within(piece, was) && within(is->second, was) && !overlap(piece, is->second)) {
                    inPlace.insert(id);
                    inPlace.insert(oid);
                    break;
                }
            }
        }
        for (ObjectId id : removed) {
            const Shown& piece = shown_.at(id);
            for (const auto& [nid, is] : next) {
                const auto was = shown_.find(nid);
                if (was == shown_.end() || is.lane != piece.lane) continue;
                if (within(piece, is) && within(was->second, is) && !overlap(piece, was->second)) {
                    inPlace.insert(id);
                    inPlace.insert(nid);
                    break;
                }
            }
        }
    }

    bool any = false;
    for (const auto& [id, n] : next) {
        const auto it = shown_.find(id);
        if (it == shown_.end()) {
            // Inserted: fades in at its place. An undo that brings a clip back while its ghost
            // still fades continues from the ghost's opacity.
            double from = 0;
            if (!ghosts_.empty())
                std::erase_if(ghosts_, [&](const Ghost& gh) {
                    if (gh.id != id) return false;
                    from = std::max(from, gh.fade.value(now));
                    return true;
                });
            if (direct || id == pinned || inPlace.count(id)) continue;
            ClipAnim& a = clipAnims_[id];
            a = ClipAnim{};
            a.appear.animate(from, 1, now, motion::kAppearMs);
            any = true;
            continue;
        }
        const Shown& o = it->second;
        if (o.start == n.start && o.end == n.end && o.top == n.top) continue;  // a running glide continues
        if (direct || id == pinned || inPlace.count(id)) {
            clipAnims_.erase(id);
            continue;
        }
        // Moved or resized: glide from where it is painted now (retargets without a jump).
        ClipAnim& a = clipAnims_[id];
        a.dStart.animate(o.start + a.dStart.value(now) - n.start, 0, now, motion::kRippleMs);
        a.dEnd.animate(o.end + a.dEnd.value(now) - n.end, 0, now, motion::kRippleMs);
        a.dTop.animate(o.top + a.dTop.value(now) - n.top, 0, now, motion::kRippleMs);
        any = true;
    }
    if (!removed.empty()) {
        // Deleted: a ghost with the old colour and name fades out where it was painted.
        std::vector<PlacedClip> oldPlaced;
        std::unordered_map<ObjectId, const PlacedClip*> old;
        if (before) {
            oldPlaced = layoutSequence(before->sequence());
            for (const auto& pc : oldPlaced) old[pc.clip->id] = &pc;
        }
        for (ObjectId id : removed) {
            const auto anim = clipAnims_.find(id);
            if (!direct && !inPlace.count(id)) {
                const Shown& o = shown_.at(id);
                Ghost g;
                g.id = id;
                g.start = o.start;
                g.end = o.end;
                g.top = o.top;
                g.height = laneHeight(o.lane);
                double opacity = 1;
                if (anim != clipAnims_.end()) {
                    g.start += anim->second.dStart.value(now);
                    g.end += anim->second.dEnd.value(now);
                    g.top += anim->second.dTop.value(now);
                    opacity = anim->second.appear.value(now);
                }
                g.fill = theme::clipVideo();
                bool frameOnly = false;  // a connected storyline: only its frame was drawn
                if (const auto pc = old.find(id); pc != old.end()) {
                    const Clip& c = *pc->second->clip;
                    frameOnly = c.isStoryline();
                    if (!frameOnly) g.fill = clipFill(c, before->project.findAsset(c.assetId));
                    if (!c.isGap() && !frameOnly) g.name = QString::fromStdString(c.name);
                }
                g.fade.animate(opacity, 0, now, motion::kDisappearMs);
                if (!frameOnly) {
                    ghosts_.push_back(std::move(g));
                    any = true;
                }
            }
            if (anim != clipAnims_.end()) clipAnims_.erase(anim);
        }
    }
    shown_ = std::move(next);
    if (any) startTicker();
}

void TimelineWidget::syncSelection() {
    const auto& sel = doc_->selection();
    if (!motion::enabled()) {
        selectionFade_.clear();
        shownSelection_ = sel;
        return;
    }
    const double now = motion::nowMs();
    bool any = false;
    for (ObjectId id : sel)
        if (!shownSelection_.count(id)) {
            const double from = selectionAmount(id, false, now);
            selectionFade_[id].animate(from, 1, now, motion::kSelectMs);
            any = true;
        }
    for (ObjectId id : shownSelection_)
        if (!sel.count(id)) {
            const double from = selectionAmount(id, true, now);
            selectionFade_[id].animate(from, 0, now, motion::kSelectMs);
            any = true;
        }
    shownSelection_ = sel;
    if (any) startTicker();
}

double TimelineWidget::selectionAmount(ObjectId id, bool selected, double now) const {
    if (!selectionFade_.empty())
        if (auto it = selectionFade_.find(id); it != selectionFade_.end() && it->second.running(now))
            return it->second.value(now);
    return selected ? 1.0 : 0.0;
}

double TimelineWidget::hoverAmount(ObjectId id, double now) const {
    if (!hoverFade_.empty())
        if (auto it = hoverFade_.find(id); it != hoverFade_.end() && it->second.running(now)) return it->second.value(now);
    return id != 0 && id == hoverId_ ? 1.0 : 0.0;
}

void TimelineWidget::setHoverClip(ObjectId id) {
    if (id == hoverId_) return;
    const double now = motion::nowMs();
    const ObjectId old = hoverId_;
    const double oldAmount = old ? hoverAmount(old, now) : 0, newAmount = id ? hoverAmount(id, now) : 0;
    hoverId_ = id;
    if (!motion::enabled()) {
        hoverFade_.clear();
    } else {
        if (old) hoverFade_[old].animate(oldAmount, 0, now, motion::kHoverMs);
        if (id) hoverFade_[id].animate(newAmount, 1, now, motion::kHoverMs);
        startTicker();
    }
    update();
}

void TimelineWidget::setSnapLine(Ticks t) {
    if (snapLine_ >= 0 && t < 0 && motion::enabled()) {
        fadingSnapLine_ = snapLine_;
        snapFade_.animate(1, 0, motion::nowMs(), motion::kGuideFadeMs);
        startTicker();
    }
    if (t >= 0) fadingSnapLine_ = -1;
    snapLine_ = t;
}

void TimelineWidget::startTicker() {
    if (motion::enabled()) ticker_->start();
}

void TimelineWidget::animationTick() {
    if (!motion::enabled()) {  // turned off (preference) while something moved
        finishAnimations();
        return;
    }
    const double now = motion::nowMs();
    for (auto it = clipAnims_.begin(); it != clipAnims_.end();)
        it = it->second.running(now) ? std::next(it) : clipAnims_.erase(it);
    std::erase_if(ghosts_, [&](const Ghost& g) { return !g.fade.running(now); });
    std::erase_if(selectionFade_, [&](const auto& kv) { return !kv.second.running(now); });
    std::erase_if(hoverFade_, [&](const auto& kv) { return !kv.second.running(now); });
    if (fadingSnapLine_ >= 0 && !snapFade_.running(now)) fadingSnapLine_ = -1;
    if (view_.active && !view_.s.running(now)) view_.active = false;
    const bool busy = !clipAnims_.empty() || !ghosts_.empty() || !selectionFade_.empty() || !hoverFade_.empty() ||
                      fadingSnapLine_ >= 0 || view_.active;
    if (!busy) ticker_->stop();  // idle: no timer, no repaints
    update();                    // the last one paints the final state
}

void TimelineWidget::finishAnimations() {
    clipAnims_.clear();
    ghosts_.clear();
    selectionFade_.clear();
    hoverFade_.clear();
    fadingSnapLine_ = -1;
    view_.active = false;
    shownSelection_ = doc_->selection();
    ticker_->stop();
    update();
}

// ---------------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------------

void TimelineWidget::paintEvent(QPaintEvent* event) {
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
    // Paint with the zoom/scroll as shown now; the final values come back afterwards, so
    // everything outside painting (hit-testing, edits) keeps using them.
    const double now = motion::nowMs();
    struct ViewSwap {
        double& px;
        double& sc;
        double finalPx, finalSc;
        ~ViewSwap() {
            px = finalPx;
            sc = finalSc;
        }
    } viewSwap{pxPerSecond_, scrollX_, pxPerSecond_, scrollX_};
    {
        double px, sc;
        displayView(now, &px, &sc);
        pxPerSecond_ = px;
        scrollX_ = sc;
    }
    // While the zoom animates, in-between zoom levels only use cached thumbnails.
    const bool requestThumbs = !view_.active || view_.px0 == viewSwap.finalPx;
    // Only clips crossing the repainted area are drawn (the playhead repaints two strips).
    const QRect dirty = event->rect();
    auto outside = [&](const QRectF& r) { return r.right() + 3 < dirty.left() || r.left() - 3 > dirty.right(); };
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

    // Clips (where they are painted: model layout + drop gap + running glides)
    auto placed = layoutSequence(seq);
    const auto& sel = doc_->selection();
    const auto shifts = dropShifts(placed);
    auto shownRect = [&](const PlacedClip& pc, double* opacity) {
        double shift = 0;
        if (!shifts.empty())
            if (auto it = shifts.find(pc.clip->id); it != shifts.end()) shift = it->second;
        return paintRect(pc, now, shift, pxPerSecond_, scrollX_, opacity);
    };
    // Lanes scroll under the ruler: clip their painting to the area below it.
    p.setClipRect(QRect(0, kRulerH, width(), height() - kRulerH));
    // Deleted clips fade out where they were, under the clips gliding over them.
    for (const Ghost& g : ghosts_) {
        const double o = g.fade.value(now);
        if (o <= 0.01) continue;
        const double x0 = g.start * pxPerSecond_ - scrollX_, x1 = g.end * pxPerSecond_ - scrollX_;
        QRectF body(x0 + 0.5, g.top + 0.5, std::max(1.0, x1 - x0) - 1, g.height - 1);
        if (body.right() < 0 || body.left() > width() || outside(body)) continue;
        const double inset = (1.0 - o) * g.height * 0.08;  // shrinks a little as it fades
        body.adjust(0, inset, 0, -inset);
        p.setOpacity(o);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPainterPath path;
        path.addRoundedRect(body, 4, 4);
        p.fillPath(path, g.fill);
        p.setRenderHint(QPainter::Antialiasing, false);
        if (body.width() > 24 && !g.name.isEmpty()) {
            p.setPen(theme::clipText());
            const QRectF textRect = body.adjusted(6, 3, -6, -3);
            p.drawText(textRect, Qt::AlignLeft | Qt::AlignTop, p.fontMetrics().elidedText(g.name, Qt::ElideRight, int(textRect.width())));
        }
    }
    p.setOpacity(1.0);
    // Connected storylines: a frame around their clips (selectable by its top edge).
    const QColor storylineFrame(120, 120, 130);
    for (const auto& pc : placed) {
        if (!pc.clip->isStoryline()) continue;
        QRectF r = shownRect(pc, nullptr).adjusted(-2, -3, 2, 2);
        const double sa = selectionAmount(pc.clip->id, sel.count(pc.clip->id) > 0, now);
        const QColor frame = mix(storylineFrame, theme::selection(), sa);
        p.setPen(QPen(frame, 1.0 + sa));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r);
        p.fillRect(QRectF(r.left(), r.top(), r.width(), 3), frame);
    }
    for (const auto& pc : placed) {
        if (pc.clip->isStoryline()) continue;
        double opacity = 1;
        QRectF r = shownRect(pc, &opacity);
        if (r.right() < 0 || r.left() > width()) continue;
        if (outside(r)) continue;
        const Clip& c = *pc.clip;
        const Asset* a = doc_->project().findAsset(c.assetId);
        QColor fill = clipFill(c, a);
        if (const double h = hoverAmount(c.id, now); h > 0) fill = mix(fill, fill.lighter(122), h);
        const double sa = selectionAmount(c.id, sel.count(c.id) > 0, now);
        if (p.opacity() != opacity) p.setOpacity(opacity);  // < 1 while an inserted clip fades in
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
            p.fillRect(body, mix(fill, theme::selection(), sa));
            continue;
        }
        p.setRenderHint(QPainter::Antialiasing, true);
        QPainterPath path;
        path.addRoundedRect(body, 4, 4);
        p.fillPath(path, fill);
        // The selection outline blends in (and out) instead of switching.
        p.setPen(QPen(mix(fill.lighter(140), theme::selection(), sa), 1.0 + sa));
        p.drawPath(path);
        p.setRenderHint(QPainter::Antialiasing, false);
        if (a && !c.isGap() && r.height() > 30) paintClipContents(p, pc, body, *a, requestThumbs, dirty);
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
            const QString shown = p.fontMetrics().elidedText(name, Qt::ElideRight, int(nameRect.width()));
            // Over the filmstrip the name sits on a dark label so it stays readable on any picture.
            const bool overFilm = a && a->info.hasVideo && !c.isGap() && r.height() > 30;
            if (overFilm) {
                const double lw = p.fontMetrics().horizontalAdvance(shown) + 8, lh = p.fontMetrics().height() + 2;
                p.setRenderHint(QPainter::Antialiasing, true);
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(0, 0, 0, 125));
                p.drawRoundedRect(QRectF(nameRect.left() - 4, nameRect.top() - 1, std::min(lw, nameRect.width() + 8), lh), 3, 3);
                p.setRenderHint(QPainter::Antialiasing, false);
                p.setPen(theme::clipText());
            }
            p.drawText(nameRect, Qt::AlignLeft | Qt::AlignTop, shown);
            if (showDur) {
                p.setPen(overFilm ? QColor(225, 225, 230) : theme::textDim().lighter(130));
                if (overFilm) {
                    const double dw = p.fontMetrics().horizontalAdvance(dur) + 8, lh = p.fontMetrics().height() + 2;
                    p.setRenderHint(QPainter::Antialiasing, true);
                    p.setPen(Qt::NoPen);
                    p.setBrush(QColor(0, 0, 0, 125));
                    p.drawRoundedRect(QRectF(textRect.right() - dw + 4, textRect.top() - 1, dw, lh), 3, 3);
                    p.setRenderHint(QPainter::Antialiasing, false);
                    p.setPen(QColor(225, 225, 230));
                }
                p.drawText(textRect, Qt::AlignRight | Qt::AlignTop, dur);
            }
        }
        if (!c.isGap()) paintClipBadges(p, pc, body);
    }
    p.setOpacity(1.0);
    // Transitions: a translucent bow-tie centred on the edit point after the clip.
    for (const auto& pc : placed) {
        const Clip& c = *pc.clip;
        if (pc.depth != 0 || c.transitionOut <= 0) continue;
        const Ticks half = c.transitionOut / 2;
        const QRectF r = shownRect(pc, nullptr);
        const double x0 = r.right() - ticksToSeconds(half) * pxPerSecond_;
        const double x1 = r.right() + ticksToSeconds(c.transitionOut - half) * pxPerSecond_;
        if (x1 < 0 || x0 > width() || x1 + 3 < dirty.left() || x0 - 3 > dirty.right()) continue;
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
    // Drop indicator (on the storyline: at the start of the gap opened for the media)
    if (dropActive_) {
        double x = xOf(dropTime_);
        int y = laneY(dropLane_);
        if (dropLane_ == 0 && !shifts.empty()) {
            QColor gap = theme::selection();
            gap.setAlpha(40);
            const double w = std::min(dropGapSec_, maxDropGapSec()) * pxPerSecond_;
            p.fillRect(QRectF(x, y, w, laneHeight(0)), gap);
        }
        p.setPen(QPen(theme::selection(), 2));
        p.drawLine(QPointF(x, y - 3), QPointF(x, y + laneHeight(dropLane_) + 3));
    }
    p.setClipping(false);
    // Snap guide: appears at once (precision feedback), fades out when the snap releases.
    if (snapLine_ >= 0 || fadingSnapLine_ >= 0) {
        QColor guide = theme::snapGuide();
        if (snapLine_ < 0) guide.setAlphaF(float(guide.alphaF() * std::clamp(snapFade_.value(now), 0.0, 1.0)));
        p.setPen(QPen(guide, 1, Qt::DashLine));
        double x = xOf(snapLine_ >= 0 ? snapLine_ : fadingSnapLine_);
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
    // Box selection.
    if (!marquee_.isEmpty()) {
        p.setRenderHint(QPainter::Antialiasing, false);
        p.fillRect(marquee_, QColor(255, 255, 255, 22));
        p.setPen(QPen(QColor(255, 255, 255, 150), 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawRect(marquee_);
    }
    // Drag feedback (trim delta and duration, move position, volume): a dark label above the
    // pointer, like Final Cut Pro's.
    if (!dragInfo_.isEmpty()) {
        QFont infoFont = p.font();
        infoFont.setFamilies({QStringLiteral("Menlo"), QStringLiteral("Consolas"), QStringLiteral("monospace")});
        p.setFont(infoFont);
        const QFontMetricsF fm(infoFont);
        const QSizeF sz(fm.horizontalAdvance(dragInfo_) + 14, fm.height() + 6);
        QRectF box(dragInfoPos_.x() - sz.width() / 2, dragInfoPos_.y() - sz.height() - 14, sz.width(), sz.height());
        box.moveLeft(std::clamp(box.left(), 2.0, std::max(2.0, width() - box.width() - 2)));
        box.moveTop(std::max(double(kRulerH) + 2, box.top()));
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(QColor(90, 90, 98), 1));
        p.setBrush(QColor(18, 18, 20, 235));
        p.drawRoundedRect(box, 4, 4);
        p.setPen(QColor(240, 240, 244));
        p.drawText(box, Qt::AlignCenter, dragInfo_);
    }
}

namespace {
// "+00:00:01:05" / "-00:00:00:12": a signed timecode for drag feedback.
QString signedTimecode(Ticks t, FrameRate rate) {
    return (t < 0 ? QStringLiteral("-") : QStringLiteral("+")) + QString::fromStdString(formatTimecode(std::abs(t), rate));
}
}  // namespace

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
    if (view_.active) {
        // A click lands on what the final zoom/scroll shows: end a running zoom or scroll.
        view_.active = false;
        update();
    }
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
        // Empty area: a click deselects and moves the playhead; a drag draws a selection box
        // (Ctrl/Shift add to the selection). The ruler scrubs.
        const bool add = e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier);
        marqueeBase_ = add ? doc_->selection() : std::set<ObjectId>{};
        if (!add) doc_->setSelection({});
        drag_ = Drag::MarqueePending;
        pressPos_ = pos;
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
        else if (hit->part == Hit::VolumeLine) pendingDrag_ = Drag::Volume;
        else if (hit->part == Hit::FadeInHandle) pendingDrag_ = Drag::FadeIn;
        else if (hit->part == Hit::FadeOutHandle) pendingDrag_ = Drag::FadeOut;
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
        setHoverClip(hit && !hit->placed.clip->isStoryline() ? hit->id : 0);
        if (tool_ == EditTool::Blade) setCursor(Qt::CrossCursor);
        else if (hit && hit->part == Hit::VolumeLine) setCursor(Qt::SizeVerCursor);
        else if (hit && hit->part != Hit::Body) setCursor(Qt::SizeHorCursor);
        else setCursor(Qt::ArrowCursor);
        update();
        return;
    }
    if (drag_ == Drag::Scrub) {
        emit seekRequested(frameSnap(timeAt(pos.x())));
        return;
    }
    if (drag_ == Drag::MarqueePending) {
        if (std::abs(pos.x() - pressPos_.x()) < 4 && std::abs(pos.y() - pressPos_.y()) < 4) return;
        drag_ = Drag::Marquee;
    }
    if (drag_ == Drag::Marquee) {
        marquee_ = QRectF(pressPos_, pos).normalized();
        std::set<ObjectId> sel = marqueeBase_;
        for (const auto& pc : layoutSequence(doc_->sequence()))
            if (!pc.clip->isStoryline() && !pc.clip->isGap() && clipRect(pc).intersects(marquee_)) sel.insert(pc.clip->id);
        if (sel != doc_->selection()) doc_->setSelection(sel);
        update();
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
    Ticks snapAt = -1;
    switch (drag_) {
        case Drag::TrimStart: {
            Ticks edge = snapTime(pc.range.start + dt, id, &snapped);
            Ticks delta = edge - pc.range.start;
            r = doc_->previewGesture([&](Timeline& tl) { return tl.rippleTrimStart(id, delta); });
            if (snapped) snapAt = edge;
            emit statusMessage(tr("Trim start %1").arg(QString::fromStdString(formatTimecode(delta, doc_->sequence().format.frameRate))));
            if (r) dragInfo_ = tr("%1   Duration %2").arg(signedTimecode(-delta, doc_->sequence().format.frameRate),
                                                         QString::fromStdString(formatTimecode(pc.range.duration - delta, doc_->sequence().format.frameRate)));
            break;
        }
        case Drag::TrimEnd: {
            Ticks edge = snapTime(pc.range.end() + dt, id, &snapped);
            Ticks delta = edge - pc.range.end();
            r = doc_->previewGesture([&](Timeline& tl) { return tl.rippleTrimEnd(id, delta); });
            if (snapped) snapAt = edge;
            emit statusMessage(tr("Trim end %1").arg(QString::fromStdString(formatTimecode(delta, doc_->sequence().format.frameRate))));
            if (r) dragInfo_ = tr("%1   Duration %2").arg(signedTimecode(delta, doc_->sequence().format.frameRate),
                                                         QString::fromStdString(formatTimecode(pc.range.duration + delta, doc_->sequence().format.frameRate)));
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
            if (snapped) snapAt = edge;
            if (r) dragInfo_ = tr("Roll %1").arg(signedTimecode(delta, doc_->sequence().format.frameRate));
            break;
        }
        case Drag::Slip: {
            Ticks delta = frameSnap(std::abs(dt)) * (dt < 0 ? 1 : -1);  // drag right reveals earlier media
            r = doc_->previewGesture([&](Timeline& tl) { return tl.slip(id, delta); });
            emit statusMessage(tr("Slip %1").arg(QString::fromStdString(formatTimecode(-delta, doc_->sequence().format.frameRate))));
            if (r) dragInfo_ = tr("Slip %1").arg(signedTimecode(-delta, doc_->sequence().format.frameRate));
            break;
        }
        case Drag::Slide: {
            Ticks start = snapTime(pc.range.start + dt, id, &snapped);
            Ticks delta = start - pc.range.start;
            r = doc_->previewGesture([&](Timeline& tl) { return tl.slide(id, delta); });
            if (snapped) snapAt = start;
            if (r) dragInfo_ = tr("Slide %1").arg(signedTimecode(delta, doc_->sequence().format.frameRate));
            break;
        }
        case Drag::MovePrimary: {
            Ticks start = pc.range.start + dt;
            r = doc_->previewGesture([&](Timeline& tl) { return tl.movePrimary(id, frameSnap(start)); });
            if (r) dragInfo_ = QString::fromStdString(formatTimecode(frameSnap(std::max<Ticks>(0, start)), doc_->sequence().format.frameRate));
            break;
        }
        case Drag::MoveConnected: {
            Ticks start = snapTime(pc.range.start + dt, id, &snapped);
            int lane = laneAt(int(pos.y()));
            if (lane == 0) lane = pc.lane > 0 ? 1 : -1;
            r = doc_->previewGesture([&](Timeline& tl) { return tl.moveConnected(id, start, lane); });
            if (snapped) snapAt = start;
            if (r) dragInfo_ = QString::fromStdString(formatTimecode(std::max<Ticks>(0, start), doc_->sequence().format.frameRate));
            break;
        }
        case Drag::Volume: {
            QRectF band;
            if (!audioBand(pc, clipRect(pc).adjusted(0.5, 0.5, -0.5, -0.5), &band)) break;
            const double db = std::clamp(std::round(dbAtY(band, pos.y()) * 2.0) / 2.0, -96.0, 12.0);
            r = doc_->previewGesture([&](Timeline& tl) -> EditResult {
                auto cur = tl.find(id);
                if (!cur) return EditResult::fail("Clip not found");
                ClipSettings st = cur->clip->settings;
                st.volumeDb = db;
                return tl.setClipSettings(id, st);
            });
            dragInfo_ = db <= -96.0 ? tr("-∞ dB") : tr("%1 dB").arg(db > 0 ? QStringLiteral("+%1").arg(db, 0, 'f', 1) : QString::number(db, 'f', 1));
            break;
        }
        case Drag::FadeIn:
        case Drag::FadeOut: {
            const FrameRate rate = doc_->sequence().format.frameRate;
            Ticks len = drag_ == Drag::FadeIn ? timeAt(pos.x()) - pc.range.start : pc.range.end() - timeAt(pos.x());
            len = std::clamp<Ticks>(frameSnap(len), 0, pc.range.duration / 2);
            r = doc_->previewGesture([&](Timeline& tl) -> EditResult {
                auto cur = tl.find(id);
                if (!cur) return EditResult::fail("Clip not found");
                ClipSettings st = cur->clip->settings;
                (drag_ == Drag::FadeIn ? st.fadeIn : st.fadeOut) = len;
                return tl.setClipSettings(id, st);
            });
            dragInfo_ = (drag_ == Drag::FadeIn ? tr("Fade In %1") : tr("Fade Out %1")).arg(QString::fromStdString(formatTimecode(len, rate)));
            break;
        }
        default: break;
    }
    dragInfoPos_ = pos;
    setSnapLine(snapAt);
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
            case Drag::Volume: label = tr("Adjust Volume"); break;
            case Drag::FadeIn:
            case Drag::FadeOut: label = tr("Adjust Audio Fade"); break;
            default: label = tr("Edit");
        }
        doc_->commitGesture(label);
    }
    drag_ = Drag::None;
    pendingDrag_ = Drag::None;
    dragInfo_.clear();
    marquee_ = QRectF();
    setSnapLine(-1);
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

void TimelineWidget::contextMenuEvent(QContextMenuEvent* e) {
    // Like Final Cut Pro: right-clicking a clip selects it (keeping a selection it belongs to).
    std::optional<Hit> hit;
    if (e->pos().y() >= kRulerH) hit = hitTest(e->pos());
    const bool onClip = hit && !hit->placed.clip->isGap() && !hit->placed.clip->isStoryline();
    if (onClip && !doc_->selection().count(hit->id)) doc_->setSelection({hit->id});
    emit contextMenuRequested(e->globalPos(), onClip);
}

void TimelineWidget::leaveEvent(QEvent*) {
    hoverX_ = -1;
    setHoverClip(0);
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
    const double x0 = body.left() - 0.5;  // the clip's left edge as painted (it may be gliding)
    for (Ticks t : times) {
        const double x = x0 + ticksToSeconds(t - c.start) * pxPerSecond_;
        if (x < body.left() - 1 || x > body.right() + 1) continue;
        p.drawPolygon(QPolygonF({QPointF(x, y - 4), QPointF(x + 4, y), QPointF(x, y + 4), QPointF(x - 4, y)}));
    }
    p.setBrush(Qt::NoBrush);
    p.setRenderHint(QPainter::Antialiasing, false);
}

void TimelineWidget::paintClipContents(QPainter& p, const PlacedClip& pc, const QRectF& body, const Asset& a,
                                       bool requestThumbs, const QRect& dirty) {
    if (!cache_ || !a.online) return;
    const Clip& c = *pc.clip;
    const double secPerPx = 1.0 / pxPerSecond_;
    const QRectF onScreen = body.intersected(QRectF(0, 0, width(), height()));
    if (onScreen.width() < 2) return;
    // Only the repainted part (a playhead strip during playback): same pixels, less work.
    const QRectF visible = onScreen.intersected(QRectF(dirty));
    if (visible.isEmpty()) return;
    p.save();
    // Final Cut Pro layout: the filmstrip fills the clip (inside its rounded corners, the name
    // is drawn over it), audio is a darker band at the bottom with the waveform rising from
    // the bottom edge. Audio-only clips keep a name line above the waveform.
    QPainterPath inner;
    inner.addRoundedRect(body.adjusted(1, 1, -1, -1), 3, 3);
    p.setClipPath(inner);
    const bool hasVideo = a.info.hasVideo, hasAudio = a.info.hasAudio;
    const double top = hasVideo ? body.top() + 1 : body.top() + 16;
    double waveH = hasAudio ? (hasVideo ? std::round(body.height() * 0.34) : body.bottom() - top - 1) : 0;
    double stripH = hasVideo ? body.bottom() - 1 - top - waveH : 0;
    // Filmstrip: tiles on a fixed grid from the clip start so they don't shimmer while scrolling.
    if (hasVideo && stripH >= 10) {
        int th = int(stripH);
        double aspect = a.info.height > 0 ? double(a.info.width) / a.info.height : 16.0 / 9.0;
        double tw = std::max(8.0, th * aspect);
        int first = int(std::floor((visible.left() - body.left()) / tw));
        for (int i = std::max(0, first); body.left() + i * tw < visible.right(); ++i) {
            double x = body.left() + i * tw;
            Ticks src = c.start + secondsToTicks((x - body.left()) * secPerPx);
            QImage img = cache_->thumbnail(a, src, th, requestThumbs);
            QRectF tile(x, top, tw, th);
            if (!img.isNull()) p.drawImage(tile, img);
            else p.fillRect(tile.adjusted(1, 1, -1, -1), QColor(0, 0, 0, 40));
        }
    }
    // Waveform: peak envelope scaled by the clip volume, rising from the bottom of the audio
    // band (on a darker band under the filmstrip of clips with video).
    if (hasAudio && waveH >= 4) {
        const double base = body.bottom() - 1, bandTop = base - waveH;
        if (hasVideo) p.fillRect(QRectF(visible.left(), bandTop, visible.width(), waveH), QColor(16, 28, 48, 150));
        if (WaveformPtr wf = cache_->waveform(a)) {
            double gain = std::pow(10.0, c.settings.volumeDb / 20.0);
            p.setPen(hasVideo ? QColor(126, 178, 246) : QColor(132, 224, 160));
            for (int x = int(visible.left()); x < int(visible.right()); ++x) {
                double t0 = ticksToSeconds(c.start) + (x - body.left()) * secPerPx;
                size_t b0 = size_t(std::max(0.0, t0 * wf->bucketsPerSecond));
                size_t b1 = std::max(b0 + 1, size_t(std::max(0.0, (t0 + secPerPx) * wf->bucketsPerSecond)));
                float peak = 0;
                for (size_t b = b0; b < b1 && b < wf->peaks.size(); ++b) peak = std::max(peak, wf->peaks[b]);
                const double amp = std::min(1.0, peak * gain) * (waveH - 2);
                if (amp >= 0.5) p.drawLine(QPointF(x, base), QPointF(x, base - amp));
            }
        }
        // Volume line and audio fades (drag them on the clip; Final Cut Pro's controls).
        QRectF band;
        if (audioBand(pc, body, &band)) {
            const double vy = volumeY(band, c.settings.volumeDb);
            const double xin = body.left() + ticksToSeconds(c.settings.fadeIn) * pxPerSecond_;
            const double xout = body.right() - ticksToSeconds(c.settings.fadeOut) * pxPerSecond_;
            p.setRenderHint(QPainter::Antialiasing, true);
            QPainterPath line;
            line.moveTo(body.left(), c.settings.fadeIn > 0 ? band.bottom() : vy);
            line.lineTo(xin, vy);
            line.lineTo(xout, vy);
            line.lineTo(body.right(), c.settings.fadeOut > 0 ? band.bottom() : vy);
            p.setPen(QPen(QColor(236, 236, 240, 210), 1.2));
            p.setBrush(Qt::NoBrush);
            p.drawPath(line);
            const bool active = hoverId_ == c.id || doc_->selection().count(c.id);
            if (active) {
                p.setPen(QPen(QColor(20, 20, 22), 1));
                p.setBrush(QColor(240, 240, 244));
                p.drawEllipse(QPointF(xin + 4, band.top() + 4), 3.5, 3.5);
                p.drawEllipse(QPointF(xout - 4, band.top() + 4), 3.5, 3.5);
            }
            p.setRenderHint(QPainter::Antialiasing, false);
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

// Trackpads (pixel deltas, scroll phases) scroll and zoom 1:1 with the fingers, momentum
// included: the OS already animates them. A mouse-wheel notch glides over a short time.
void TimelineWidget::wheelEvent(QWheelEvent* e) {
    const bool continuous = !e->pixelDelta().isNull() || e->phase() != Qt::NoScrollPhase;
    if (e->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) {
        // Alt can turn the wheel into a horizontal one on some platforms.
        const int angle = e->angleDelta().y() != 0 ? e->angleDelta().y() : e->angleDelta().x();
        if (angle != 0) {
            // One notch (120) = x1.25, as before; small high-resolution steps zoom less.
            const bool notch = !continuous && std::abs(angle) >= 120;
            zoomBy(std::pow(1.25, angle / 120.0), e->position().x(), notch ? motion::kZoomMs : 0);
        }
        e->accept();
        return;
    }
    // Vertical scrolling when the lanes do not fit: a vertical trackpad swipe, or Shift with
    // a mouse wheel. Otherwise scrolling moves along the timeline.
    if (maxScrollY() > 0) {
        const QPoint pd = e->pixelDelta();
        int dy = 0;
        if (!pd.isNull() && std::abs(pd.y()) > std::abs(pd.x())) dy = -pd.y();
        else if (pd.isNull() && (e->modifiers() & Qt::ShiftModifier)) dy = -e->angleDelta().y() / 3;
        if (dy != 0) {
            setScrollY(scrollY_ + dy);
            e->accept();
            return;
        }
    }
    int delta = 0;
    if (const QPoint pd = e->pixelDelta(); !pd.isNull()) {
        delta = -(std::abs(pd.x()) >= std::abs(pd.y()) ? pd.x() : pd.y());  // pixel-precise, dominant axis
    } else {
        delta = e->angleDelta().x() != 0 ? -e->angleDelta().x() : -e->angleDelta().y();
    }
    if (delta != 0) {
        const bool notch = !continuous && std::abs(delta) >= 120;
        // Animated steps add to the final position, so fast wheel spins accumulate.
        setScroll(double(hbar_->value() + delta), notch ? motion::kScrollMs : 0);
    }
    e->accept();
}

bool TimelineWidget::event(QEvent* e) {
    if (e->type() == QEvent::NativeGesture) {
        auto* g = static_cast<QNativeGestureEvent*>(e);
        switch (g->gestureType()) {
            case Qt::ZoomNativeGesture:  // trackpad pinch (macOS): value() is the magnification step
                zoomBy(std::clamp(1.0 + g->value(), 0.5, 2.0), g->position().x(), 0);
                return true;
            case Qt::SmartZoomNativeGesture:  // two-finger double tap
                zoomToFit(true);
                return true;
            case Qt::BeginNativeGesture:
            case Qt::EndNativeGesture: return true;
            default: break;
        }
    }
    return QWidget::event(e);
}

// ---------------------------------------------------------------------------------
// Drag and drop from the media browser
// ---------------------------------------------------------------------------------

void TimelineWidget::dragEnterEvent(QDragEnterEvent* e) {
    if (e->mimeData()->hasFormat(kEffectMime)) {  // effect / transition / title from the effects browser
        e->acceptProposedAction();
        return;
    }
    if (e->mimeData()->hasFormat(kAssetMime)) {
        e->acceptProposedAction();
        dropActive_ = true;
        // The storyline opens a gap as long as the dragged media (as dropEvent inserts it).
        dropGapSec_ = 0;
        for (ObjectId aid : decodeIds(e->mimeData()->data(kAssetMime)))
            if (const Asset* a = doc_->project().findAsset(aid))
                dropGapSec_ += a->info.isStill ? 5.0 : ticksToSeconds(a->info.duration);
    }
}

void TimelineWidget::dragMoveEvent(QDragMoveEvent* e) {
    if (e->mimeData()->hasFormat(kEffectMime)) {
        // Effects need a clip under the pointer (highlighted); titles go anywhere.
        const QString payload = QString::fromUtf8(e->mimeData()->data(kEffectMime));
        auto hit = hitTest(e->position());
        const bool onClip = hit && !hit->placed.clip->isGap() && !hit->placed.clip->isStoryline();
        setHoverClip(onClip ? hit->id : 0);
        if (onClip || payload.startsWith(QString::number(EffectsBrowser::TitlesPage) + ':')) e->acceptProposedAction();
        else e->ignore();
        return;
    }
    if (!e->mimeData()->hasFormat(kAssetMime)) return;
    QPointF pos = e->position();
    const int lastLane = dropLane_;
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
    const bool moved = t != dropTime_ || dropLane_ != lastLane;
    dropTime_ = t;
    e->acceptProposedAction();
    if (moved) syncLayout();  // the gap glides to the new insertion point
    update();
}

void TimelineWidget::dragLeaveEvent(QDragLeaveEvent*) {
    dropActive_ = false;
    syncLayout();  // the gap closes
    update();
}

void TimelineWidget::dropEvent(QDropEvent* e) {
    if (e->mimeData()->hasFormat(kEffectMime)) {
        auto hit = hitTest(e->position());
        const bool onClip = hit && !hit->placed.clip->isGap() && !hit->placed.clip->isStoryline();
        setHoverClip(0);
        emit effectDropped(QString::fromUtf8(e->mimeData()->data(kEffectMime)), onClip ? qint64(hit->id) : 0,
                           qint64(frameSnap(timeAt(e->position().x()))));
        e->acceptProposedAction();
        return;
    }
    dropActive_ = false;
    auto ids = decodeIds(e->mimeData()->data(kAssetMime));
    if (ids.empty()) {
        syncLayout();
        return;
    }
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
    syncLayout();  // nothing inserted (error): the gap closes; otherwise already in sync
    e->acceptProposedAction();
    update();
}

}  // namespace vela
