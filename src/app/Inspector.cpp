#include "Inspector.h"

#include "EffectsBrowser.h"

#include "vela/media/Effects.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontComboBox>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>

namespace vela {

namespace {

constexpr int kSliderSteps = 1000;
const QString kKeyOn = QStringLiteral("◆");   // ◆ keyframe at the playhead
const QString kKeyOff = QStringLiteral("◇");  // ◇ no keyframe at the playhead

struct SpeedChoice {
    const char* label;
    Rational speed;
};
const SpeedChoice kSpeeds[] = {
    {QT_TRANSLATE_NOOP("Inspector", "Normal (100%)"), {1, 1}},
    {QT_TRANSLATE_NOOP("Inspector", "Slow 50%"), {1, 2}},
    {QT_TRANSLATE_NOOP("Inspector", "Slow 25%"), {1, 4}},
    {QT_TRANSLATE_NOOP("Inspector", "Fast 200%"), {2, 1}},
    {QT_TRANSLATE_NOOP("Inspector", "Fast 400%"), {4, 1}},
    {QT_TRANSLATE_NOOP("Inspector", "Reverse"), {-1, 1}},
    {QT_TRANSLATE_NOOP("Inspector", "Freeze Frame"), {0, 1}},
};

QDoubleSpinBox* spin(double lo, double hi, double step, int decimals, const QString& suffix) {
    auto* s = new QDoubleSpinBox;
    s->setRange(lo, hi);
    s->setSingleStep(step);
    s->setDecimals(decimals);
    s->setSuffix(suffix);
    s->setKeyboardTracking(false);  // commit on Enter / focus out / arrows, not per keystroke
    return s;
}

QToolButton* keyButton(const QString& name) {
    auto* b = new QToolButton;
    b->setObjectName(name);
    b->setText(kKeyOff);
    b->setAutoRaise(true);
    b->setFixedWidth(26);
    b->setToolTip(QObject::tr("Add or remove a keyframe at the playhead"));
    return b;
}

QWidget* hbox(std::initializer_list<QWidget*> ws, int stretchIndex = 0) {
    auto* w = new QWidget;
    auto* l = new QHBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(4);
    int i = 0;
    for (QWidget* x : ws) l->addWidget(x, i++ == stretchIndex ? 1 : 0);
    return w;
}

int findKey(const std::vector<Keyframe>& keys, Ticks t, Ticks tol) {
    for (size_t i = 0; i < keys.size(); ++i)
        if (std::llabs(keys[i].t - t) < tol) return int(i);
    return -1;
}

void setKey(std::vector<Keyframe>& keys, Ticks t, double v, Ticks tol) {
    if (int i = findKey(keys, t, tol); i >= 0) {
        keys[size_t(i)].v = v;
        return;
    }
    Keyframe k;
    k.t = t;
    k.v = v;
    auto it = std::lower_bound(keys.begin(), keys.end(), t, [](const Keyframe& a, Ticks x) { return a.t < x; });
    keys.insert(it, k);
}

void setButtonColor(QPushButton* b, uint32_t argbValue) {
    QColor c = QColor::fromRgba(argbValue);
    b->setStyleSheet(QString("QPushButton { background: rgba(%1,%2,%3,%4); border: 1px solid #60606a; min-width: 48px; min-height: 18px; }")
                         .arg(c.red())
                         .arg(c.green())
                         .arg(c.blue())
                         .arg(c.alpha()));
    b->setToolTip(c.name(QColor::HexArgb));
}

}  // namespace

Inspector::Inspector(Document* doc, QWidget* parent) : QWidget(parent), doc_(doc) {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea;
    scroll->setObjectName("inspectorScroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    outer->addWidget(scroll);
    auto* content = new QWidget;
    scroll->setWidget(content);
    auto* lay = new QVBoxLayout(content);
    lay->setContentsMargins(10, 10, 10, 10);

    title_ = new QLabel;
    QFont tf = title_->font();
    tf.setBold(true);
    tf.setPointSizeF(tf.pointSizeF() * 1.15);
    title_->setFont(tf);
    title_->setWordWrap(true);
    details_ = new QLabel;
    details_->setWordWrap(true);
    details_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    details_->setStyleSheet("color: #a0a0a8;");
    // Long names/paths must wrap instead of widening the panel.
    title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    details_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    enabled_ = new QCheckBox(tr("Enabled"));
    lay->addWidget(title_);
    lay->addWidget(details_);
    lay->addWidget(enabled_);

    // ---- Video ----
    videoBox_ = new QGroupBox(tr("Video"));
    auto* vf = new QFormLayout(videoBox_);
    videoRows_ = {
        {prop::kOpacity, &ClipSettings::opacity, 100.0, tr("Change Opacity")},
        {prop::kScale, &ClipSettings::scale, 100.0, tr("Change Scale")},
        {prop::kPositionX, &ClipSettings::positionX, 100.0, tr("Change Position")},
        {prop::kPositionY, &ClipSettings::positionY, 100.0, tr("Change Position")},
        {prop::kRotation, &ClipSettings::rotationDeg, 1.0, tr("Change Rotation")},
    };
    vf->addRow(tr("Opacity"), makePropRow(videoRows_[0], 0, 100, 5, 0, " %"));
    vf->addRow(tr("Scale"), makePropRow(videoRows_[1], 1, 1600, 5, 0, " %"));
    vf->addRow(tr("Position X"), makePropRow(videoRows_[2], -200, 200, 1, 1, " %"));
    vf->addRow(tr("Position Y"), makePropRow(videoRows_[3], -200, 200, 1, 1, " %"));
    vf->addRow(tr("Rotation"), makePropRow(videoRows_[4], -3600, 3600, 1, 1, QStringLiteral(" °")));
    lay->addWidget(videoBox_);

    // ---- Audio ----
    audioBox_ = new QGroupBox(tr("Audio"));
    auto* af = new QFormLayout(audioBox_);
    volumeRow_ = {prop::kVolumeDb, &ClipSettings::volumeDb, 1.0, tr("Change Volume")};
    af->addRow(tr("Volume"), makePropRow(volumeRow_, -96, 24, 1, 1, " dB"));
    fadeIn_ = spin(0, 3600, 0.1, 2, " s");
    fadeIn_->setObjectName("fadeIn");
    fadeOut_ = spin(0, 3600, 0.1, 2, " s");
    fadeOut_->setObjectName("fadeOut");
    af->addRow(tr("Fade in"), fadeIn_);
    af->addRow(tr("Fade out"), fadeOut_);
    lay->addWidget(audioBox_);

    // ---- Speed ----
    speedBox_ = new QGroupBox(tr("Speed"));
    auto* sf = new QFormLayout(speedBox_);
    speed_ = new QComboBox;
    speed_->setObjectName("speed");
    for (const auto& s : kSpeeds) speed_->addItem(tr(s.label));
    sf->addRow(tr("Retime"), speed_);
    lay->addWidget(speedBox_);

    // ---- Transition (edit after this clip) ----
    transBox_ = new QGroupBox(tr("Transition (after this clip)"));
    auto* trf = new QFormLayout(transBox_);
    transType_ = new QComboBox;
    transType_->setObjectName("transitionType");
    for (const auto& [type, name] : transitionTypes()) transType_->addItem(name, QString::fromStdString(type));
    transDur_ = spin(0.03, 10, 0.1, 2, " s");
    transDur_->setObjectName("transitionDuration");
    transTypeRow_ = transType_;
    transDurRow_ = transDur_;
    trf->addRow(tr("Type"), transType_);
    trf->addRow(tr("Duration"), transDur_);
    addTrans_ = new QPushButton(tr("Add Transition"));
    addTrans_->setObjectName("addTransition");
    removeTrans_ = new QPushButton(tr("Remove Transition"));
    removeTrans_->setObjectName("removeTransition");
    trf->addRow(hbox({addTrans_, removeTrans_}, 99));
    lay->addWidget(transBox_);

    // ---- Title ----
    titleBox_ = new QGroupBox(tr("Title"));
    auto* tff = new QFormLayout(titleBox_);
    titleText_ = new QPlainTextEdit;
    titleText_->setObjectName("titleText");
    titleText_->setFixedHeight(70);
    titleText_->setToolTip(tr("Ctrl+Enter or leaving the field applies the text"));
    titleText_->installEventFilter(this);
    titleFont_ = new QFontComboBox;
    titleFont_->setObjectName("titleFont");
    titleFont_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    titleFont_->setMinimumContentsLength(8);
    titleSize_ = spin(1, 50, 0.5, 1, " %");
    titleSize_->setObjectName("titleSize");
    titleSize_->setToolTip(tr("Font size relative to the frame height"));
    titleColor_ = new QPushButton;
    titleColor_->setObjectName("titleColor");
    titleOutline_ = spin(0, 30, 1, 0, " %");
    titleOutline_->setObjectName("titleOutline");
    titleOutlineColor_ = new QPushButton;
    titleOutlineColor_->setObjectName("titleOutlineColor");
    titleShadow_ = new QCheckBox(tr("Shadow"));
    titleShadow_->setObjectName("titleShadow");
    titleBold_ = new QCheckBox(tr("Bold"));
    titleBold_->setObjectName("titleBold");
    titleAlign_ = new QComboBox;
    titleAlign_->setObjectName("titleAlign");
    titleAlign_->addItems({tr("Left"), tr("Center"), tr("Right")});
    titleX_ = spin(-100, 100, 1, 1, " %");
    titleX_->setObjectName("titleX");
    titleY_ = spin(-100, 100, 1, 1, " %");
    titleY_->setObjectName("titleY");
    tff->addRow(tr("Text"), titleText_);
    tff->addRow(tr("Font"), titleFont_);
    tff->addRow(tr("Size"), titleSize_);
    tff->addRow(tr("Color"), hbox({titleColor_, new QWidget}, 1));
    tff->addRow(tr("Outline"), hbox({titleOutline_, titleOutlineColor_}));
    tff->addRow(QString(), hbox({titleBold_, titleShadow_}, 99));
    tff->addRow(tr("Alignment"), titleAlign_);
    tff->addRow(tr("Position X"), titleX_);
    tff->addRow(tr("Position Y"), titleY_);
    lay->addWidget(titleBox_);

    // ---- Effects ----
    effectsBox_ = new QGroupBox(tr("Effects"));
    effectsLay_ = new QVBoxLayout(effectsBox_);
    effectsEmpty_ = new QLabel(tr("No effects. Add one from the Effects browser."));
    effectsEmpty_->setStyleSheet("color: #8a8a92;");
    effectsEmpty_->setWordWrap(true);
    effectsLay_->addWidget(effectsEmpty_);
    lay->addWidget(effectsBox_);
    lay->addStretch(1);
    for (QGroupBox* b : {videoBox_, audioBox_, speedBox_, transBox_, titleBox_})
        if (auto* f = qobject_cast<QFormLayout*>(b->layout())) f->setRowWrapPolicy(QFormLayout::WrapLongRows);

    // ---- Connections ----
    connect(enabled_, &QCheckBox::toggled, this,
            [this](bool on) { apply(on ? tr("Enable Clip") : tr("Disable Clip"), [on](ClipSettings& s) { s.enabled = on; }); });
    auto wireProp = [this](PropRow& row) {
        PropRow* r = &row;  // rows live in members that are never resized after construction
        connect(r->spin, &QDoubleSpinBox::valueChanged, this, [this, r](double v) {
            if (!updating_) setProp(*r, v);
        });
        connect(r->key, &QToolButton::clicked, this, [this, r] { toggleKey(*r); });
    };
    for (auto& r : videoRows_) wireProp(r);
    wireProp(volumeRow_);
    auto wireFade = [this](QDoubleSpinBox* sp, bool in) {
        connect(sp, &QDoubleSpinBox::valueChanged, this, [this, in](double v) {
            if (updating_) return;
            auto pc = placed();
            if (!pc) return;
            const FrameRate rate = doc_->sequence().format.frameRate;
            const Ticks d = std::clamp<Ticks>(rate.roundToFrame(secondsToTicks(v)), 0, pc->clip->duration);
            apply(in ? tr("Change Fade In") : tr("Change Fade Out"), [d, in](ClipSettings& s) { (in ? s.fadeIn : s.fadeOut) = d; });
        });
    };
    wireFade(fadeIn_, true);
    wireFade(fadeOut_, false);
    connect(speed_, &QComboBox::activated, this, &Inspector::setSpeed);

    connect(addTrans_, &QPushButton::clicked, this, [this] { setTransitionFromUi(true); });
    connect(removeTrans_, &QPushButton::clicked, this, [this] {
        ObjectId id = current();
        auto pc = placed();
        if (!pc) return;
        EditResult r = applyTransition(*doc_, id, 0, pc->clip->transitionType);
        if (!r) emit statusMessage(QString::fromStdString(r.error));
    });
    connect(transType_, &QComboBox::activated, this, [this] { setTransitionFromUi(false); });
    connect(transDur_, &QDoubleSpinBox::valueChanged, this, [this] {
        if (!updating_) setTransitionFromUi(false);
    });

    connect(titleText_, &QPlainTextEdit::textChanged, this, [this] {
        if (!updating_) titleDirty_ = true;
    });
    connect(titleFont_, &QFontComboBox::currentFontChanged, this, [this](const QFont& f) {
        if (updating_) return;
        std::string family = f.family().toStdString();
        editTitle(tr("Change Title Font"), [family](TitleSettings& t) { t.font = family; });
    });
    connect(titleSize_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_) editTitle(tr("Change Title Size"), [v](TitleSettings& t) { t.size = v / 100.0; });
    });
    connect(titleColor_, &QPushButton::clicked, this, [this] { pickColor(false); });
    connect(titleOutlineColor_, &QPushButton::clicked, this, [this] { pickColor(true); });
    connect(titleOutline_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_) editTitle(tr("Change Title Outline"), [v](TitleSettings& t) { t.outline = v / 100.0; });
    });
    connect(titleShadow_, &QCheckBox::toggled, this, [this](bool on) {
        if (!updating_) editTitle(tr("Change Title Shadow"), [on](TitleSettings& t) { t.shadow = on; });
    });
    connect(titleBold_, &QCheckBox::toggled, this, [this](bool on) {
        if (!updating_) editTitle(tr("Change Title Weight"), [on](TitleSettings& t) { t.bold = on; });
    });
    connect(titleAlign_, &QComboBox::activated, this, [this](int i) {
        editTitle(tr("Change Title Alignment"), [i](TitleSettings& t) { t.align = i; });
    });
    connect(titleX_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_) editTitle(tr("Move Title"), [v](TitleSettings& t) { t.x = v / 100.0; });
    });
    connect(titleY_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (!updating_) editTitle(tr("Move Title"), [v](TitleSettings& t) { t.y = v / 100.0; });
    });

    connect(doc_, &Document::selectionChanged, this, &Inspector::refresh);
    connect(doc_, &Document::changed, this, &Inspector::refresh);
    refresh();
}

