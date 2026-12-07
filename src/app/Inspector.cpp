#include "Inspector.h"

#include "CurveEditor.h"
#include "EffectsBrowser.h"
#include "Language.h"
#include "StabilizeJob.h"
#include "Theme.h"

#include "vela/media/AudioEffects.h"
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
#include <QMenu>
#include <QMouseEvent>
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
// Speeds offered for one segment of a speed ramp (0 = hold).
const SpeedChoice kSegmentSpeeds[] = {
    {QT_TRANSLATE_NOOP("Inspector", "Hold (0%)"), {0, 1}},   {QT_TRANSLATE_NOOP("Inspector", "10%"), {1, 10}},
    {QT_TRANSLATE_NOOP("Inspector", "25%"), {1, 4}},         {QT_TRANSLATE_NOOP("Inspector", "50%"), {1, 2}},
    {QT_TRANSLATE_NOOP("Inspector", "75%"), {3, 4}},         {QT_TRANSLATE_NOOP("Inspector", "100%"), {1, 1}},
    {QT_TRANSLATE_NOOP("Inspector", "150%"), {3, 2}},        {QT_TRANSLATE_NOOP("Inspector", "200%"), {2, 1}},
    {QT_TRANSLATE_NOOP("Inspector", "400%"), {4, 1}},        {QT_TRANSLATE_NOOP("Inspector", "800%"), {8, 1}},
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

// A property label that adjusts its value by dragging left/right (like Final Cut Pro's
// inspector): one step per 2 pixels, Shift x10, Alt x0.1; the whole drag is one undo step.
class ScrubLabel : public QLabel {
public:
    ScrubLabel(const QString& text, QDoubleSpinBox* target, Document* doc) : QLabel(text), target_(target), doc_(doc) {
        setCursor(Qt::SizeHorCursor);
        setToolTip(Inspector::tr("Drag left or right to change the value (Shift: faster, Alt: finer)"));
    }

protected:
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() != Qt::LeftButton || !target_->isEnabled()) return;
        pressX_ = e->position().x();
        start_ = target_->value();
        dragging_ = true;
        doc_->beginEditGroup();
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        if (!dragging_) return;
        double step = target_->singleStep();
        if (e->modifiers() & Qt::ShiftModifier) step *= 10;
        if (e->modifiers() & Qt::AltModifier) step *= 0.1;
        target_->setValue(start_ + std::round((e->position().x() - pressX_) / 2.0) * step);
    }
    void mouseReleaseEvent(QMouseEvent*) override {
        if (!dragging_) return;
        dragging_ = false;
        doc_->endEditGroup(Inspector::tr("Adjust %1").arg(text()));
    }

private:
    QDoubleSpinBox* target_;
    Document* doc_;
    double pressX_ = 0, start_ = 0;
    bool dragging_ = false;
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

