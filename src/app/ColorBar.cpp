#include "ColorBar.h"

#include "Document.h"
#include "Language.h"

#include "vela/core/Timeline.h"
#include "vela/media/Effects.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>

#include <algorithm>
#include <cmath>

namespace vela {

namespace {

constexpr double kHandleR = 6.0;      // handle radius (main handle +1)
constexpr double kLightMid = 0.2;     // middle handle travel either side of the centre
constexpr double kExposureRange = 1.5;  // EV at the ends of that travel
constexpr double kContrastW0 = 0.2;   // half-distance of the outer handles at contrast 0

}  // namespace

// =====================================================================================
// AdjustSlider
// =====================================================================================

AdjustSlider::AdjustSlider(QWidget* parent) : QWidget(parent) {
    setMouseTracking(false);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFixedHeight(22);
}

void AdjustSlider::setGradient(const std::vector<std::pair<double, QColor>>& stops) {
    stops_ = stops;
    update();
}

void AdjustSlider::setHandles(const std::vector<double>& positions, int main) {
    pos_ = positions;
    for (double& p : pos_) p = std::clamp(p, 0.0, 1.0);
    main_ = std::clamp(main, 0, std::max(0, int(pos_.size()) - 1));
    update();
}

QRectF AdjustSlider::track() const {
    const double inset = kHandleR + 2;
    return QRectF(inset, height() / 2.0 - 3, std::max(1.0, width() - 2 * inset), 6);
}

double AdjustSlider::toPos(double x) const {
    const QRectF t = track();
    return std::clamp((x - t.left()) / t.width(), 0.0, 1.0);
}

void AdjustSlider::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF t = track();
    QLinearGradient g(t.topLeft(), t.topRight());
    for (const auto& [at, c] : stops_) g.setColorAt(at, isEnabled() ? c : QColor(c).darker(170));
    p.setPen(QPen(QColor(0, 0, 0, 140), 1));
    p.setBrush(g);
    p.drawRoundedRect(t, 3, 3);
    for (size_t i = 0; i < pos_.size(); ++i) {
        const bool main = int(i) == main_;
        const double r = kHandleR + (main ? 1.0 : 0.0) + (int(i) == active_ ? 1.0 : 0.0);
        const QPointF c(t.left() + pos_[i] * t.width(), t.center().y());
        p.setPen(QPen(QColor(0, 0, 0, 160), 1));
        p.setBrush(isEnabled() ? (main ? QColor(250, 250, 252) : QColor(200, 200, 206)) : QColor(110, 110, 116));
        p.drawEllipse(c, r, r);
    }
}

void AdjustSlider::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton || pos_.empty()) return;
    const QRectF t = track();
    const double x = e->position().x();
    // Nearest handle under the pointer, else the main handle jumps to the click.
    int best = -1;
    double bestD = kHandleR + 4;
    for (size_t i = 0; i < pos_.size(); ++i) {
        const double d = std::abs(t.left() + pos_[i] * t.width() - x);
        if (d <= bestD) {
            best = int(i);
            bestD = d;
        }
    }
    active_ = best >= 0 ? best : main_;
    grabOffset_ = best >= 0 ? x - (t.left() + pos_[size_t(active_)] * t.width()) : 0;
    emit dragStarted();
    moveActive(x);
}

void AdjustSlider::mouseMoveEvent(QMouseEvent* e) {
    if (active_ >= 0) moveActive(e->position().x());
}

void AdjustSlider::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton || active_ < 0) return;
    active_ = -1;
    update();
    emit dragFinished();
}

void AdjustSlider::mouseDoubleClickEvent(QMouseEvent* e) {
    if (e->button() == Qt::LeftButton) emit resetRequested();
}

void AdjustSlider::moveActive(double x) {
    const double p = toPos(x - grabOffset_);
    if (constrain_) pos_ = constrain_(active_, p, pos_);
    else pos_[size_t(active_)] = p;
    update();
    emit moved();
}

// =====================================================================================
// ColorBar
// =====================================================================================

std::vector<double> ColorBar::lightHandles(double exposure, double contrast) {
    const double m = 0.5 + std::clamp(exposure, -kExposureRange, kExposureRange) / kExposureRange * kLightMid;
    const double w = kContrastW0 * (1.0 - 0.5 * std::clamp(contrast, -1.0, 1.0));
    return {m - w, m, m + w};
}

void ColorBar::lightValues(const std::vector<double>& h, double* exposure, double* contrast) {
    const double m = h[1], w = (h[2] - h[0]) / 2.0;
    *exposure = std::clamp((m - 0.5) / kLightMid * kExposureRange, -kExposureRange, kExposureRange);
    *contrast = std::clamp(2.0 * (1.0 - w / kContrastW0), -1.0, 1.0);
    // Snap the centre detents so a slider dragged back home is exactly neutral.
    if (std::abs(*exposure) < 0.02) *exposure = 0;
    if (std::abs(*contrast) < 0.02) *contrast = 0;
}