QWidget* Inspector::makePropRow(PropRow& row, double lo, double hi, double step, int decimals, const QString& suffix) {
    row.spin = spin(lo, hi, step, decimals, suffix);
    row.spin->setObjectName(QString::fromLatin1(row.prop));
    row.key = keyButton(QStringLiteral("key-") + QString::fromLatin1(row.prop));
    return hbox({row.spin, row.key});
}

// ---------------------------------------------------------------------------------

ObjectId Inspector::current() const {
    const auto& sel = doc_->selection();
    return sel.size() == 1 ? *sel.begin() : 0;
}

std::optional<PlacedClip> Inspector::placed() const {
    ObjectId id = current();
    if (!id) return std::nullopt;
    for (const auto& pc : layoutSequence(doc_->sequence()))
        if (pc.clip->id == id) return pc;
    return std::nullopt;
}

Ticks Inspector::localTime(const PlacedClip& pc) const {
    const Clip& c = *pc.clip;
    const Ticks last = std::max(c.start, c.end() - doc_->sequence().format.frameRate.frameDuration());
    return std::clamp(c.start + (playhead_ - pc.range.start), c.start, last);
}

bool Inspector::playheadInside(const PlacedClip& pc) const { return pc.range.contains(playhead_); }

Ticks Inspector::keyTolerance() const { return std::max<Ticks>(1, doc_->sequence().format.frameRate.frameDuration() / 2); }

