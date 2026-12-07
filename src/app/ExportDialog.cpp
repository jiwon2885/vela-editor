#include "ExportDialog.h"

#include "Language.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTimer>

#include <atomic>
#include <cmath>
#include <thread>

namespace vela {

namespace {

struct CodecChoice {
    VideoCodec codec;
    QString label;
    QString ext;
};

const std::vector<CodecChoice>& choices() {
    static const std::vector<CodecChoice> c = {
        {VideoCodec::H264, "H.264", "mp4"},
        {VideoCodec::HEVC, "HEVC (H.265)", "mp4"},
        {VideoCodec::ProRes422, "Apple ProRes 422", "mov"},
        {VideoCodec::ProRes422HQ, "Apple ProRes 422 HQ", "mov"},
        {VideoCodec::MPEG4, "MPEG-4 Part 2 (compatibility)", "mp4"},
    };
    return c;
}

QString formatDuration(double secs) {
    int s = int(secs + 0.5);
    return s >= 3600 ? QString("%1:%2:%3").arg(s / 3600).arg((s / 60) % 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0'))
                     : QString("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QChar('0'));
}

}  // namespace

ExportDialog::ExportDialog(SnapshotPtr snapshot, QString defaultPath, QWidget* parent, TimeRange selection)
    : QDialog(parent), snap_(std::move(snapshot)), selection_(selection) {
    setWindowTitle(tr("Export"));
    setMinimumWidth(520);
    const auto& seq = snap_->sequence();
    auto* form = new QFormLayout;

    codec_ = new QComboBox;
    codec_->setObjectName("exportCodec");
    for (const auto& c : choices()) {
        auto enc = availableEncoders(c.codec, 640, 360);
        codec_->addItem(c.label, int(c.codec));
        if (enc.empty()) {
            // Not usable on this machine: shown disabled with the reason.
            auto* model = qobject_cast<QStandardItemModel*>(codec_->model());
            if (auto* item = model ? model->item(codec_->count() - 1) : nullptr) {
                item->setEnabled(false);
                item->setToolTip(tr("No encoder for this format is available on this system"));
            }
            codec_->setItemText(codec_->count() - 1, c.label + tr(" — unavailable"));
        } else {
            codec_->setItemData(codec_->count() - 1, QString::fromStdString(enc.front()), Qt::UserRole + 1);
        }
    }
    // Select the first enabled codec.
    for (int i = 0; i < codec_->count(); ++i)
        if (!codec_->itemText(i).endsWith(tr(" — unavailable"))) {
            codec_->setCurrentIndex(i);
            break;
        }
    form->addRow(tr("Format"), codec_);

    size_ = new QComboBox;
    size_->setObjectName("exportSize");
    size_->addItem(tr("Sequence (%1×%2)").arg(seq.format.width).arg(seq.format.height), QSize(0, 0));
    // 720p / 1080p / 4K name the short side, in the sequence's shape (a vertical short at
    // "1080p" is 1080×1920, not 1920×1080).
    for (int shortSide : {720, 1080, 2160}) {
        const QSize sz = sizeForShortSide(shortSide);
        if (sz.width() == seq.format.width && sz.height() == seq.format.height) continue;
        const QString name = shortSide == 2160 ? QStringLiteral("4K") : QStringLiteral("%1p").arg(shortSide);
        size_->addItem(QStringLiteral("%1 (%2×%3)").arg(name).arg(sz.width()).arg(sz.height()), sz);
    }
    form->addRow(tr("Resolution"), size_);
    range_ = new QComboBox;
    range_->setObjectName("exportRange");
    range_->addItem(tr("Entire timeline"), false);
    if (selection_.duration > 0) {
        range_->addItem(tr("Selected range (%1)").arg(QString::fromStdString(formatTimecode(selection_.duration, seq.format.frameRate))),
                        true);
        range_->setCurrentIndex(1);  // like Final Cut Pro: a range selection exports just that range
    }
    form->addRow(tr("Range"), range_);
    form->addRow(tr("Frame rate"), new QLabel(QString::fromStdString(seq.format.frameRate.toString()) + " fps"));

    bitrate_ = new QSpinBox;
    bitrate_->setObjectName("exportBitrate");
    bitrate_->setRange(0, 400);
    bitrate_->setSuffix(" Mbps");
    bitrate_->setSpecialValueText(tr("Automatic"));
    form->addRow(tr("Video bitrate"), bitrate_);

    audio_ = new QComboBox;
    audio_->setObjectName("exportAudio");
    audio_->addItem(tr("AAC 192 kbps"), 192000);
    audio_->addItem(tr("AAC 320 kbps"), 320000);
    audio_->addItem(tr("AAC 128 kbps"), 128000);
    audio_->addItem(tr("No audio"), 0);
    form->addRow(tr("Audio"), audio_);

    auto* pathRow = new QHBoxLayout;
    path_ = new QLineEdit(defaultPath);
    path_->setObjectName("exportPath");
    auto* browseBtn = new QPushButton(tr("Choose…"));
    pathRow->addWidget(path_, 1);
    pathRow->addWidget(browseBtn);
    form->addRow(tr("Save to"), pathRow);

    encoderInfo_ = new QLabel;
    encoderInfo_->setStyleSheet("color: #a0a0a8;");
    form->addRow(QString(), encoderInfo_);
    // Proxies are a preview aid only: exports always read the original files.
    auto* mediaNote = new QLabel(tr("Renders from the original media (never proxy media)."));
    mediaNote->setObjectName("exportMediaNote");
    mediaNote->setStyleSheet("color: #a0a0a8;");
    form->addRow(QString(), mediaNote);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Export"));
    auto* queueBtn = buttons->addButton(tr("Add to Queue"), QDialogButtonBox::ActionRole);
    queueBtn->setObjectName("exportAddToQueue");
    queueBtn->setToolTip(tr("Render in the background (Render Queue) and keep editing"));
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        queue_ = false;
        accept();
    });
    connect(queueBtn, &QPushButton::clicked, this, [this] {
        queue_ = true;
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(browseBtn, &QPushButton::clicked, this, &ExportDialog::browse);
    connect(codec_, &QComboBox::currentIndexChanged, this, &ExportDialog::updateCodecState);

    // Presets set the fields below; any field can still be changed afterwards. User
    // presets (Save Preset…) follow the built-in ones.
    auto* presetRow = new QHBoxLayout;
    preset_ = new QComboBox;
    preset_->setObjectName("exportPreset");
    auto* savePreset = new QPushButton(tr("Save Preset…"));
    savePreset->setObjectName("exportSavePreset");
    savePreset->setToolTip(tr("Save the current settings as a preset"));
    deletePreset_ = new QPushButton(tr("Delete Preset"));
    deletePreset_->setObjectName("exportDeletePreset");
    presetRow->addWidget(preset_, 1);
    presetRow->addWidget(savePreset);
    presetRow->addWidget(deletePreset_);
    form->insertRow(0, tr("Preset"), presetRow);
    rebuildPresets();
    connect(preset_, &QComboBox::currentIndexChanged, this, [this](int i) {
        deletePreset_->setEnabled(i > 0 && !presets_[size_t(i - 1)].builtIn);
        if (i <= 0) return;
        applyPreset(presets_[size_t(i - 1)]);
        preset_->setToolTip(codec_->itemText(codec_->currentIndex()));
    });
    connect(savePreset, &QPushButton::clicked, this, [this] {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Save Export Preset"), tr("Preset name:"), QLineEdit::Normal,
                                                   QString(), &ok);
        if (!ok) return;
        QString err;
        if (!saveUserPreset(name, &err)) QMessageBox::warning(this, tr("Save Preset"), err);
    });
    connect(deletePreset_, &QPushButton::clicked, this, [this] {
        const int i = preset_->currentIndex();
        if (i <= 0 || presets_[size_t(i - 1)].builtIn) return;
        deleteUserPreset(presets_[size_t(i - 1)].name);
    });
    updateCodecState();
}

void ExportDialog::rebuildPresets(const QString& select) {
    presets_ = builtInExportPresets();
    for (auto& p : userExportPresets()) presets_.push_back(p);
    preset_->blockSignals(true);
    preset_->clear();
    preset_->addItem(tr("Custom"));
    int sel = 0;
    for (size_t i = 0; i < presets_.size(); ++i) {
        preset_->addItem(presets_[i].builtIn ? presets_[i].name : presets_[i].name + tr("  (user)"));
        if (!select.isEmpty() && presets_[i].name == select) sel = int(i) + 1;
    }
    preset_->setCurrentIndex(sel);
    preset_->blockSignals(false);
    deletePreset_->setEnabled(sel > 0 && !presets_[size_t(sel - 1)].builtIn);
}

QSize ExportDialog::sizeForShortSide(int shortSide) const {
    const auto& f = snap_->sequence().format;
    if (f.width <= 0 || f.height <= 0) return {shortSide * 16 / 9 & ~1, shortSide};
    if (f.height > f.width) return {shortSide, int(std::lround(double(shortSide) * f.height / f.width)) & ~1};
    return {int(std::lround(double(shortSide) * f.width / f.height)) & ~1, shortSide};
}

void ExportDialog::applyPreset(const ExportPreset& p) {
    int ci = codec_->findData(int(p.codec));
    if (ci >= 0 && !codec_->itemText(ci).endsWith(tr(" — unavailable"))) codec_->setCurrentIndex(ci);
    // Built-in presets name a quality class (1080p...): apply it in the sequence's shape.
    const QSize want = p.builtIn && p.size.width() > 0 && p.size.height() > 0
                           ? sizeForShortSide(std::min(p.size.width(), p.size.height()))
                           : p.size;
    int si = want == QSize(snap_->sequence().format.width, snap_->sequence().format.height) ? 0 : size_->findData(want);
    if (si < 0 && want.width() > 0 && want.height() > 0) {  // a user size not in the list
        size_->addItem(QString("%1×%2").arg(want.width()).arg(want.height()), want);
        si = size_->count() - 1;
    }
    size_->setCurrentIndex(si >= 0 ? si : 0);  // same as sequence size => "Sequence"
    bitrate_->setValue(p.mbps);
    int ai = audio_->findData(p.audio);
    if (ai >= 0) audio_->setCurrentIndex(ai);
}

QStringList ExportDialog::presetNames() const {
    QStringList names;
    for (const auto& p : presets_) names << p.name;
    return names;
}

bool ExportDialog::selectPreset(const QString& name) {
    for (size_t i = 0; i < presets_.size(); ++i)
        if (presets_[i].name == name) {
            preset_->setCurrentIndex(int(i) + 1);
            return true;
        }
    return false;
}

bool ExportDialog::saveUserPreset(const QString& name, QString* error) {
    const ExportSettings s = settings();
    ExportPreset p;
    p.name = name.trimmed();
    p.codec = s.codec;
    p.size = size_->currentData().toSize();
    p.mbps = bitrate_->value();
    p.audio = audio_->currentData().toInt();
    if (!saveUserExportPreset(p, error)) return false;
    rebuildPresets(p.name);
    return true;
}

bool ExportDialog::deleteUserPreset(const QString& name) {
    if (!removeUserExportPreset(name)) return false;
    rebuildPresets();
    return true;
}

void ExportDialog::setOutputPath(const QString& path) {
    path_->setText(path);
    updateCodecState();
}

void ExportDialog::setCodec(VideoCodec c) {
    int ci = codec_->findData(int(c));
    if (ci >= 0) codec_->setCurrentIndex(ci);
}

void ExportDialog::updateCodecState() {
    int i = codec_->currentIndex();
    if (i < 0) return;
    const auto& c = choices()[size_t(i)];
    QString enc = codec_->itemData(i, Qt::UserRole + 1).toString();
    encoderInfo_->setText(enc.isEmpty() ? tr("Unavailable") : tr("Encoder: %1").arg(enc));
    bool intra = c.codec == VideoCodec::ProRes422 || c.codec == VideoCodec::ProRes422HQ;
    bitrate_->setEnabled(!intra && c.codec != VideoCodec::MPEG4);
    QFileInfo fi(path_->text());
    path_->setText(fi.path() + "/" + fi.completeBaseName() + "." + c.ext);
}

void ExportDialog::browse() {
    int i = codec_->currentIndex();
    QString ext = i >= 0 ? choices()[size_t(i)].ext : "mp4";
    QString f = QFileDialog::getSaveFileName(this, tr("Export To"), path_->text(), tr("Movie (*.%1)").arg(ext));
    if (!f.isEmpty()) path_->setText(f);
}

ExportSettings ExportDialog::settings() const {
    ExportSettings s;
    int i = std::max(0, codec_->currentIndex());
    s.codec = choices()[size_t(i)].codec;
    s.path = QFileInfo(path_->text()).absoluteFilePath().toStdString();
    QSize sz = size_->currentData().toSize();
    s.width = sz.width();
    s.height = sz.height();
    s.videoBitrate = int64_t(bitrate_->value()) * 1'000'000;
    int ab = audio_->currentData().toInt();
    s.audioCodec = ab > 0 ? AudioCodec::AAC : AudioCodec::None;
    s.audioBitrate = ab;
    if (range_->currentData().toBool()) s.range = selection_;
    return s;
}

bool ExportDialog::runExport(SnapshotPtr snap, const ExportSettings& s, QWidget* parent, QString* message) {
    std::atomic<double> progress{0.0};
    std::atomic<bool> cancel{false};
    std::atomic<bool> done{false};
    ExportResult result;
    std::thread worker([&] {
        result = exportSequence(snap->project, snap->sequence(), s, [&](double f) {
            progress = f;
            return !cancel.load();
        });
        done = true;
    });

    QProgressDialog dlg(QObject::tr("Exporting…"), QObject::tr("Cancel"), 0, 1000, parent);
    dlg.setWindowTitle(QObject::tr("Export"));
    dlg.setWindowModality(Qt::WindowModal);
    dlg.setMinimumDuration(0);
    dlg.setAutoClose(false);
    dlg.setAutoReset(false);
    QElapsedTimer clock;
    clock.start();
    QTimer timer;
    QObject::connect(&dlg, &QProgressDialog::canceled, [&] { cancel = true; });
    QObject::connect(&timer, &QTimer::timeout, [&] {
        double f = progress.load();
        dlg.setValue(int(f * 1000));
        double elapsed = clock.elapsed() / 1000.0;
        QString eta = f > 0.02 ? formatDuration(elapsed / f - elapsed) : QStringLiteral("—");
        dlg.setLabelText(QObject::tr("Exporting %1%  ·  elapsed %2  ·  remaining %3")
                             .arg(int(f * 100))
                             .arg(formatDuration(elapsed))
                             .arg(eta));
        if (done) dlg.close();
    });
    timer.start(100);
    dlg.exec();
    if (!done) cancel = true;  // dialog closed by the user
    worker.join();
    timer.stop();
    if (result.ok) {
        if (message)
            *message = QObject::tr("Exported %1 frames in %2 (%3 fps, %4)")
                           .arg(result.frames)
                           .arg(formatDuration(result.seconds))
                           .arg(result.seconds > 0 ? result.frames / result.seconds : 0.0, 0, 'f', 1)
                           .arg(QString::fromStdString(result.encoder));
        return true;
    }
    if (message) *message = result.cancelled ? QObject::tr("Export cancelled") : i18n::errorText(result.error);
    return false;
}

}  // namespace vela