ColorBar::ColorBar(Document* doc, QWidget* parent) : QWidget(parent), doc_(doc) {
    setObjectName("colorBar");
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet("QWidget#colorBar { background: #1f1f22; border-bottom: 1px solid #0e0e0f; }"
                  "QLabel { color: #8e8e96; }");
    setFixedHeight(34);
    auto* l = new QHBoxLayout(this);
    l->setContentsMargins(10, 0, 8, 0);
    l->setSpacing(6);

    auto caption = [&](const QString& text) {
        auto* c = new QLabel(text);
        l->addWidget(c);
        return c;
    };
    light_ = new AdjustSlider;
    light_->setObjectName("colorLight");
    light_->setGradient({{0.0, QColor(8, 8, 9)}, {0.5, QColor(128, 128, 130)}, {1.0, QColor(246, 246, 248)}});
    light_->setHandles(lightHandles(0, 0), 1);
    light_->setToolTip(tr("Brightness and contrast: drag the middle handle to brighten or darken, "
                          "drag an outer handle inward for more contrast. Double-click to reset."));
    light_->setConstraint([](int i, double p, const std::vector<double>& h) {
        double m = h[1], w = (h[2] - h[0]) / 2.0;
        if (i == 1) m = std::clamp(p, 0.5 - kLightMid, 0.5 + kLightMid);
        else w = std::clamp(i == 0 ? m - p : p - m, kContrastW0 * 0.5, kContrastW0 * 1.5);
        return std::vector<double>{m - w, m, m + w};
    });
    sat_ = new AdjustSlider;
    sat_->setObjectName("colorSaturation");
    sat_->setGradient({{0.0, QColor(110, 110, 112)}, {0.5, QColor(168, 150, 118)}, {0.78, QColor(232, 168, 40)}, {1.0, QColor(52, 196, 96)}});
    sat_->setHandles({saturationPos(1.0)}, 0);
    sat_->setToolTip(tr("Saturation: left for muted colours, right for vivid colours. Double-click to reset."));
    temp_ = new AdjustSlider;
    temp_->setObjectName("colorTemperature");
    temp_->setGradient({{0.0, QColor(54, 116, 236)}, {0.5, QColor(190, 194, 200)}, {1.0, QColor(242, 156, 34)}});
    temp_->setHandles({temperaturePos(0.0)}, 0);
    temp_->setToolTip(tr("Colour temperature: left for cooler (blue), right for warmer (orange). Double-click to reset."));

    caption(tr("Light"));
    l->addWidget(light_, 3);
    l->addSpacing(8);
    caption(tr("Saturation"));
    l->addWidget(sat_, 2);
    l->addSpacing(8);
    caption(tr("Temperature"));
    l->addWidget(temp_, 2);
    l->addSpacing(8);
    hint_ = new QLabel(tr("Select a clip in the timeline"));
    l->addWidget(hint_);
    resetAll_ = new QPushButton(tr("Reset All"));
    resetAll_->setObjectName("colorResetAll");
    resetAll_->setToolTip(tr("Remove the colour adjustments from the selected clips"));
    l->addWidget(resetAll_);
    connect(resetAll_, &QPushButton::clicked, this, &ColorBar::resetAll);

    connectSlider(light_, tr("Adjust Brightness and Contrast"), [this] {
        double e = 0, c = 0;
        lightValues(light_->handles(), &e, &c);
        return std::vector<std::pair<std::string, double>>{{"exposure", e}, {"contrast", c}};
    }, {{"exposure", 0.0}, {"contrast", 0.0}});
    connectSlider(sat_, tr("Adjust Saturation"), [this] {
        double s = sat_->handles()[0] * 2.0;
        if (std::abs(s - 1.0) < 0.02) s = 1.0;
        return std::vector<std::pair<std::string, double>>{{"saturation", s}};
    }, {{"saturation", 1.0}});
    connectSlider(temp_, tr("Adjust Temperature"), [this] {
        double t = temp_->handles()[0] * 2.0 - 1.0;
        if (std::abs(t) < 0.02) t = 0;
        return std::vector<std::pair<std::string, double>>{{"temperature", t}};
    }, {{"temperature", 0.0}});
    refresh();
}