void Inspector::setPlayhead(Ticks t) {
    if (t == playhead_) return;
    playhead_ = t;
    refreshValues(true);
}

// ---------------------------------------------------------------------------------
// Edits
// ---------------------------------------------------------------------------------

void Inspector::apply(const QString& label, const std::function<void(ClipSettings&)>& change) {
    if (updating_) return;
    ObjectId id = current();
    if (!id) return;
    EditResult r = doc_->edit(label, [&](Timeline& tl) -> EditResult {
        auto pc = tl.find(id);
        if (!pc) return EditResult::fail("Clip not found");
        ClipSettings s = pc->clip->settings;
        change(s);
        return tl.setClipSettings(id, s);
    });
    if (!r) emit statusMessage(QString::fromStdString(r.error));
}

void Inspector::setProp(const PropRow& row, double uiValue) {
    auto pc = placed();
    if (!pc) return;
    const double v = uiValue / row.toUi;
    const Ticks t = localTime(*pc), tol = keyTolerance();
    const auto existing = pc->clip->settings.keyframes.find(row.prop);
    if (existing != pc->clip->settings.keyframes.end() && !existing->second.empty() && !playheadInside(*pc)) {
        // Animated value with the playhead outside the clip: there is no frame to key.
        emit statusMessage(tr("Move the playhead over the clip to change an animated value"));
        refreshValues(true);
        return;
    }
    apply(row.label, [&](ClipSettings& s) {
        auto it = s.keyframes.find(row.prop);
        if (it != s.keyframes.end() && !it->second.empty()) setKey(it->second, t, v, tol);
        else s.*row.field = v;
    });
}