// Registry entry of a video or audio effect, as the Inspector needs it.
struct FxSpecView {
    QString name;
    const std::vector<EffectParamSpec>* params = nullptr;
    bool needsData = false;
};
std::optional<FxSpecView> fxSpec(bool audio, const std::string& type) {
    if (audio) {
        if (const AudioEffectSpec* s = findAudioEffect(type)) return FxSpecView{i18n::effectText(s->name), &s->params, false};
    } else if (const EffectSpec* s = findEffect(type)) {
        return FxSpecView{i18n::effectText(s->name), &s->params, s->needsData};
    }
    return std::nullopt;
}
double paramDefault(bool audio, const std::string& type, const std::string& name, double fallback) {
    if (auto sp = fxSpec(audio, type))
        for (const auto& ps : *sp->params)
            if (ps.name == name) return ps.def;
    return fallback;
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
    outer->setSpacing(0);
    outer->addWidget(theme::panelHeader(tr("Inspector")).widget);
    auto* scroll = new QScrollArea;
    scroll->setObjectName("inspectorScroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    outer->addWidget(scroll);
    auto* content = new QWidget;
    scroll->setWidget(content);
    auto* lay = new QVBoxLayout(content);
    lay->setContentsMargins(10, 8, 10, 10);

    title_ = new QLabel;
    QFont tf = title_->font();
    tf.setBold(true);
    tf.setPointSizeF(tf.pointSizeF() * 1.08);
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
    // Value rows: the label scrubs the value (ScrubLabel).
    auto addScrubRow = [this](QFormLayout* form, const QString& label, PropRow& row, double lo, double hi, double step,
                              int decimals, const QString& suffix) {
        QWidget* w = makePropRow(row, lo, hi, step, decimals, suffix);
        form->addRow(new ScrubLabel(label, row.spin, doc_), w);
    };
    addScrubRow(vf, tr("Opacity"), videoRows_[0], 0, 100, 5, 0, " %");
    addScrubRow(vf, tr("Scale"), videoRows_[1], 1, 1600, 5, 0, " %");
    addScrubRow(vf, tr("Position X"), videoRows_[2], -200, 200, 1, 1, " %");
    addScrubRow(vf, tr("Position Y"), videoRows_[3], -200, 200, 1, 1, " %");
    addScrubRow(vf, tr("Rotation"), videoRows_[4], -3600, 3600, 1, 1, QStringLiteral(" °"));
    blend_ = new QComboBox;
    blend_->setObjectName("blendMode");
    blend_->setToolTip(tr("How the clip combines with the clips below it"));
    for (BlendMode m : kBlendModes) blend_->addItem(tr(blendModeLabel(m)), QString::fromLatin1(blendModeName(m)));
    vf->addRow(tr("Blend mode"), blend_);
    lay->addWidget(videoBox_);

    // ---- Audio ----
    audioBox_ = new QGroupBox(tr("Audio"));
    auto* af = new QFormLayout(audioBox_);
    volumeRow_ = {prop::kVolumeDb, &ClipSettings::volumeDb, 1.0, tr("Change Volume")};
    addScrubRow(af, tr("Volume"), volumeRow_, -96, 24, 1, 1, " dB");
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
    speedMode_ = new QComboBox;
    speedMode_->setObjectName("speedMode");
    speedMode_->addItem(tr("Constant"));
    speedMode_->addItem(tr("Ramp"));
    speedMode_->setToolTip(tr("Constant: one speed for the whole clip. Ramp: speed segments (Blade Speed, Shift+B)"));
    sf->addRow(tr("Mode"), speedMode_);
    speed_ = new QComboBox;
    speed_->setObjectName("speed");
    for (const auto& s : kSpeeds) speed_->addItem(tr(s.label));
    sf->addRow(tr("Retime"), speed_);
    segmentRows_ = new QWidget;
    segmentRows_->setObjectName("speedSegments");
    auto* segLay = new QVBoxLayout(segmentRows_);
    segLay->setContentsMargins(0, 0, 0, 0);
    segLay->setSpacing(2);
    sf->addRow(segmentRows_);
    addSegment_ = new QPushButton(tr("Add Segment at Playhead"));
    addSegment_->setObjectName("addSpeedSegment");
    addSegment_->setToolTip(tr("Splits the speed segment under the playhead (Clip > Retime > Blade Speed, Shift+B)"));
    sf->addRow(addSegment_);
    preservePitch_ = new QCheckBox(tr("Preserve Pitch"));
    preservePitch_->setObjectName("preservePitch");
    sf->addRow(preservePitch_);
    lay->addWidget(speedBox_);

    // ---- Multicam ----
    multicamBox_ = new QGroupBox(tr("Multicam"));
    auto* mf = new QFormLayout(multicamBox_);
    videoAngle_ = new QComboBox;
    videoAngle_->setObjectName("videoAngle");
    audioAngle_ = new QComboBox;
    audioAngle_->setObjectName("audioAngle");
    mf->addRow(tr("Video angle"), videoAngle_);
    mf->addRow(tr("Audio angle"), audioAngle_);
    lay->addWidget(multicamBox_);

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
    titleAnimIn_ = new QComboBox;
    titleAnimIn_->setObjectName("titleAnimIn");
    titleAnimIn_->setToolTip(tr("Animation at the start of the title"));
    titleAnimOut_ = new QComboBox;
    titleAnimOut_->setObjectName("titleAnimOut");
    titleAnimOut_->setToolTip(tr("Animation at the end of the title"));
    for (TextAnimation a : kTextAnimations) {
        titleAnimIn_->addItem(tr(textAnimationLabel(a)), QString::fromLatin1(textAnimationName(a)));
        titleAnimOut_->addItem(tr(textAnimationLabel(a)), QString::fromLatin1(textAnimationName(a)));
    }
    titleAnimInDur_ = spin(0.03, 10, 0.1, 2, " s");
    titleAnimInDur_->setObjectName("titleAnimInDuration");
    titleAnimInDur_->setToolTip(tr("Duration of the in animation"));
    titleAnimOutDur_ = spin(0.03, 10, 0.1, 2, " s");
    titleAnimOutDur_->setObjectName("titleAnimOutDuration");
    titleAnimOutDur_->setToolTip(tr("Duration of the out animation"));
    tff->addRow(tr("Text"), titleText_);
    tff->addRow(tr("Font"), titleFont_);
    tff->addRow(tr("Size"), titleSize_);
    tff->addRow(tr("Color"), hbox({titleColor_, new QWidget}, 1));
    tff->addRow(tr("Outline"), hbox({titleOutline_, titleOutlineColor_}));
    tff->addRow(QString(), hbox({titleBold_, titleShadow_}, 99));
    tff->addRow(tr("Alignment"), titleAlign_);
    tff->addRow(tr("Position X"), titleX_);
    tff->addRow(tr("Position Y"), titleY_);
    tff->addRow(tr("Animate in"), hbox({titleAnimIn_, titleAnimInDur_}));
    tff->addRow(tr("Animate out"), hbox({titleAnimOut_, titleAnimOutDur_}));
    lay->addWidget(titleBox_);

    // ---- Effects (video, audio) ----
    buildFxSection(videoFx_, false, lay);
    buildFxSection(audioFx_, true, lay);
    lay->addStretch(1);
    for (QGroupBox* b : {videoBox_, audioBox_, speedBox_, multicamBox_, transBox_, titleBox_})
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
    connect(speedMode_, &QComboBox::activated, this, &Inspector::setSpeedMode);
    connect(addSegment_, &QPushButton::clicked, this, &Inspector::addSpeedSegmentAtPlayhead);
    connect(preservePitch_, &QCheckBox::clicked, this, &Inspector::setPreservePitch);
    auto wireAngle = [this](QComboBox* box, AngleSwitch which) {
        connect(box, &QComboBox::activated, this, [this, box, which](int i) {
            if (updating_ || i < 0) return;
            const ObjectId id = current();
            const ObjectId angle = ObjectId(box->itemData(i).toULongLong());
            EditResult r = doc_->edit(which == AngleSwitch::Video ? tr("Switch Video Angle") : tr("Switch Audio Angle"),
                                      [&](Timeline& tl) { return tl.switchAngle(id, angle, which); });
            if (!r) {
                emit statusMessage(i18n::errorText(r.error));
                refreshValues(false);
            }
        });
    };
    wireAngle(videoAngle_, AngleSwitch::Video);
    wireAngle(audioAngle_, AngleSwitch::Audio);
    connect(blend_, &QComboBox::activated, this, [this](int i) {
        if (updating_ || i < 0) return;
        const BlendMode m = blendModeFromName(blend_->itemData(i).toString().toStdString());
        apply(tr("Change Blend Mode"), [m](ClipSettings& s) { s.blendMode = m; });
    });

    connect(addTrans_, &QPushButton::clicked, this, [this] { setTransitionFromUi(true); });
    connect(removeTrans_, &QPushButton::clicked, this, [this] {
        ObjectId id = current();
        auto pc = placed();
        if (!pc) return;
        EditResult r = applyTransition(*doc_, id, 0, pc->clip->transitionType);
        if (!r) emit statusMessage(i18n::errorText(r.error));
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
    for (bool in : {true, false}) {
        QComboBox* combo = in ? titleAnimIn_ : titleAnimOut_;
        QDoubleSpinBox* dur = in ? titleAnimInDur_ : titleAnimOutDur_;
        connect(combo, &QComboBox::activated, this, [this, combo, in](int i) {
            if (updating_ || i < 0) return;
            const TextAnimation a = textAnimationFromName(combo->itemData(i).toString().toStdString());
            editTitle(in ? tr("Change Title Animation In") : tr("Change Title Animation Out"),
                      [a, in](TitleSettings& t) { (in ? t.animIn : t.animOut) = a; });
        });
        connect(dur, &QDoubleSpinBox::valueChanged, this, [this, in](double v) {
            if (updating_) return;
            const Ticks d = std::max<Ticks>(1, secondsToTicks(v));
            editTitle(in ? tr("Change Title Animation In") : tr("Change Title Animation Out"),
                      [d, in](TitleSettings& t) { (in ? t.animInDuration : t.animOutDuration) = d; });
        });
    }

    stab_ = new StabilizeAnalyzer(doc_, this);
    connect(stab_, &StabilizeAnalyzer::progressChanged, this, &Inspector::updateStabilizeRows);
    connect(stab_, &StabilizeAnalyzer::finished, this, [this](bool, const QString& message) {
        emit statusMessage(message);
        updateStabilizeRows();
    });

    connect(doc_, &Document::selectionChanged, this, &Inspector::refresh);
    connect(doc_, &Document::changed, this, &Inspector::refresh);
    refresh();
}

void Inspector::buildFxSection(FxSection& sec, bool audio, QVBoxLayout* parentLayout) {
    sec.audio = audio;
    sec.box = new QGroupBox(audio ? tr("Audio Effects") : tr("Effects"));
    sec.box->setObjectName(audio ? "audioEffectsBox" : "effectsBox");
    sec.lay = new QVBoxLayout(sec.box);
    sec.empty = new QLabel(audio ? tr("No audio effects.") : tr("No effects. Add one here or from the Effects browser."));
    sec.empty->setStyleSheet("color: #8a8a92;");
    sec.empty->setWordWrap(true);
    sec.lay->addWidget(sec.empty);
    // Add menu: every registered effect, grouped by category.
    auto* add = new QToolButton;
    add->setObjectName(audio ? "afxAdd" : "fxAdd");
    add->setText(audio ? tr("Add Audio Effect") : tr("Add Effect"));
    add->setToolTip(audio ? tr("Add an audio effect to this clip (applied before volume and fades)")
                          : tr("Add a video effect to this clip"));
    add->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(add);
    menu->setObjectName(audio ? "afxAddMenu" : "fxAddMenu");
    std::string category;
    auto addItem = [&](const std::string& cat, const std::string& type, const std::string& name) {
        if (cat != category) {
            category = cat;
            menu->addSection(i18n::effectText(cat));
        }
        QAction* a = menu->addAction(i18n::effectText(name));
        a->setData(QString::fromStdString(type));
        connect(a, &QAction::triggered, this, [this, audio, type] { addEffect(audio, type); });
    };
    if (audio)
        for (const auto& spec : audioEffectSpecs()) addItem(spec.category, spec.type, spec.name);
    else
        for (const auto& spec : videoEffects()) addItem(spec.category, spec.type, spec.name);
    add->setMenu(menu);
    sec.lay->addWidget(add, 0, Qt::AlignLeft);
    parentLayout->addWidget(sec.box);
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
    if (!r) emit statusMessage(i18n::errorText(r.error));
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

void Inspector::editEffects(bool audio, const QString& label, const std::function<void(std::vector<Effect>&)>& change,
                            bool preview) {
    ObjectId id = current();
    if (!id) return;
    auto op = [&](Timeline& tl) -> EditResult {
        auto pc = tl.find(id);
        if (!pc) return EditResult::fail("Clip not found");
        std::vector<Effect> fx = audio ? pc->clip->audioEffects : pc->clip->effects;
        change(fx);
        return audio ? tl.setAudioEffects(id, std::move(fx)) : tl.setEffects(id, std::move(fx));
    };
    EditResult r = preview && doc_->inGesture() ? doc_->previewGesture(op) : doc_->edit(label, op);
    if (!r) emit statusMessage(i18n::errorText(r.error));
}

void Inspector::setParam(const ParamRow& row, double v, bool preview) {
    auto pc = placed();
    if (!pc) return;
    const Ticks t = localTime(*pc), tol = keyTolerance();
    const size_t idx = row.effect;
    const std::string name = row.name;
    editEffects(row.audio, tr("Change Effect Parameter"), [&](std::vector<Effect>& fx) {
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
    const auto& list = row.audio ? pc->clip->audioEffects : pc->clip->effects;
    const double def = idx < list.size() ? paramDefault(row.audio, list[idx].type, name, 0.0) : 0.0;
    editEffects(row.audio, tr("Keyframe Effect Parameter"), [&](std::vector<Effect>& fx) {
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
    editEffects(false, tr("Choose LUT"), [&](std::vector<Effect>& fx) {
        if (effect < fx.size()) fx[effect].data = path;
    });
}

void Inspector::setEffectData(size_t effect, const std::string& payload, const QString& label, bool preview) {
    editEffects(false, label, [&](std::vector<Effect>& fx) {
        if (effect < fx.size()) fx[effect].data = payload;
    }, preview);
}

void Inspector::analyzeStabilization(size_t effect) {
    if (stab_->busy()) {
        if (stab_->clipId() == current() && stab_->effectIndex() == effect) stab_->cancel();
        else emit statusMessage(tr("A stabilization analysis is already running."));
        return;
    }
    QString err;
    if (!stab_->start(current(), effect, &err)) emit statusMessage(err);
    updateStabilizeRows();
}

void Inspector::updateStabilizeRows() {
    auto pc = placed();
    const Clip* c = pc ? pc->clip : nullptr;
    for (size_t i = 0; i < videoFx_.effectRows.size(); ++i) {
        const EffectRow& er = videoFx_.effectRows[i];
        if (!er.analyze || !c || i >= c->effects.size()) continue;
        const bool mine = stab_->busy() && stab_->clipId() == c->id && stab_->effectIndex() == i;
        int frames = 0;
        const StabilizeState st = stabilizeState(doc_->project(), *c, c->effects[i], &frames);
        if (mine) {
            er.analyze->setText(tr("Cancel"));
            er.analyze->setToolTip(tr("Stop the analysis"));
            er.analyze->setEnabled(true);
            er.stabStatus->setText(tr("Analyzing… %1%").arg(int(std::lround(stab_->progress() * 100.0))));
        } else {
            er.analyze->setText(st == StabilizeState::Current ? tr("Analyze Again") : tr("Analyze"));
            er.analyze->setToolTip(tr("Estimate the camera motion of the clip's media (runs in the background)"));
            er.analyze->setEnabled(st != StabilizeState::NotApplicable && !stab_->busy());
            er.stabStatus->setText(stabilizeStateText(st, frames));
        }
        er.stabStatus->setProperty("state", int(st));
    }
}

void Inspector::addEffect(bool audio, const std::string& type) {
    auto sp = fxSpec(audio, type);
    if (!sp || !current()) return;
    const Effect e = audio ? makeAudioEffect(type) : makeEffect(type);
    editEffects(audio, tr("Add %1").arg(sp->name), [&](std::vector<Effect>& fx) { fx.push_back(e); });
    if (sp->needsData) emit statusMessage(tr("Added %1 — choose a .cube file below").arg(sp->name));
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
    if (!r) emit statusMessage(i18n::errorText(r.error));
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
    if (!r) emit statusMessage(i18n::errorText(r.error));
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
        emit statusMessage(i18n::errorText(r.error));
        refreshValues(false);  // show the unchanged speed again
    }
}

void Inspector::setPreservePitch(bool on) {
    if (updating_) return;
    ObjectId id = current();
    if (!id) return;
    EditResult r = doc_->edit(on ? tr("Preserve Pitch On") : tr("Preserve Pitch Off"),
                              [&](Timeline& tl) { return tl.setPreservePitch(id, on); });
    if (!r) {
        emit statusMessage(i18n::errorText(r.error));
        refreshValues(false);
    }
}

void Inspector::setSpeedMode(int index) {
    if (updating_ || index < 0) return;
    auto pc = placed();
    if (!pc || pc->clip->kind != ClipKind::Media) return;
    const ObjectId id = pc->clip->id;
    if (index == 1) {  // Ramp: rows for the (so far single) segment; Blade Speed adds more
        rampUi_ = id;
        refreshValues(false);
        return;
    }
    rampUi_ = 0;
    if (pc->clip->speedRamp.empty()) {
        refreshValues(false);
        return;
    }
    // Constant: the first segment's speed for the whole clip (100 % if it was a hold).
    Rational s = pc->clip->speedRamp.front().speed;
    if (s.num == 0) s = {1, 1};
    EditResult r = doc_->edit(tr("Constant Speed"), [&](Timeline& tl) { return tl.setSpeed(id, s); });
    if (!r) {
        emit statusMessage(i18n::errorText(r.error));
        refreshValues(false);
    }
}

void Inspector::rebuildSpeedSegments(const Clip& c) {
    const auto segs = Timeline::speedSegments(c);
    const FrameRate rate = doc_->sequence().format.frameRate;
    std::string sig = std::to_string(c.id) + ":" + std::to_string(c.start);
    for (const auto& sg : segs)
        sig += "|" + std::to_string(sg.begin) + "," + std::to_string(sg.end) + "," + std::to_string(sg.speed.num) + "/" +
               std::to_string(sg.speed.den);
    if (sig == segmentsShown_) return;
    segmentsShown_ = sig;
    auto* lay = segmentRows_->layout();
    while (QLayoutItem* it = lay->takeAt(0)) {
        if (QWidget* w = it->widget()) {
            w->hide();
            w->deleteLater();  // may be the combo whose signal is being handled
        }
        delete it;
    }
    for (size_t i = 0; i < segs.size(); ++i) {
        const auto& sg = segs[i];
        auto* label = new QLabel(QString("%1  %2 – %3")
                                     .arg(i + 1)
                                     .arg(QString::fromStdString(formatTimecode(sg.begin - c.start, rate)),
                                          QString::fromStdString(formatTimecode(sg.end - c.start, rate))));
        label->setToolTip(tr("Segment %1, from the clip's first frame").arg(i + 1));
        auto* box = new QComboBox;
        box->setObjectName(QString("segmentSpeed-%1").arg(i));
        int sel = -1;
        for (int k = 0; k < int(std::size(kSegmentSpeeds)); ++k) {
            box->addItem(tr(kSegmentSpeeds[k].label));
            if (kSegmentSpeeds[k].speed == sg.speed) sel = k;
        }
        if (sel < 0) {
            box->addItem(tr("Custom %1%").arg(100.0 * sg.speed.toDouble(), 0, 'g', 4));
            sel = box->count() - 1;
        }
        box->setCurrentIndex(sel);
        connect(box, &QComboBox::activated, this, [this, i](int k) {
            if (!updating_ && k >= 0 && k < int(std::size(kSegmentSpeeds))) setSegmentSpeed(i, kSegmentSpeeds[k].speed);
        });
        lay->addWidget(hbox({label, box}, 0));
    }
}

void Inspector::setSegmentSpeed(size_t segment, Rational speed) {
    const ObjectId id = current();
    if (!id) return;
    EditResult r = doc_->edit(tr("Change Segment Speed"), [&](Timeline& tl) { return tl.setSegmentSpeed(id, segment, speed); });
    if (!r) {
        emit statusMessage(i18n::errorText(r.error));
        segmentsShown_.clear();
        refreshValues(false);
    }
}

void Inspector::addSpeedSegmentAtPlayhead() {
    auto pc = placed();
    if (!pc || pc->clip->kind != ClipKind::Media) return;
    if (!playheadInside(*pc)) {
        emit statusMessage(tr("Move the playhead over the clip to add a speed segment"));
        return;
    }
    const ObjectId id = pc->clip->id;
    const Ticks local = localTime(*pc);
    EditResult r = doc_->edit(tr("Blade Speed"), [&](Timeline& tl) { return tl.addSpeedSegment(id, local); });
    if (!r) emit statusMessage(i18n::errorText(r.error));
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
        emit statusMessage(i18n::errorText(r.error));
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
    for (QGroupBox* b : {videoBox_, audioBox_, speedBox_, multicamBox_, transBox_, titleBox_, videoFx_.box, audioFx_.box})
        b->setVisible(false);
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
    if (c.isCompound()) {
        const Sequence* def = doc_->project().findCompound(c.compoundId);
        int instances = 0;
        std::function<void(const std::vector<Clip>&)> count = [&](const std::vector<Clip>& v) {
            for (const auto& x : v) {
                if (x.isCompound() && x.compoundId == c.compoundId) ++instances;
                count(x.anchored);
                count(x.spine);
            }
        };
        for (const auto& sq : doc_->project().sequences) count(sq.primary);
        for (const auto& [id, d] : doc_->project().compounds) count(d.primary);
        lines << tr("Compound clip: %1 item(s), %2 use(s) of this compound — double-click to open")
                     .arg(def ? int(def->primary.size()) : 0)
                     .arg(instances);
    }
    if (c.isMulticam()) {
        const Multicam* mc = doc_->project().findMulticam(c.multicamId);
        lines << tr("Multicam clip: %n angle(s) — switch with the Angle Viewer (Ctrl+Shift+7) or 1-9", nullptr,
                    mc ? int(mc->angles.size()) : 0);
    }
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

    const bool video = c.isTitle() || c.isCompound() || c.isMulticam() || (a && a->info.hasVideo);
    const bool audio = (c.kind == ClipKind::Media && a && a->info.hasAudio) || c.isCompound() || c.isMulticam();
    videoBox_->setVisible(video);
    audioBox_->setVisible(audio);
    speedBox_->setVisible(c.kind == ClipKind::Media);
    multicamBox_->setVisible(c.isMulticam());
    if (c.isMulticam()) {
        videoAngle_->clear();
        audioAngle_->clear();
        if (const Multicam* mc = doc_->project().findMulticam(c.multicamId))
            for (size_t i = 0; i < mc->angles.size(); ++i) {
                const auto& ang = mc->angles[i];
                const QString label = QString("%1  %2").arg(i + 1).arg(QString::fromStdString(ang.name));
                if (ang.hasVideo) videoAngle_->addItem(label, QVariant::fromValue<qulonglong>(ang.id));
                if (ang.hasAudio) audioAngle_->addItem(label, QVariant::fromValue<qulonglong>(ang.id));
            }
    }
    if (c.id != rampUi_ && !c.speedRamp.empty()) rampUi_ = 0;
    titleBox_->setVisible(c.isTitle());
    videoFx_.box->setVisible(video);
    audioFx_.box->setVisible(audio);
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
    // Rebuilt even when hidden so no stale rows of another clip remain.
    rebuildEffects(videoFx_, c);
    rebuildEffects(audioFx_, c);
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

    for (const FxSection* sec : {&videoFx_, &audioFx_}) {
        const auto& list = sec->audio ? c.audioEffects : c.effects;
        for (const auto& row : sec->paramRows) {
            if (row.effect >= list.size()) continue;
            const Effect& e = list[row.effect];
            auto it = e.params.find(row.name);
            const double def = paramDefault(sec->audio, e.type, row.name, row.min);
            const double v = it == e.params.end() ? def : it->second.at(t);
            if (!row.slider->isSliderDown()) {
                const double span = row.max - row.min;
                row.slider->setValue(span > 0 ? int(std::lround(std::clamp((v - row.min) / span, 0.0, 1.0) * kSliderSteps)) : 0);
            }
            setSpin(row.spin, v);
            showKey(row.key, it == e.params.end() ? nullptr : &it->second.keys);
        }
    }

    if (!fromPlayhead) {
        enabled_->setChecked(s.enabled);
        blend_->setCurrentIndex(std::max(0, blend_->findData(QString::fromLatin1(blendModeName(s.blendMode)))));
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
        // Preserve Pitch: stored per clip; it changes the sound of forward retimes (reverse
        // clips are always resampled), and only clips with audio have anything to change.
        {
            const Asset* a = c.kind == ClipKind::Media ? doc_->project().findAsset(c.assetId) : nullptr;
            const bool hasAudio = a && a->info.hasAudio;
            const bool reverse = c.speedAt(c.start).num < 0;
            preservePitch_->setChecked(c.preservePitch);
            preservePitch_->setEnabled(hasAudio && !reverse);
            preservePitch_->setToolTip(!hasAudio ? tr("This clip has no audio")
                                       : reverse ? tr("Reverse clips play their audio resampled (the pitch follows the speed)")
                                                 : tr("Retimed audio keeps its pitch (time-stretched). Off: the pitch follows "
                                                      "the speed, like a tape"));
        }
        // Ramp mode: the clip has speed segments, or the user chose Ramp for it.
        const bool ramp = c.kind == ClipKind::Media && (!c.speedRamp.empty() || rampUi_ == c.id) && c.speedAt(c.start).num >= 0;
        speedMode_->setCurrentIndex(ramp ? 1 : 0);
        speedMode_->setEnabled(c.speedAt(c.start).num >= 0);
        if (auto* f = qobject_cast<QFormLayout*>(speedBox_->layout())) {
            f->setRowVisible(speed_, !ramp);
            f->setRowVisible(segmentRows_, ramp);
            f->setRowVisible(addSegment_, ramp);
        }
        if (ramp) rebuildSpeedSegments(c);
        if (c.isMulticam()) {
            videoAngle_->setCurrentIndex(videoAngle_->findData(QVariant::fromValue<qulonglong>(c.videoAngle)));
            audioAngle_->setCurrentIndex(audioAngle_->findData(QVariant::fromValue<qulonglong>(c.audioAngle)));
        }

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
            titleAnimIn_->setCurrentIndex(std::max(0, titleAnimIn_->findData(QString::fromLatin1(textAnimationName(ts.animIn)))));
            titleAnimOut_->setCurrentIndex(std::max(0, titleAnimOut_->findData(QString::fromLatin1(textAnimationName(ts.animOut)))));
            titleAnimInDur_->setValue(ticksToSeconds(ts.animInDuration));
            titleAnimOutDur_->setValue(ticksToSeconds(ts.animOutDuration));
            titleAnimInDur_->setEnabled(ts.animIn != TextAnimation::None);
            titleAnimOutDur_->setEnabled(ts.animOut != TextAnimation::None);
        }

        for (const FxSection* sec : {&videoFx_, &audioFx_}) {
            const auto& list = sec->audio ? c.audioEffects : c.effects;
            for (size_t i = 0; i < sec->effectRows.size() && i < list.size(); ++i) {
                const Effect& e = list[i];
                sec->effectRows[i].enabled->setChecked(e.enabled);
                if (sec->effectRows[i].lutLabel)
                    sec->effectRows[i].lutLabel->setText(e.data.empty() ? tr("No .cube file chosen (no effect)")
                                                                        : QFileInfo(QString::fromStdString(e.data)).fileName());
                if (CurveEditor* ce = sec->effectRows[i].curves) {
                    CurveSet cs;
                    parseCurves(e.data, cs);
                    ce->setCurves(cs);  // ignored while the user drags a point
                }
            }
        }
        updateStabilizeRows();
    }
    updating_ = wasUpdating;
}

void Inspector::rebuildEffects(FxSection& sec, const Clip& c) {
    const bool audio = sec.audio;
    const std::vector<Effect>& list = audio ? c.audioEffects : c.effects;
    std::string sig = std::to_string(c.id);
    for (const auto& e : list) sig += "|" + e.type;
    if (sig == sec.signature && sec.list) return;
    sec.signature = sig;
    sec.paramRows.clear();
    sec.effectRows.clear();
    if (sec.list) {
        // May contain the sender of the current signal: detach now, delete later.
        sec.list->hide();
        sec.list->setParent(nullptr);
        sec.list->deleteLater();
    }
    sec.list = new QWidget;
    auto* vl = new QVBoxLayout(sec.list);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(6);
    sec.empty->setVisible(list.empty());
    const QString px = audio ? QStringLiteral("afx") : QStringLiteral("fx");  // object name prefix
    FxSection* secp = &sec;  // sections are members: stable addresses

    for (size_t i = 0; i < list.size(); ++i) {
        const Effect& e = list[i];
        const auto spec = fxSpec(audio, e.type);
        const QString idx = QString::number(i);
        auto* frame = new QFrame;
        frame->setFrameShape(QFrame::StyledPanel);
        auto* fl = new QVBoxLayout(frame);
        fl->setContentsMargins(6, 4, 6, 6);

        EffectRow er;
        er.enabled = new QCheckBox(spec ? spec->name : QString::fromStdString(e.type));
        er.enabled->setObjectName(px + "Enabled-" + idx);
        QFont bf = er.enabled->font();
        bf.setBold(true);
        er.enabled->setFont(bf);
        er.enabled->setToolTip(tr("Turn the effect on or off"));
        auto mk = [&](const QString& text, const QString& name, const QString& tip, bool enabled) {
            auto* b = new QToolButton;
            b->setText(text);
            b->setObjectName(px + name + "-" + idx);
            b->setToolTip(tip);
            b->setAutoRaise(true);
            b->setEnabled(enabled);
            return b;
        };
        QToolButton* up = mk(QStringLiteral("▲"), "Up", tr("Move up (applied earlier)"), i > 0);
        QToolButton* down = mk(QStringLiteral("▼"), "Down", tr("Move down (applied later)"), i + 1 < list.size());
        QToolButton* remove = mk(QStringLiteral("✕"), "Remove", tr("Remove the effect"), true);
        fl->addWidget(hbox({er.enabled, up, down, remove}));
        connect(er.enabled, &QCheckBox::toggled, this, [this, audio, i](bool on) {
            if (updating_) return;
            editEffects(audio, on ? tr("Enable Effect") : tr("Disable Effect"), [&](std::vector<Effect>& fx) {
                if (i < fx.size()) fx[i].enabled = on;
            });
        });
        connect(up, &QToolButton::clicked, this, [this, audio, i] {
            editEffects(audio, tr("Reorder Effects"), [&](std::vector<Effect>& fx) {
                if (i > 0 && i < fx.size()) std::swap(fx[i], fx[i - 1]);
            });
        });
        connect(down, &QToolButton::clicked, this, [this, audio, i] {
            editEffects(audio, tr("Reorder Effects"), [&](std::vector<Effect>& fx) {
                if (i + 1 < fx.size()) std::swap(fx[i], fx[i + 1]);
            });
        });
        connect(remove, &QToolButton::clicked, this, [this, audio, i] {
            editEffects(audio, tr("Remove Effect"), [&](std::vector<Effect>& fx) {
                if (i < fx.size()) fx.erase(fx.begin() + std::ptrdiff_t(i));
            });
        });

        if (!spec) {
            const bool plugin = e.type.rfind("plugin:", 0) == 0;
            auto* l = new QLabel(audio    ? tr("Unknown audio effect type (not applied)")
                                 : plugin ? tr("Plug-in effect %1 is not installed (rendered without it)")
                                                .arg(QString::fromStdString(e.type.substr(7)))
                                          : tr("Unknown effect type (not rendered)"));
            l->setWordWrap(true);
            l->setStyleSheet("color: #c08080;");
            fl->addWidget(l);
        } else {
            if (spec->needsData) {
                auto* choose = new QPushButton(tr("Choose .cube…"));
                choose->setObjectName(px + "Lut-" + idx);
                er.lutLabel = new QLabel;
                er.lutLabel->setStyleSheet("color: #a0a0a8;");
                er.lutLabel->setWordWrap(true);
                fl->addWidget(hbox({choose, er.lutLabel}, 1));
                connect(choose, &QPushButton::clicked, this, [this, i] { chooseLut(i); });
            }
            if (!audio && e.type == "curves") {
                er.curves = new CurveEditor;
                er.curves->setObjectName(px + "Curves-" + idx);
                CurveSet cs;
                parseCurves(e.data, cs);
                er.curves->setCurves(cs);
                fl->addWidget(er.curves);
                // A drag is one gesture (live preview, one undo step); other edits are single steps.
                connect(er.curves, &CurveEditor::dragStarted, this, [this] {
                    if (!updating_ && !doc_->inGesture()) doc_->beginGesture();
                });
                connect(er.curves, &CurveEditor::dragMoved, this, [this, i](const CurveSet& set) {
                    if (doc_->inGesture()) setEffectData(i, curvesToJson(set), tr("Change Curves"), true);
                });
                connect(er.curves, &CurveEditor::dragFinished, this, [this, i](const CurveSet& set, bool changed) {
                    if (!doc_->inGesture()) return;
                    if (!changed) {
                        doc_->cancelGesture();
                        return;
                    }
                    setEffectData(i, curvesToJson(set), tr("Change Curves"), true);
                    doc_->commitGesture(tr("Change Curves"));
                });
                connect(er.curves, &CurveEditor::curvesEdited, this, [this, i](const CurveSet& set, const QString& label) {
                    setEffectData(i, curvesToJson(set), label, false);
                });
            }
            if (!audio && e.type == "stabilize") {
                er.analyze = new QPushButton(tr("Analyze"));
                er.analyze->setObjectName(px + "Analyze-" + idx);
                er.stabStatus = new QLabel;
                er.stabStatus->setObjectName(px + "StabStatus-" + idx);
                er.stabStatus->setWordWrap(true);
                er.stabStatus->setStyleSheet("color: #a0a0a8;");
                fl->addWidget(hbox({er.analyze, er.stabStatus}, 1));
                connect(er.analyze, &QPushButton::clicked, this, [this, i] { analyzeStabilization(i); });
            }
            auto* grid = new QGridLayout;
            grid->setContentsMargins(0, 0, 0, 0);
            grid->setHorizontalSpacing(4);
            int gr = 0;
            for (const auto& ps : *spec->params) {
                ParamRow row;
                row.audio = audio;
                row.effect = i;
                row.name = ps.name;
                row.min = ps.min;
                row.max = ps.max;
                const QString base = idx + "-" + QString::fromStdString(ps.name);
                row.slider = new QSlider(Qt::Horizontal);
                row.slider->setObjectName(px + "Slider-" + base);
                row.slider->setRange(0, kSliderSteps);
                const double span = ps.max - ps.min;
                row.spin = spin(ps.min, ps.max, span / 100.0, span <= 2.5 ? 3 : span <= 20 ? 2 : 1, QString());
                row.spin->setObjectName(px + "-" + base);
                row.spin->setFixedWidth(72);
                row.key = keyButton(px + "Key-" + base);
                grid->addWidget(new ScrubLabel(i18n::effectText(ps.label), row.spin, doc_), gr, 0);
                grid->addWidget(row.slider, gr, 1);
                grid->addWidget(row.spin, gr, 2);
                grid->addWidget(row.key, gr, 3);
                ++gr;
                const size_t ri = sec.paramRows.size();
                QDoubleSpinBox* sp = row.spin;
                QSlider* sl = row.slider;
                sec.paramRows.push_back(row);
                auto valid = [secp, ri, sp] { return ri < secp->paramRows.size() && secp->paramRows[ri].spin == sp; };
                connect(sl, &QSlider::sliderPressed, this, [this, valid] {
                    if (!updating_ && valid()) doc_->beginGesture();
                });
                connect(sl, &QSlider::valueChanged, this, [this, secp, ri, sp, sl, valid](int pos) {
                    if (updating_ || !valid()) return;
                    const ParamRow& r = secp->paramRows[ri];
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
                connect(sp, &QDoubleSpinBox::valueChanged, this, [this, secp, ri, valid](double v) {
                    if (!updating_ && valid()) setParam(secp->paramRows[ri], v, false);
                });
                connect(row.key, &QToolButton::clicked, this, [this, secp, ri, valid] {
                    if (valid()) toggleParamKey(secp->paramRows[ri]);
                });
            }
            fl->addLayout(grid);
        }
        sec.effectRows.push_back(er);
        vl->addWidget(frame);
    }
    sec.lay->insertWidget(sec.lay->count() - 1, sec.list);  // above the Add button
}

}  // namespace vela
