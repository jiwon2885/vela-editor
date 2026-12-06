#include "Inspector.h"

#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QVBoxLayout>

namespace vela {

namespace {
QDoubleSpinBox* spin(double lo, double hi, double step, int decimals, const QString& suffix) {
    auto* s = new QDoubleSpinBox;
    s->setRange(lo, hi);
    s->setSingleStep(step);
    s->setDecimals(decimals);
    s->setSuffix(suffix);
    s->setKeyboardTracking(false);  // commit on Enter / focus out / arrows, not per keystroke
    return s;
}
}  // namespace

Inspector::Inspector(Document* doc, QWidget* parent) : QWidget(parent), doc_(doc) {
    auto* lay = new QVBoxLayout(this);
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
    enabled_ = new QCheckBox(tr("Enabled"));
    lay->addWidget(title_);
    lay->addWidget(details_);
    lay->addWidget(enabled_);

    videoBox_ = new QGroupBox(tr("Video"));
    auto* vf = new QFormLayout(videoBox_);
    opacity_ = spin(0, 100, 5, 0, " %");
    scale_ = spin(1, 1600, 5, 0, " %");
    posX_ = spin(-200, 200, 1, 1, " %");
    posY_ = spin(-200, 200, 1, 1, " %");
    vf->addRow(tr("Opacity"), opacity_);
    vf->addRow(tr("Scale"), scale_);
    vf->addRow(tr("Position X"), posX_);
    vf->addRow(tr("Position Y"), posY_);
    lay->addWidget(videoBox_);

    audioBox_ = new QGroupBox(tr("Audio"));
    auto* af = new QFormLayout(audioBox_);
    volume_ = spin(-96, 24, 1, 1, " dB");
    af->addRow(tr("Volume"), volume_);
    lay->addWidget(audioBox_);
    lay->addStretch(1);

    connect(enabled_, &QCheckBox::toggled, this,
            [this](bool on) { apply(on ? tr("Enable Clip") : tr("Disable Clip"), [on](ClipSettings& s) { s.enabled = on; }); });
    connect(opacity_, &QDoubleSpinBox::valueChanged, this,
            [this](double v) { apply(tr("Change Opacity"), [v](ClipSettings& s) { s.opacity = v / 100.0; }); });
    connect(scale_, &QDoubleSpinBox::valueChanged, this,
            [this](double v) { apply(tr("Change Scale"), [v](ClipSettings& s) { s.scale = v / 100.0; }); });
    connect(posX_, &QDoubleSpinBox::valueChanged, this,
            [this](double v) { apply(tr("Change Position"), [v](ClipSettings& s) { s.positionX = v / 100.0; }); });
    connect(posY_, &QDoubleSpinBox::valueChanged, this,
            [this](double v) { apply(tr("Change Position"), [v](ClipSettings& s) { s.positionY = v / 100.0; }); });
    connect(volume_, &QDoubleSpinBox::valueChanged, this,
            [this](double v) { apply(tr("Change Volume"), [v](ClipSettings& s) { s.volumeDb = v; }); });
    connect(doc_, &Document::selectionChanged, this, &Inspector::refresh);
    connect(doc_, &Document::changed, this, &Inspector::refresh);
    refresh();
}

ObjectId Inspector::current() const {
    const auto& sel = doc_->selection();
    return sel.size() == 1 ? *sel.begin() : 0;
}

void Inspector::apply(const QString& label, const std::function<void(ClipSettings&)>& change) {
    if (updating_) return;
    ObjectId id = current();
    if (!id) return;
    doc_->edit(label, [&](Timeline& tl) -> EditResult {
        auto pc = tl.find(id);
        if (!pc) return EditResult::fail("Clip not found");
        ClipSettings s = pc->clip->settings;
        change(s);
        return tl.setClipSettings(id, s);
    });
}

void Inspector::refresh() {
    updating_ = true;
    ObjectId id = current();
    std::optional<PlacedClip> pc;
    if (id) pc = Timeline(doc_->sequence(), doc_->project().nextId).find(id);
    bool show = pc && !pc->clip->isGap() && !pc->clip->isStoryline();
    enabled_->setVisible(show);
    videoBox_->setVisible(false);
    audioBox_->setVisible(false);
    if (!show) {
        title_->setText(doc_->selection().size() > 1 ? tr("%1 clips selected").arg(doc_->selection().size())
                                                     : tr("No clip selected"));
        details_->setText(tr("Select a clip in the timeline to see and adjust its properties."));
        updating_ = false;
        return;
    }
    const Clip& c = *pc->clip;
    const Asset* a = doc_->project().findAsset(c.assetId);
    const FrameRate rate = doc_->sequence().format.frameRate;
    title_->setText(QString::fromStdString(c.name));
    QStringList lines;
    lines << tr("Start: %1").arg(QString::fromStdString(formatTimecode(pc->range.start, rate)))
          << tr("Duration: %1").arg(QString::fromStdString(formatTimecode(c.duration, rate)))
          << tr("Source in: %1").arg(QString::fromStdString(formatTimecode(c.start, rate)))
          << (pc->depth == 0 ? tr("Primary storyline") : tr("Connected clip, lane %1").arg(pc->lane));
    if (a) {
        lines << QString::fromStdString(a->path);
        if (a->info.hasVideo)
            lines << QString("%1×%2 %3 · %4 fps").arg(a->info.width).arg(a->info.height)
                         .arg(QString::fromStdString(a->info.videoCodec), QString::fromStdString(a->info.frameRate.toString()));
        if (a->info.hasAudio)
            lines << QString("%1 Hz · %2 ch · %3").arg(a->info.sampleRate).arg(a->info.channels).arg(QString::fromStdString(a->info.audioCodec));
    }
    details_->setText(lines.join("\n"));
    enabled_->setChecked(c.settings.enabled);
    videoBox_->setVisible(a && a->info.hasVideo);
    audioBox_->setVisible(a && a->info.hasAudio);
    opacity_->setValue(c.settings.opacity * 100.0);
    scale_->setValue(c.settings.scale * 100.0);
    posX_->setValue(c.settings.positionX * 100.0);
    posY_->setValue(c.settings.positionY * 100.0);
    volume_->setValue(c.settings.volumeDb);
    updating_ = false;
}

}  // namespace vela