void Inspector::toggleKey(const PropRow& row) {
    auto pc = placed();
    if (!pc) return;
    if (!playheadInside(*pc)) {
        emit statusMessage(tr("Move the playhead over the clip to set keyframes"));
        return;
    }
    const Ticks t = localTime(*pc), tol = keyTolerance();
    bool removing = false;
    if (auto it = pc->clip->settings.keyframes.find(row.prop); it != pc->clip->settings.keyframes.end())
        removing = findKey(it->second, t, tol) >= 0;
    apply(removing ? tr("Remove Keyframe") : tr("Add Keyframe"), [&](ClipSettings& s) {
        auto& keys = s.keyframes[row.prop];
        if (int i = findKey(keys, t, tol); i >= 0) {
            keys.erase(keys.begin() + i);
            if (keys.empty()) s.keyframes.erase(row.prop);
        } else {
            setKey(keys, t, s.animated(row.prop, s.*row.field, t), tol);
        }
    });
}

void Inspector::editEffects(const QString& label, const std::function<void(std::vector<Effect>&)>& change, bool preview) {
    ObjectId id = current();
    if (!id) return;
    auto op = [&](Timeline& tl) -> EditResult {
        auto pc = tl.find(id);
        if (!pc) return EditResult::fail("Clip not found");
        std::vector<Effect> fx = pc->clip->effects;
        change(fx);
        return tl.setEffects(id, std::move(fx));
    };
    EditResult r = preview && doc_->inGesture() ? doc_->previewGesture(op) : doc_->edit(label, op);
    if (!r) emit statusMessage(QString::fromStdString(r.error));
}

void Inspector::setParam(const ParamRow& row, double v, bool preview) {
    auto pc = placed();
    if (!pc) return;
    const Ticks t = localTime(*pc), tol = keyTolerance();
    const size_t idx = row.effect;
    const std::string name = row.name;
    editEffects(tr("Change Effect Parameter"), [&](std::vector<Effect>& fx) {
        if (idx >= fx.size()) return;
        EffectParam& p = fx[idx].params[name];
        if (!p.keys.empty()) setKey(p.keys, t, v, tol);
        else p.value = v;
    }, preview);
}