void ColorBar::connectSlider(AdjustSlider* s, const QString& label, std::function<std::vector<std::pair<std::string, double>>()> values,
                             std::vector<std::pair<std::string, double>> defaults) {
    connect(s, &AdjustSlider::dragStarted, this, [this] {
        if (!doc_->inGesture() && !targets().empty()) doc_->beginGesture();
    });
    connect(s, &AdjustSlider::moved, this, [this, label, values] {
        if (!updating_) apply(label, values(), true);
    });
    connect(s, &AdjustSlider::dragFinished, this, [this, label] {
        if (doc_->inGesture()) doc_->commitGesture(label);
        refresh();
    });
    connect(s, &AdjustSlider::resetRequested, this, [this, label, defaults] {
        apply(label, defaults, false);
        refresh();
    });
}

std::vector<ObjectId> ColorBar::targets() const {
    std::vector<ObjectId> ids;
    const auto& sel = doc_->selection();
    if (sel.empty()) return ids;
    for (const PlacedClip& pc : layoutSequence(doc_->sequence())) {
        const Clip& c = *pc.clip;
        if (!sel.count(c.id) || c.kind == ClipKind::Gap || c.kind == ClipKind::Storyline) continue;
        if (c.kind == ClipKind::Media) {
            const Asset* a = doc_->project().findAsset(c.assetId);
            if (!a || !a->info.hasVideo) continue;
        }
        ids.push_back(c.id);
    }
    return ids;
}

void ColorBar::apply(const QString& label, const std::vector<std::pair<std::string, double>>& values, bool preview) {
    const std::vector<ObjectId> ids = targets();
    if (ids.empty()) return;
    auto op = [&](Timeline& tl) -> EditResult {
        for (ObjectId id : ids) {
            auto pc = tl.find(id);
            if (!pc) return EditResult::fail("Clip not found");
            std::vector<Effect> fx = pc->clip->effects;
            auto it = std::find_if(fx.begin(), fx.end(), [](const Effect& e) { return e.type == "color"; });
            if (it == fx.end()) it = fx.insert(fx.begin(), makeEffect("color"));  // first, like iMovie's correction
            for (const auto& [name, v] : values) it->params[name].value = v;
            if (EditResult r = tl.setEffects(id, std::move(fx)); !r) return r;
        }
        return {};
    };
    const EditResult r = preview && doc_->inGesture() ? doc_->previewGesture(op) : doc_->edit(label, op);
    if (!r) emit statusMessage(i18n::errorText(r.error));
}

void ColorBar::resetAll() {
    const std::vector<ObjectId> ids = targets();
    if (ids.empty()) return;
    const EditResult r = doc_->edit(tr("Reset Color"), [&](Timeline& tl) -> EditResult {
        for (ObjectId id : ids) {
            auto pc = tl.find(id);
            if (!pc) return EditResult::fail("Clip not found");
            std::vector<Effect> fx = pc->clip->effects;
            std::erase_if(fx, [](const Effect& e) { return e.type == "color"; });
            if (EditResult er = tl.setEffects(id, std::move(fx)); !er) return er;
        }
        return {};
    });
    if (!r) emit statusMessage(i18n::errorText(r.error));
    refresh();
}

void ColorBar::refresh() {
    if (light_->dragging() || sat_->dragging() || temp_->dragging()) return;  // the drag owns the handles
    const std::vector<ObjectId> ids = targets();
    const bool on = !ids.empty();
    // Values of the first target's Color Adjust effect (defaults without one). Parameters
    // animated with keyframes are edited in the Inspector, so their slider is disabled.
    double ev = 0, con = 0, sat = 1, temp = 0;
    bool keyedLight = false, keyedSat = false, keyedTemp = false;
    if (on) {
        for (const PlacedClip& pc : layoutSequence(doc_->sequence())) {
            if (pc.clip->id != ids.front()) continue;
            for (const Effect& e : pc.clip->effects) {
                if (e.type != "color") continue;
                auto read = [&](const char* name, double& v, bool& keyed) {
                    if (auto it = e.params.find(name); it != e.params.end()) {
                        v = it->second.value;
                        keyed = keyed || !it->second.keys.empty();
                    }
                };
                read("exposure", ev, keyedLight);
                read("contrast", con, keyedLight);
                read("saturation", sat, keyedSat);
                read("temperature", temp, keyedTemp);
                break;
            }
            break;
        }
    }
    updating_ = true;
    light_->setHandles(lightHandles(ev, con), 1);
    sat_->setHandles({saturationPos(sat)}, 0);
    temp_->setHandles({temperaturePos(temp)}, 0);
    updating_ = false;
    light_->setEnabled(on && !keyedLight);
    sat_->setEnabled(on && !keyedSat);
    temp_->setEnabled(on && !keyedTemp);
    resetAll_->setEnabled(on);
    hint_->setVisible(!on);
    const QString keyed = tr("Animated with keyframes: edit it in the Inspector");
    if (keyedLight) light_->setToolTip(keyed);
    if (keyedSat) sat_->setToolTip(keyed);
    if (keyedTemp) temp_->setToolTip(keyed);
}

}  // namespace vela