void Inspector::toggleParamKey(const ParamRow& row) {
    auto pc = placed();
    if (!pc) return;
    if (!playheadInside(*pc)) {
        emit statusMessage(tr("Move the playhead over the clip to set keyframes"));
        return;
    }
    const Ticks t = localTime(*pc), tol = keyTolerance();
    const size_t idx = row.effect;
    const std::string name = row.name;
    const EffectSpec* spec = idx < pc->clip->effects.size() ? findEffect(pc->clip->effects[idx].type) : nullptr;
    double def = 0;
    if (spec)
        for (const auto& ps : spec->params)
            if (ps.name == name) def = ps.def;
    editEffects(tr("Keyframe Effect Parameter"), [&](std::vector<Effect>& fx) {
        if (idx >= fx.size()) return;
        auto it = fx[idx].params.find(name);
        if (it == fx[idx].params.end()) it = fx[idx].params.emplace(name, EffectParam{def, {}}).first;
        EffectParam& p = it->second;
        if (int i = findKey(p.keys, t, tol); i >= 0) p.keys.erase(p.keys.begin() + i);
        else setKey(p.keys, t, p.at(t), tol);
    });
}

void Inspector::chooseLut(size_t effect) {
    QSettings settings;
    QString f = QFileDialog::getOpenFileName(this, tr("Choose LUT"), settings.value("lutDir").toString(),
                                             tr("Cube LUT (*.cube);;All files (*)"));
    if (f.isEmpty()) return;
    settings.setValue("lutDir", QFileInfo(f).absolutePath());
    const std::string path = f.toUtf8().toStdString();
    Lut3D lut;
    std::string err;
    if (!loadCubeLut(path, lut, &err)) {
        emit statusMessage(tr("Cannot use LUT: %1").arg(QString::fromStdString(err)));
        return;
    }
    editEffects(tr("Choose LUT"), [&](std::vector<Effect>& fx) {
        if (effect < fx.size()) fx[effect].data = path;
    });
}

void Inspector::editTitle(const QString& label, const std::function<void(TitleSettings&)>& change) {
    if (updating_) return;
    ObjectId id = current();
    if (!id) return;
    EditResult r = doc_->edit(label, [&](Timeline& tl) -> EditResult {
        auto pc = tl.find(id);
        if (!pc || !pc->clip->isTitle()) return EditResult::fail("Not a title");
        TitleSettings t = pc->clip->title;
        change(t);
        return tl.setTitle(id, t);
    });
    if (!r) emit statusMessage(QString::fromStdString(r.error));
}

void Inspector::commitTitleText() {
    if (!titleDirty_ || !titleClip_) return;
    titleDirty_ = false;
    const ObjectId id = titleClip_;
    const std::string text = titleText_->toPlainText().toUtf8().toStdString();
    EditResult r = doc_->edit(tr("Edit Title Text"), [&](Timeline& tl) -> EditResult {
        auto pc = tl.find(id);
        if (!pc || !pc->clip->isTitle()) return EditResult::fail("Not a title");
        TitleSettings t = pc->clip->title;
        t.text = text;
        return tl.setTitle(id, t);
    });
    if (!r) emit statusMessage(QString::fromStdString(r.error));
}

void Inspector::pickColor(bool outline) {
    auto pc = placed();
    if (!pc || !pc->clip->isTitle()) return;
    const uint32_t cur = outline ? pc->clip->title.outlineColor : pc->clip->title.color;
    QColor c = QColorDialog::getColor(QColor::fromRgba(cur), this, outline ? tr("Outline Color") : tr("Text Color"),
                                      QColorDialog::ShowAlphaChannel);
    if (!c.isValid()) return;
    const uint32_t v = c.rgba();
    editTitle(outline ? tr("Change Outline Color") : tr("Change Title Color"),
              [v, outline](TitleSettings& t) { (outline ? t.outlineColor : t.color) = v; });
}

void Inspector::setSpeed(int index) {
    if (updating_ || index < 0 || index >= int(std::size(kSpeeds))) return;
    ObjectId id = current();
    if (!id) return;
    const Rational s = kSpeeds[index].speed;
    EditResult r = doc_->edit(tr("Retime"), [&](Timeline& tl) { return tl.setSpeed(id, s); });
    if (!r) {
        emit statusMessage(QString::fromStdString(r.error));
        refreshValues(false);  // show the unchanged speed again
    }
}

void Inspector::setTransitionFromUi(bool add) {
    ObjectId id = current();
    auto pc = placed();
    if (!pc) return;
    const std::string type = add ? std::string("cross-dissolve") : transType_->currentData().toString().toStdString();
    const Ticks d = add ? kTicksPerSecond : secondsToTicks(transDur_->value());
    QString note;
    EditResult r = applyTransition(*doc_, id, d, type, &note);
    if (!r) {
        emit statusMessage(QString::fromStdString(r.error));
        refreshValues(false);
    } else if (!note.isEmpty()) {
        emit statusMessage(note);
    }
}

bool Inspector::eventFilter(QObject* obj, QEvent* ev) {
    if (obj == titleText_) {
        if (ev->type() == QEvent::FocusOut) {
            commitTitleText();
        } else if (ev->type() == QEvent::KeyPress) {
            auto* ke = static_cast<QKeyEvent*>(ev);
            if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) && (ke->modifiers() & Qt::ControlModifier)) {
                commitTitleText();
                return true;
            }
        }
    }
    return QWidget::eventFilter(obj, ev);
}

// ---------------------------------------------------------------------------------
// Display
// ---------------------------------------------------------------------------------

void Inspector::refresh() {
    // Text typed into a title that is no longer shown is applied before switching.
    if (titleDirty_ && titleClip_ && titleClip_ != current()) commitTitleText();
    updating_ = true;
    auto pc = placed();
    const bool show = pc && !pc->clip->isGap() && !pc->clip->isStoryline();
    enabled_->setVisible(show);
    for (QGroupBox* b : {videoBox_, audioBox_, speedBox_, transBox_, titleBox_, effectsBox_}) b->setVisible(false);
    if (!show) {
        title_->setText(doc_->selection().size() > 1 ? tr("%1 clips selected").arg(doc_->selection().size())
                                                     : tr("No clip selected"));
        details_->setText(tr("Select a clip in the timeline to see and adjust its properties."));
        titleClip_ = 0;
        titleDirty_ = false;
        updating_ = false;
        return;
    }
    const Clip& c = *pc->clip;
    const Asset* a = doc_->project().findAsset(c.assetId);
    const FrameRate rate = doc_->sequence().format.frameRate;
    title_->setText(QString::fromStdString(c.name));
    QStringList lines;
    lines << tr("Start: %1").arg(QString::fromStdString(formatTimecode(pc->range.start, rate)))
          << tr("Duration: %1").arg(QString::fromStdString(formatTimecode(c.duration, rate)));
    if (!c.isTitle()) lines << tr("Source in: %1").arg(QString::fromStdString(formatTimecode(c.start, rate)));
    lines << (pc->depth == 0 ? tr("Primary storyline") : tr("Connected clip, lane %1").arg(pc->lane));
    if (a) {
        QString path = QString::fromStdString(a->path);
        path.replace(QChar('/'), QStringLiteral("/\u200B")).replace(QChar('\\'), QStringLiteral("\\\u200B"));  // wrap points
        lines << path;
        if (a->info.hasVideo)
            lines << QString("%1×%2 %3 · %4 fps").arg(a->info.width).arg(a->info.height)
                         .arg(QString::fromStdString(a->info.videoCodec), QString::fromStdString(a->info.frameRate.toString()));
        if (a->info.hasAudio)
            lines << QString("%1 Hz · %2 ch · %3").arg(a->info.sampleRate).arg(a->info.channels).arg(QString::fromStdString(a->info.audioCodec));
    }
    details_->setText(lines.join("\n"));

    const bool video = c.isTitle() || (a && a->info.hasVideo);
    const bool audio = c.kind == ClipKind::Media && a && a->info.hasAudio;
    videoBox_->setVisible(video);
    audioBox_->setVisible(audio);
    speedBox_->setVisible(c.kind == ClipKind::Media);
    titleBox_->setVisible(c.isTitle());
    effectsBox_->setVisible(video);
    // Transitions render on primary-storyline edit points.
    bool hasNext = false;
    if (pc->depth == 0) {
        const auto& prim = doc_->sequence().primary;
        for (size_t i = 0; i + 1 < prim.size(); ++i)
            if (prim[i].id == c.id) hasNext = true;
    }
    transBox_->setVisible(hasNext);
    if (c.id != titleClip_) {
        titleDirty_ = false;
        titleClip_ = c.isTitle() ? c.id : 0;
    }
    if (video) rebuildEffects(c);
    updating_ = false;
    refreshValues(false);
    // Never let the splitter squeeze the panel below its content (no horizontal scrolling).
    if (auto* sc = findChild<QScrollArea*>("inspectorScroll"); sc && sc->widget())
        sc->setMinimumWidth(sc->widget()->minimumSizeHint().width() + sc->verticalScrollBar()->sizeHint().width() + 4);
}

void Inspector::refreshValues(bool fromPlayhead) {
    auto pc = placed();
    if (!pc || pc->clip->isGap() || pc->clip->isStoryline()) return;
    const bool wasUpdating = updating_;
    updating_ = true;
    const Clip& c = *pc->clip;
    const ClipSettings& s = c.settings;
    const Ticks t = localTime(*pc), tol = keyTolerance();
    const bool inside = playheadInside(*pc);
    auto showKey = [&](QToolButton* b, const std::vector<Keyframe>* keys) {
        const bool has = keys && !keys->empty();
        const bool at = has && findKey(*keys, t, tol) >= 0;
        b->setText(at ? kKeyOn : kKeyOff);
        b->setEnabled(inside);
        b->setStyleSheet(has ? "QToolButton { color: #fad65a; }" : QString());
        b->setToolTip(!inside ? tr("Move the playhead over the clip to set keyframes")
                      : at    ? tr("Remove the keyframe at the playhead")
                              : tr("Add a keyframe at the playhead"));
    };
    auto setSpin = [&](QDoubleSpinBox* sp, double v) {
        if (fromPlayhead && sp->hasFocus()) return;  // don't fight the user's typing
        sp->setValue(v);
    };
    auto showProp = [&](const PropRow& r) {
        auto it = s.keyframes.find(r.prop);
        setSpin(r.spin, s.animated(r.prop, s.*r.field, t) * r.toUi);
        showKey(r.key, it == s.keyframes.end() ? nullptr : &it->second);
    };
    for (const auto& r : videoRows_) showProp(r);
    showProp(volumeRow_);

    for (const auto& row : paramRows_) {
        if (row.effect >= c.effects.size()) continue;
        const Effect& e = c.effects[row.effect];
        auto it = e.params.find(row.name);
        double def = row.min;
        if (const EffectSpec* spec = findEffect(e.type))
            for (const auto& ps : spec->params)
                if (ps.name == row.name) def = ps.def;
        const double v = it == e.params.end() ? def : it->second.at(t);
        if (!row.slider->isSliderDown()) {
            const double span = row.max - row.min;
            row.slider->setValue(span > 0 ? int(std::lround(std::clamp((v - row.min) / span, 0.0, 1.0) * kSliderSteps)) : 0);
        }
        setSpin(row.spin, v);
        showKey(row.key, it == e.params.end() ? nullptr : &it->second.keys);
    }

    if (!fromPlayhead) {
        enabled_->setChecked(s.enabled);
        const double durS = ticksToSeconds(c.duration);
        fadeIn_->setMaximum(durS);
        fadeOut_->setMaximum(durS);
        fadeIn_->setValue(ticksToSeconds(s.fadeIn));
        fadeOut_->setValue(ticksToSeconds(s.fadeOut));

        int si = -1;
        for (int i = 0; i < int(std::size(kSpeeds)); ++i)
            if (kSpeeds[i].speed == c.speed) si = i;
        speed_->setCurrentIndex(si);
        speed_->setToolTip(c.isRetimed() && si < 0 ? tr("Custom speed %1%").arg(100.0 * c.speed.toDouble()) : QString());

        const bool hasTrans = c.transitionOut > 0;
        transType_->setVisible(hasTrans);
        transDur_->setVisible(hasTrans);
        if (auto* f = qobject_cast<QFormLayout*>(transBox_->layout())) {
            f->setRowVisible(transType_, hasTrans);
            f->setRowVisible(transDur_, hasTrans);
        }
        addTrans_->setVisible(!hasTrans);
        removeTrans_->setVisible(hasTrans);
        if (hasTrans) {
            transType_->setCurrentIndex(std::max(0, transType_->findData(QString::fromStdString(c.transitionType))));
            transDur_->setValue(ticksToSeconds(c.transitionOut));
        }

        if (c.isTitle()) {
            const TitleSettings& ts = c.title;
            const QString text = QString::fromStdString(ts.text);
            if (!titleDirty_ && titleText_->toPlainText() != text) titleText_->setPlainText(text);
            titleFont_->setCurrentFont(QFont(ts.font.empty() ? QStringLiteral("Arial") : QString::fromStdString(ts.font)));
            titleSize_->setValue(ts.size * 100.0);
            setButtonColor(titleColor_, ts.color);
            titleOutline_->setValue(ts.outline * 100.0);
            setButtonColor(titleOutlineColor_, ts.outlineColor);
            titleShadow_->setChecked(ts.shadow);
            titleBold_->setChecked(ts.bold);
            titleAlign_->setCurrentIndex(std::clamp(ts.align, 0, 2));
            titleX_->setValue(ts.x * 100.0);
            titleY_->setValue(ts.y * 100.0);
        }

        for (size_t i = 0; i < effectRows_.size() && i < c.effects.size(); ++i) {
            const Effect& e = c.effects[i];
            effectRows_[i].enabled->setChecked(e.enabled);
            if (effectRows_[i].lutLabel)
                effectRows_[i].lutLabel->setText(e.data.empty() ? tr("No .cube file chosen (no effect)")
                                                                : QFileInfo(QString::fromStdString(e.data)).fileName());
        }
    }
    updating_ = wasUpdating;
}

void Inspector::rebuildEffects(const Clip& c) {
    std::string sig = std::to_string(c.id);
    for (const auto& e : c.effects) sig += "|" + e.type;
    if (sig == effectsSignature_ && effectsList_) return;
    effectsSignature_ = sig;
    paramRows_.clear();
    effectRows_.clear();
    if (effectsList_) {
        // May contain the sender of the current signal: detach now, delete later.
        effectsList_->hide();
        effectsList_->setParent(nullptr);
        effectsList_->deleteLater();
    }
    effectsList_ = new QWidget;
    auto* vl = new QVBoxLayout(effectsList_);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(6);
    effectsEmpty_->setVisible(c.effects.empty());

    for (size_t i = 0; i < c.effects.size(); ++i) {
        const Effect& e = c.effects[i];
        const EffectSpec* spec = findEffect(e.type);
        const QString idx = QString::number(i);
        auto* frame = new QFrame;
        frame->setFrameShape(QFrame::StyledPanel);
        auto* fl = new QVBoxLayout(frame);
        fl->setContentsMargins(6, 4, 6, 6);

        EffectRow er;
        er.enabled = new QCheckBox(spec ? QString::fromStdString(spec->name) : QString::fromStdString(e.type));
        er.enabled->setObjectName("fxEnabled-" + idx);
        QFont bf = er.enabled->font();
        bf.setBold(true);
        er.enabled->setFont(bf);
        er.enabled->setToolTip(tr("Turn the effect on or off"));
        auto mk = [&](const QString& text, const QString& name, const QString& tip, bool enabled) {
            auto* b = new QToolButton;
            b->setText(text);
            b->setObjectName(name + "-" + idx);
            b->setToolTip(tip);
            b->setAutoRaise(true);
            b->setEnabled(enabled);
            return b;
        };
        QToolButton* up = mk(QStringLiteral("▲"), "fxUp", tr("Move up (applied earlier)"), i > 0);
        QToolButton* down = mk(QStringLiteral("▼"), "fxDown", tr("Move down (applied later)"), i + 1 < c.effects.size());
        QToolButton* remove = mk(QStringLiteral("✕"), "fxRemove", tr("Remove the effect"), true);
        fl->addWidget(hbox({er.enabled, up, down, remove}));
        connect(er.enabled, &QCheckBox::toggled, this, [this, i](bool on) {
            if (updating_) return;
            editEffects(on ? tr("Enable Effect") : tr("Disable Effect"), [&](std::vector<Effect>& fx) {
                if (i < fx.size()) fx[i].enabled = on;
            });
        });
        connect(up, &QToolButton::clicked, this, [this, i] {
            editEffects(tr("Reorder Effects"), [&](std::vector<Effect>& fx) {
                if (i > 0 && i < fx.size()) std::swap(fx[i], fx[i - 1]);
            });
        });
        connect(down, &QToolButton::clicked, this, [this, i] {
            editEffects(tr("Reorder Effects"), [&](std::vector<Effect>& fx) {
                if (i + 1 < fx.size()) std::swap(fx[i], fx[i + 1]);
            });
        });
        connect(remove, &QToolButton::clicked, this, [this, i] {
            editEffects(tr("Remove Effect"), [&](std::vector<Effect>& fx) {
                if (i < fx.size()) fx.erase(fx.begin() + std::ptrdiff_t(i));
            });
        });

        if (!spec) {
            auto* l = new QLabel(tr("Unknown effect type (not rendered)"));
            l->setStyleSheet("color: #c08080;");
            fl->addWidget(l);
        } else {
            if (spec->needsData) {
                auto* choose = new QPushButton(tr("Choose .cube…"));
                choose->setObjectName("fxLut-" + idx);
                er.lutLabel = new QLabel;
                er.lutLabel->setStyleSheet("color: #a0a0a8;");
                er.lutLabel->setWordWrap(true);
                fl->addWidget(hbox({choose, er.lutLabel}, 1));
                connect(choose, &QPushButton::clicked, this, [this, i] { chooseLut(i); });
            }
            auto* grid = new QGridLayout;
            grid->setContentsMargins(0, 0, 0, 0);
            grid->setHorizontalSpacing(4);
            int gr = 0;
            for (const auto& ps : spec->params) {
                ParamRow row;
                row.effect = i;
                row.name = ps.name;
                row.min = ps.min;
                row.max = ps.max;
                const QString base = idx + "-" + QString::fromStdString(ps.name);
                row.slider = new QSlider(Qt::Horizontal);
                row.slider->setObjectName("fxSlider-" + base);
                row.slider->setRange(0, kSliderSteps);
                const double span = ps.max - ps.min;
                row.spin = spin(ps.min, ps.max, span / 100.0, span <= 2.5 ? 3 : span <= 20 ? 2 : 1, QString());
                row.spin->setObjectName("fx-" + base);
                row.spin->setFixedWidth(72);
                row.key = keyButton("fxKey-" + base);
                grid->addWidget(new QLabel(QString::fromStdString(ps.label)), gr, 0);
                grid->addWidget(row.slider, gr, 1);
                grid->addWidget(row.spin, gr, 2);
                grid->addWidget(row.key, gr, 3);
                ++gr;
                const size_t ri = paramRows_.size();
                QDoubleSpinBox* sp = row.spin;
                QSlider* sl = row.slider;
                paramRows_.push_back(row);
                auto valid = [this, ri, sp] { return ri < paramRows_.size() && paramRows_[ri].spin == sp; };
                connect(sl, &QSlider::sliderPressed, this, [this, valid] {
                    if (!updating_ && valid()) doc_->beginGesture();
                });
                connect(sl, &QSlider::valueChanged, this, [this, ri, sp, sl, valid](int pos) {
                    if (updating_ || !valid()) return;
                    const ParamRow& r = paramRows_[ri];
                    const double v = r.min + (r.max - r.min) * pos / double(kSliderSteps);
                    {
                        QSignalBlocker block(sp);
                        sp->setValue(v);
                    }
                    // While dragging: live preview inside one gesture; otherwise one undo step.
                    setParam(r, v, sl->isSliderDown());
                });
                connect(sl, &QSlider::sliderReleased, this, [this] {
                    if (doc_->inGesture()) doc_->commitGesture(tr("Change Effect Parameter"));
                });
                connect(sp, &QDoubleSpinBox::valueChanged, this, [this, ri, valid](double v) {
                    if (!updating_ && valid()) setParam(paramRows_[ri], v, false);
                });
                connect(row.key, &QToolButton::clicked, this, [this, ri, valid] {
                    if (valid()) toggleParamKey(paramRows_[ri]);
                });
            }
            fl->addLayout(grid);
        }
        effectRows_.push_back(er);
        vl->addWidget(frame);
    }
    effectsLay_->addWidget(effectsList_);
}

}  // namespace vela
