#include "AiPanel.h"

#include "ModelManager.h"

#include "vela/ai/Commands.h"
#include "vela/ai/Highlights.h"
#include "vela/ai/Loudness.h"
#include "vela/ai/Scenes.h"
#include "vela/ai/Silence.h"
#include "vela/interchange/Srt.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <atomic>
#include <cmath>
#include <thread>

namespace vela {

namespace {

QString fmtDb(double v) { return std::isfinite(v) ? QString::number(v, 'f', 1) : QStringLiteral("-inf"); }

QString mb(int64_t bytes) { return QString::number(double(bytes) / (1024.0 * 1024.0), 'f', 0) + " MB"; }

const std::vector<std::pair<QString, QString>>& languages() {
    static const std::vector<std::pair<QString, QString>> l = {
        {"auto", QObject::tr("Detect automatically")}, {"ko", QObject::tr("Korean")},  {"en", QObject::tr("English")},
        {"ja", QObject::tr("Japanese")},               {"zh", QObject::tr("Chinese")}, {"es", QObject::tr("Spanish")},
        {"fr", QObject::tr("French")},                 {"de", QObject::tr("German")}};
    return l;
}

}  // namespace

AiPanel::AiPanel(Document* doc, ModelManager* models, std::function<Ticks()> playhead, QWidget* parent)
    : QWidget(parent), doc_(doc), models_(models), playhead_(std::move(playhead)) {
    setObjectName("aiPanel");
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    outer->addWidget(scroll);
    auto* body = new QWidget;
    scroll->setWidget(body);
    auto* v = new QVBoxLayout(body);

    auto* note = new QLabel(tr("Runs on this computer. Media never leaves it. Every result is a normal edit you can "
                               "inspect and undo."));
    note->setWordWrap(true);
    note->setStyleSheet("color: #8a8a92;");
    v->addWidget(note);

    // Natural-language command.
    {
        auto* g = new QGroupBox(tr("Command"));
        auto* h = new QHBoxLayout(g);
        command_ = new QLineEdit;
        command_->setObjectName("aiCommand");
        command_->setPlaceholderText(tr("e.g. 무음 제거, normalize loudness to -16, 쇼츠 30초"));
        command_->setToolTip(QString::fromStdString(ai::commandHelp()));
        auto* run = new QPushButton(tr("Run"));
        h->addWidget(command_, 1);
        h->addWidget(run);
        auto go = [this] {
            const QString t = command_->text().trimmed();
            if (t.isEmpty()) return;
            runCommand(t);
        };
        connect(run, &QPushButton::clicked, this, go);
        connect(command_, &QLineEdit::returnPressed, this, go);
        v->addWidget(g);
    }
    // Silence.
    {
        auto* g = new QGroupBox(tr("Silence"));
        auto* f = new QFormLayout(g);
        threshold_ = new QDoubleSpinBox;
        threshold_->setRange(-80, -10);
        threshold_->setValue(-40);
        threshold_->setSuffix(" dBFS");
        minSilence_ = new QDoubleSpinBox;
        minSilence_->setRange(0.1, 10);
        minSilence_->setSingleStep(0.1);
        minSilence_->setValue(0.6);
        minSilence_->setSuffix(" s");
        padding_ = new QDoubleSpinBox;
        padding_->setRange(0, 2);
        padding_->setSingleStep(0.05);
        padding_->setValue(0.1);
        padding_->setSuffix(" s");
        f->addRow(tr("Threshold"), threshold_);
        f->addRow(tr("Shortest silence"), minSilence_);
        f->addRow(tr("Keep at each side"), padding_);
        silenceBtn_ = new QPushButton(tr("Remove Silence…"));
        silenceBtn_->setObjectName("aiRemoveSilence");
        connect(silenceBtn_, &QPushButton::clicked, this, [this] { removeSilence(); });
        f->addRow(silenceBtn_);
        v->addWidget(g);
    }
    // Scenes + loudness.
    {
        auto* g = new QGroupBox(tr("Scenes and loudness"));
        auto* f = new QFormLayout(g);
        scenesBtn_ = new QPushButton(tr("Split Clip at Scene Changes"));
        scenesBtn_->setToolTip(tr("Analyses the selected clip (or the clip under the playhead) and blades it at each cut"));
        connect(scenesBtn_, &QPushButton::clicked, this, [this] { detectScenes(); });
        f->addRow(scenesBtn_);
        loudTarget_ = new QComboBox;
        loudTarget_->addItem(tr("-14 LUFS (streaming)"), -14.0);
        loudTarget_->addItem(tr("-16 LUFS (podcasts, mobile)"), -16.0);
        loudTarget_->addItem(tr("-23 LUFS (broadcast, EBU R128)"), -23.0);
        f->addRow(tr("Target"), loudTarget_);
        auto* h = new QHBoxLayout;
        measureBtn_ = new QPushButton(tr("Measure"));
        normalizeBtn_ = new QPushButton(tr("Normalize"));
        normalizeBtn_->setToolTip(tr("Sets the volume of the selected clips (or of every clip) so the mix reaches the "
                                     "target; the sample peak stays at or below -1 dBFS"));
        connect(measureBtn_, &QPushButton::clicked, this, [this] { measureLoudness(); });
        connect(normalizeBtn_, &QPushButton::clicked, this, [this] { normalizeLoudness(); });
        h->addWidget(measureBtn_);
        h->addWidget(normalizeBtn_);
        f->addRow(h);
        v->addWidget(g);
    }
    // Short.
    {
        auto* g = new QGroupBox(tr("Vertical short"));
        auto* f = new QFormLayout(g);
        shortSeconds_ = new QSpinBox;
        shortSeconds_->setRange(5, 180);
        shortSeconds_->setValue(30);
        shortSeconds_->setSuffix(" s");
        reframe_ = new QCheckBox(tr("Follow the subject (auto reframe)"));
        reframe_->setChecked(true);
        f->addRow(tr("Length"), shortSeconds_);
        f->addRow(reframe_);
        shortBtn_ = new QPushButton(tr("Create Short"));
        shortBtn_->setToolTip(tr("Picks the liveliest parts (speech, motion, scene changes) into a new 1080×1920 sequence"));
        connect(shortBtn_, &QPushButton::clicked, this, [this] { createShort(); });
        f->addRow(shortBtn_);
        v->addWidget(g);
    }
    // Speech.
    {
        auto* g = new QGroupBox(tr("Speech (captions, filler words)"));
        auto* f = new QFormLayout(g);
        model_ = new QComboBox;
        language_ = new QComboBox;
        for (const auto& [code, name] : languages()) language_->addItem(name, code);
        scope_ = new QComboBox;
        scope_->addItem(tr("Whole timeline"), 0);
        scope_->addItem(tr("Selected clips only"), 1);
        f->addRow(tr("Model"), model_);
        f->addRow(tr("Language"), language_);
        translate_ = new QCheckBox(tr("Translate to English"));
        translate_->setObjectName("aiTranslate");
        translate_->setToolTip(tr("Captions are written in English whatever language is spoken (whisper's translate "
                                  "task; the speech language is the one chosen above, or detected). Larger models "
                                  "translate better."));
        f->addRow(QString(), translate_);
        f->addRow(tr("Listen to"), scope_);
        auto* h = new QHBoxLayout;
        captionsBtn_ = new QPushButton(tr("Add Captions"));
        captionsBtn_->setObjectName("aiCaptions");
        fillersBtn_ = new QPushButton(tr("Remove Filler Words…"));
        fillersBtn_->setObjectName("aiFillers");
        connect(captionsBtn_, &QPushButton::clicked, this, [this] { addCaptions(); });
        connect(fillersBtn_, &QPushButton::clicked, this, [this] { removeFillers(); });
        h->addWidget(captionsBtn_);
        h->addWidget(fillersBtn_);
        f->addRow(h);
        v->addWidget(g);
    }
    // Models.
    {
        auto* g = new QGroupBox(tr("Speech models"));
        auto* gl = new QVBoxLayout(g);
        auto* info = new QLabel(tr("Whisper models (MIT) are downloaded only when you click Download, from "
                                   "huggingface.co, and stored in:\n%1")
                                    .arg(models_->modelsDir()));
        info->setWordWrap(true);
        info->setTextInteractionFlags(Qt::TextSelectableByMouse);
        info->setStyleSheet("color: #8a8a92;");
        gl->addWidget(info);
        modelRows_ = new QWidget;
        gl->addWidget(modelRows_);
        v->addWidget(g);
        rebuildModelRows();
    }
    // Log.
    {
        auto* g = new QGroupBox(tr("Results"));
        auto* gl = new QVBoxLayout(g);
        log_ = new QPlainTextEdit;
        log_->setObjectName("aiLog");
        log_->setReadOnly(true);
        log_->setMinimumHeight(120);
        gl->addWidget(log_);
        v->addWidget(g, 1);
    }

    connect(doc_, &Document::changed, this, &AiPanel::updateState);
    connect(doc_, &Document::selectionChanged, this, &AiPanel::updateState);
    connect(models_, &ModelManager::changed, this, [this] {
        rebuildModelRows();
        updateState();
    });
    connect(models_, &ModelManager::progress, this, [this](const QString& id, qint64 got, qint64 total) {
        for (auto& r : rows_)
            if (r.id == id) {
                r.bar->setVisible(true);
                r.bar->setRange(0, 1000);
                r.bar->setValue(total > 0 ? int(1000.0 * double(got) / double(total)) : 0);
                r.state->setText(tr("Downloading %1 of %2").arg(mb(got), mb(total)));
            }
    });
    connect(models_, &ModelManager::finished, this, [this](const QString& id, bool ok, const QString& msg) {
        log(QString("%1: %2").arg(id, msg));
        emit statusMessage(msg);
        if (!ok) rebuildModelRows();
        updateState();
    });
    updateState();
}

// ---------------------------------------------------------------------------------------

void AiPanel::rebuildModelRows() {
    // Called from row buttons' own click handlers too: old rows are deleted later.
    delete modelRows_->layout();
    for (QWidget* w : modelRows_->findChildren<QWidget*>(Qt::FindDirectChildrenOnly)) {
        w->hide();
        w->deleteLater();
    }
    rows_.clear();
    auto* grid = new QVBoxLayout(modelRows_);
    grid->setContentsMargins(0, 0, 0, 0);
    for (const auto& m : ai::whisperModels()) {
        auto* row = new QWidget(modelRows_);
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(0, 0, 0, 0);
        auto* name = new QLabel(QString::fromStdString(m.id), row);
        name->setToolTip(QString::fromStdString(m.description));
        name->setMinimumWidth(40);
        ModelRow r;
        r.id = QString::fromStdString(m.id);
        r.state = new QLabel(row);
        r.bar = new QProgressBar(row);
        r.bar->setMaximumWidth(90);
        r.bar->setTextVisible(false);
        r.bar->setVisible(false);
        r.action = new QPushButton(row);
        r.action->setObjectName("aiModel_" + r.id);
        const bool installed = models_->isInstalled(m);
        const bool downloading = models_->downloadingId() == r.id;
        if (downloading) {
            r.state->setText(tr("Downloading…"));
            r.action->setText(tr("Cancel"));
            r.bar->setVisible(true);
            connect(r.action, &QPushButton::clicked, models_, &ModelManager::cancel);
        } else if (installed) {
            r.state->setText(tr("Installed · %1").arg(mb(m.size)));
            r.action->setText(tr("Remove"));
            connect(r.action, &QPushButton::clicked, this, [this, m] {
                if (!ask(tr("Remove Model"), tr("Delete %1 (%2) from this computer?")
                                                 .arg(QString::fromStdString(m.fileName), mb(m.size))))
                    return;
                QString err;
                if (!models_->remove(m, &err)) log(tr("Cannot remove %1: %2").arg(QString::fromStdString(m.id), err));
            });
        } else {
            r.state->setText(tr("Not installed · %1").arg(mb(m.size)));
            r.action->setText(tr("Download…"));
            r.action->setEnabled(!models_->busy() && ai::whisperAvailable());
            if (!ai::whisperAvailable()) r.action->setToolTip(tr("This build has no speech recognition"));
            connect(r.action, &QPushButton::clicked, this, [this, m] { downloadModel(m); });
        }
        h->addWidget(name);
        h->addWidget(r.state, 1);
        h->addWidget(r.bar);
        h->addWidget(r.action);
        grid->addWidget(row);
        rows_.push_back(r);
    }
    // Installed models for the speech features, best first.
    const QString keep = model_ ? model_->currentData().toString() : QString();
    if (model_) {
        model_->clear();
        const auto& all = ai::whisperModels();
        for (auto it = all.rbegin(); it != all.rend(); ++it)
            if (models_->isInstalled(*it)) model_->addItem(QString::fromStdString(it->id), QString::fromStdString(it->id));
        if (model_->count() == 0) model_->addItem(tr("(none installed)"), QString());
        const int i = model_->findData(keep);
        if (i >= 0) model_->setCurrentIndex(i);
    }
}

void AiPanel::downloadModel(const ai::WhisperModel& m) {
    const QString host = QUrl(QString::fromStdString(m.url)).host();
    if (!ask(tr("Download Speech Model"),
             tr("Download %1 (%2) from %3?\n\nThe file is saved to %4 and checked against its published SHA-256. "
                "Only the model file is requested; no media or other data is sent.")
                 .arg(QString::fromStdString(m.fileName), mb(m.size), host, models_->modelsDir())))
        return;
    if (models_->download(m)) {
        log(tr("Downloading %1…").arg(QString::fromStdString(m.fileName)));
        rebuildModelRows();
    }
}

QString AiPanel::modelPath() const {
    const QString id = model_ ? model_->currentData().toString() : QString();
    return id.isEmpty() ? QString() : models_->installedPath(id);
}

bool AiPanel::speechReady(QString* why) const {
    QString reason;
    if (!ai::whisperAvailable()) reason = tr("This build has no speech recognition (whisper.cpp)");
    else if (modelPath().isEmpty()) reason = tr("Download a speech model below first (nothing is downloaded automatically)");
    if (why) *why = reason;
    return reason.isEmpty();
}

void AiPanel::updateState() {
    const bool hasTimeline = !doc_->sequence().primary.empty();
    const QString empty = tr("The timeline is empty");
    for (QPushButton* b : {silenceBtn_, measureBtn_, normalizeBtn_, shortBtn_}) {
        b->setEnabled(hasTimeline);
        if (!hasTimeline) b->setToolTip(empty);
        else if (b->toolTip() == empty) b->setToolTip({});
    }
    scenesBtn_->setEnabled(hasTimeline);
    QString why;
    const bool speech = speechReady(&why) && hasTimeline;
    if (why.isEmpty() && !hasTimeline) why = empty;
    for (QPushButton* b : {captionsBtn_, fillersBtn_}) {
        b->setEnabled(speech);
        b->setToolTip(why);
    }
}

void AiPanel::log(const QString& line) {
    log_->appendPlainText(line);
    emit statusMessage(line);
}

QStringList AiPanel::logLines() const { return log_->toPlainText().split('\n', Qt::SkipEmptyParts); }

QString AiPanel::seconds(Ticks t) const { return QString::number(ticksToSeconds(t), 'f', 1) + " s"; }

bool AiPanel::ask(const QString& title, const QString& text) {
    if (confirm_) return confirm_(title, text);
    return QMessageBox::question(this, title, text, QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Ok) ==
           QMessageBox::Ok;
}

bool AiPanel::runJob(const QString& title, const std::function<bool(const ai::ProgressFn&)>& work) {
    std::atomic<double> progress{0.0};
    std::atomic<bool> cancel{false};
    std::atomic<bool> done{false};
    bool ok = false;
    std::thread worker([&] {
        ok = work([&](double f) {
            progress = f;
            return !cancel.load();
        });
        done = true;
    });
    QProgressDialog dlg(title, tr("Cancel"), 0, 1000, this);
    dlg.setWindowTitle(tr("AI"));
    dlg.setWindowModality(Qt::WindowModal);
    dlg.setMinimumDuration(0);
    dlg.setAutoClose(false);
    dlg.setAutoReset(false);
    QTimer timer;
    connect(&dlg, &QProgressDialog::canceled, &dlg, [&] {
        if (!done) cancel = true;
    });
    connect(&timer, &QTimer::timeout, &dlg, [&] {
        dlg.setValue(int(progress.load() * 1000));
        if (done) dlg.close();
    });
    timer.start(50);
    if (!done) dlg.exec();
    if (!done) cancel = true;  // dialog closed by the user
    worker.join();
    timer.stop();
    if (cancel && !ok) log(tr("%1 cancelled").arg(title));
    return ok && !cancel;
}

std::vector<ObjectId> AiPanel::clipTargets(int kind) const {
    auto fits = [&](const Clip& c) {
        if (kind == 2 && c.isTitle()) return true;
        if (c.kind != ClipKind::Media) return false;
        const Asset* a = doc_->project().findAsset(c.assetId);
        if (!a) return false;
        return kind != 1 || (a->info.hasVideo && !a->info.isStill);
    };
    std::vector<ObjectId> ids;
    const auto placed = layoutSequence(doc_->sequence());
    for (const auto& pc : placed)
        if (doc_->selection().count(pc.clip->id) && fits(*pc.clip)) ids.push_back(pc.clip->id);
    if (!ids.empty() || !doc_->selection().empty()) return ids;
    const Ticks t = playhead_ ? playhead_() : 0;
    ObjectId best = 0;
    int bestLane = INT32_MIN;
    for (const auto& pc : placed)
        if (pc.range.contains(t) && fits(*pc.clip) && pc.lane > bestLane) {
            best = pc.clip->id;
            bestLane = pc.lane;
        }
    if (best) ids.push_back(best);
    return ids;
}

// ---- features --------------------------------------------------------------------------

bool AiPanel::removeSilence() {
    if (doc_->sequence().primary.empty()) return false;
    const SnapshotPtr snap = doc_->snapshot();
    ai::SilenceOptions opt;
    opt.thresholdDb = threshold_->value();
    opt.minDuration = minSilence_->value();
    opt.padding = padding_->value();
    std::vector<TimeRange> ranges;
    if (!runJob(tr("Detecting silence…"), [&](const ai::ProgressFn& p) {
            bool cancelled = false;
            ranges = ai::detectSilence(snap->project, snap->sequence(), opt, p, &cancelled);
            return !cancelled;
        }))
        return false;
    if (ranges.empty()) {
        log(tr("No silence found (below %1 dBFS for %2 s or longer)").arg(opt.thresholdDb).arg(opt.minDuration));
        return false;
    }
    const auto sum = ai::summarizeRanges(ranges);
    if (!ask(tr("Remove Silence"), tr("Remove %1 silent ranges, %2 in total?\nThis is one undo step.")
                                       .arg(sum.count)
                                       .arg(seconds(sum.total))))
        return false;
    ai::RangeSummary removed;
    EditResult r = doc_->edit(tr("Remove Silence"), [&](Timeline& tl) { return ai::removeRanges(tl, ranges, &removed); });
    if (!r) {
        log(tr("Remove Silence failed: %1").arg(QString::fromStdString(r.error)));
        return false;
    }
    log(tr("Removed %1 silent ranges (%2)").arg(removed.count).arg(seconds(removed.total)));
    return true;
}

bool AiPanel::detectScenes() {
    const auto ids = clipTargets(1);
    if (ids.size() != 1) {
        log(tr("Select one video clip (or put the playhead over it) to detect scenes"));
        return false;
    }
    const ObjectId id = ids.front();
    auto pc = doc_->timeline().find(id);
    if (!pc) return false;
    const Clip clip = *pc->clip;
    const Asset* a = doc_->project().findAsset(clip.assetId);
    if (!a || !a->online) {
        log(tr("The clip's media is offline"));
        return false;
    }
    const std::string path = a->path;
    TimeRange span = clip.mediaSpan();
    ai::SceneResult res;
    if (!runJob(tr("Detecting scene changes…"), [&](const ai::ProgressFn& p) {
            res = ai::detectSceneCuts(path, {}, span, p);
            return res.ok;
        })) {
        if (!res.cancelled) log(tr("Scene detection failed: %1").arg(QString::fromStdString(res.error)));
        return false;
    }
    int applied = 0;
    EditResult r = doc_->edit(tr("Detect Scenes"), [&](Timeline& tl) { return ai::applySceneCuts(tl, id, res.cuts, &applied); });
    if (!r) {
        log(tr("No scene changes found in \"%1\" (%2 frames analysed)")
                .arg(QString::fromStdString(clip.name))
                .arg(res.framesAnalysed));
        return false;
    }
    log(tr("Split \"%1\" at %2 scene changes").arg(QString::fromStdString(clip.name)).arg(applied));
    return true;
}

bool AiPanel::measureLoudness() {
    if (doc_->sequence().primary.empty()) return false;
    const SnapshotPtr snap = doc_->snapshot();
    const auto sel = clipTargets(0);
    std::set<ObjectId> only(sel.begin(), sel.end());
    const bool useSel = !doc_->selection().empty() && !only.empty();
    ai::LoudnessResult m;
    if (!runJob(tr("Measuring loudness…"), [&](const ai::ProgressFn& p) {
            m = ai::measureSequenceLoudness(snap->project, snap->sequence(), useSel ? &only : nullptr, p);
            return m.ok;
        }))
        return false;
    log(tr("%1: integrated %2 LUFS, loudness range %3 LU, sample peak %4 dBFS")
            .arg(useSel ? tr("Selected clips") : tr("Timeline"))
            .arg(fmtDb(m.integratedLufs))
            .arg(m.loudnessRangeLu, 0, 'f', 1)
            .arg(fmtDb(m.samplePeakDb)));
    return true;
}

bool AiPanel::normalizeLoudness(std::optional<double> target) {
    if (doc_->sequence().primary.empty()) return false;
    const double tgt = target.value_or(loudTarget_->currentData().toDouble());
    const SnapshotPtr snap = doc_->snapshot();
    const bool useSel = !doc_->selection().empty();
    std::vector<ObjectId> ids;
    if (useSel) {
        for (ObjectId id : ai::audibleClipIds(snap->project, snap->sequence()))
            if (doc_->selection().count(id)) ids.push_back(id);
    } else {
        ids = ai::audibleClipIds(snap->project, snap->sequence());
    }
    if (ids.empty()) {
        log(tr("No audible clips to normalize"));
        return false;
    }
    std::set<ObjectId> only(ids.begin(), ids.end());
    ai::LoudnessResult m;
    if (!runJob(tr("Measuring loudness…"), [&](const ai::ProgressFn& p) {
            m = ai::measureSequenceLoudness(snap->project, snap->sequence(), useSel ? &only : nullptr, p);
            return m.ok;
        }))
        return false;
    if (m.silent()) {
        log(tr("The audio is silent; nothing to normalize"));
        return false;
    }
    const auto plan = ai::normalizationGain(m, tgt);
    if (std::abs(plan.gainDb) < 0.05) {
        log(tr("Already at %1 LUFS").arg(fmtDb(m.integratedLufs)));
        return false;
    }
    EditResult r = doc_->edit(tr("Normalize Loudness"), [&](Timeline& tl) { return ai::applyGainDb(tl, ids, plan.gainDb); });
    if (!r) {
        log(tr("Normalize failed: %1").arg(QString::fromStdString(r.error)));
        return false;
    }
    QString msg = tr("Loudness %1 → %2 LUFS: %3 dB on %4 clip(s)")
                      .arg(fmtDb(m.integratedLufs), fmtDb(plan.expectedLufs))
                      .arg(plan.gainDb, 0, 'f', 1)
                      .arg(ids.size());
    if (plan.peakLimited) msg += tr(" (limited by the -1 dBFS peak ceiling; target %1 not reached)").arg(tgt);
    log(msg);
    return true;
}

bool AiPanel::createShort(std::optional<double> secs) {
    if (doc_->sequence().primary.empty()) return false;
    const SnapshotPtr snap = doc_->snapshot();
    ai::ShortOptions opt;
    opt.targetSeconds = secs.value_or(shortSeconds_->value());
    opt.reframe = reframe_->isChecked();
    ai::ShortResult res;
    if (!runJob(tr("Finding highlights…"), [&](const ai::ProgressFn& p) {
            res = ai::createShort(snap->project, snap->sequence(), opt, p);
            return res.ok;
        })) {
        if (!res.cancelled && !res.error.empty()) log(tr("Create Short failed: %1").arg(QString::fromStdString(res.error)));
        return false;
    }
    Sequence seq = std::move(res.sequence);
    ai::assignFreshIds(doc_->project(), seq);
    const QString name = QString::fromStdString(seq.name);
    const Ticks dur = sequenceDuration(seq);
    doc_->addSequence(std::move(seq));
    QStringList parts;
    for (const auto& r : res.segments)
        parts << QString("%1–%2").arg(seconds(r.start), seconds(r.end()));
    log(tr("Created \"%1\" (%2, %3 segment(s): %4; %5 clip(s) reframed). Switch sequences in View > Sequences.")
            .arg(name, seconds(dur))
            .arg(res.segments.size())
            .arg(parts.join(", "))
            .arg(res.reframedClips));
    emit sequenceAdded();
    return true;
}

ai::TranscribeOptions AiPanel::captionOptions(const QString& language) const {
    ai::TranscribeOptions opt;
    opt.modelPath = modelPath().toStdString();
    opt.language = (language.isEmpty() ? language_->currentData().toString() : language).toStdString();
    opt.translate = translate_->isChecked();
    return opt;
}

bool AiPanel::addCaptions(const QString& language, std::optional<bool> translate) {
    QString why;
    if (!speechReady(&why)) {
        log(tr("Captions unavailable: %1").arg(why));
        return false;
    }
    if (doc_->sequence().primary.empty()) return false;
    const SnapshotPtr snap = doc_->snapshot();
    ai::TranscribeOptions opt = captionOptions(language);
    if (translate) opt.translate = *translate;
    std::set<ObjectId> only;
    const bool useSel = scope_->currentData().toInt() == 1;
    if (useSel) {
        for (ObjectId id : clipTargets(0)) only.insert(id);
        if (only.empty()) {
            log(tr("Select the clips to caption, or choose \"Whole timeline\""));
            return false;
        }
    }
    ai::TranscribeResult res;
    if (!runJob(opt.translate ? tr("Recognising and translating speech (model loaded for this job only)…")
                              : tr("Recognising speech (model loaded for this job only)…"),
                [&](const ai::ProgressFn& p) {
            res = ai::transcribeSequence(snap->project, snap->sequence(), {0, 0}, opt, useSel ? &only : nullptr, p);
            return res.ok;
        })) {
        if (!res.cancelled && !res.error.empty()) log(tr("Speech recognition failed: %1").arg(QString::fromStdString(res.error)));
        return false;
    }
    const auto cues = ai::transcriptToCues(res.transcript, snap->sequence().format.frameRate);
    if (cues.empty()) {
        log(tr("No speech recognised"));
        return false;
    }
    int lane = 1;
    for (const auto& pc : layoutSequence(doc_->sequence())) lane = std::max(lane, pc.lane + 1);
    // Tagged with the text's language ("Caption [en]: ...") so each language exports to its
    // own SRT file.
    const std::string tag = res.transcript.language == "auto" ? std::string() : res.transcript.language;
    EditResult r = doc_->edit(opt.translate ? tr("Add Translated Captions") : tr("Add Captions"), [&](Timeline& tl) {
        return vela::addCaptions(tl, cues, lane, defaultCaptionStyle(), nullptr, tag);
    });
    if (!r) {
        log(tr("Adding captions failed: %1").arg(QString::fromStdString(r.error)));
        return false;
    }
    if (res.transcript.translated)
        log(tr("Added %1 English captions translated from %2 (%3 s of processing). Edit or export them like any caption.")
                .arg(cues.size())
                .arg(QString::fromStdString(res.transcript.spokenLanguage))
                .arg(res.seconds, 0, 'f', 1));
    else
        log(tr("Added %1 captions (language %2, %3 s of processing). Edit or export them like any caption.")
                .arg(cues.size())
                .arg(QString::fromStdString(res.transcript.language))
                .arg(res.seconds, 0, 'f', 1));
    return true;
}

bool AiPanel::reviewFillers(const std::vector<ai::FillerHit>& hits, std::vector<bool>& keep) {
    keep.assign(hits.size(), true);
    if (review_) return review_(hits, keep);
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Remove Filler Words"));
    auto* v = new QVBoxLayout(&dlg);
    auto* label = new QLabel(tr("Checked words are cut from the timeline (with a short margin). Uncheck any that "
                                "should stay."));
    label->setWordWrap(true);
    v->addWidget(label);
    auto* list = new QListWidget;
    const FrameRate rate = doc_->sequence().format.frameRate;
    for (const auto& h : hits) {
        auto* it = new QListWidgetItem(QString("%1  %2  — %3")
                                           .arg(QString::fromStdString(formatTimecode(h.range.start, rate)),
                                                QString::fromStdString(h.text), QString::fromStdString(h.reason)));
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(Qt::Checked);
        list->addItem(it);
    }
    v->addWidget(list);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    v->addWidget(bb);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    dlg.resize(460, 380);
    if (dlg.exec() != QDialog::Accepted) return false;
    for (int i = 0; i < list->count(); ++i) keep[size_t(i)] = list->item(i)->checkState() == Qt::Checked;
    return true;
}

bool AiPanel::removeFillers(const QString& language) {
    QString why;
    if (!speechReady(&why)) {
        log(tr("Filler removal unavailable: %1").arg(why));
        return false;
    }
    if (doc_->sequence().primary.empty()) return false;
    const SnapshotPtr snap = doc_->snapshot();
    ai::TranscribeOptions opt;
    opt.modelPath = modelPath().toStdString();
    opt.language = (language.isEmpty() ? language_->currentData().toString() : language).toStdString();
    ai::TranscribeResult res;
    if (!runJob(tr("Recognising speech (model loaded for this job only)…"), [&](const ai::ProgressFn& p) {
            res = ai::transcribeSequence(snap->project, snap->sequence(), {0, 0}, opt, nullptr, p);
            return res.ok;
        })) {
        if (!res.cancelled && !res.error.empty()) log(tr("Speech recognition failed: %1").arg(QString::fromStdString(res.error)));
        return false;
    }
    const auto hits = ai::findFillers(res.transcript, res.transcript.language);
    if (hits.empty()) {
        log(tr("No filler words found (language %1)").arg(QString::fromStdString(res.transcript.language)));
        return false;
    }
    std::vector<bool> keep;
    if (!reviewFillers(hits, keep)) return false;
    std::vector<ai::FillerHit> chosen;
    for (size_t i = 0; i < hits.size(); ++i)
        if (i < keep.size() && keep[i]) chosen.push_back(hits[i]);
    if (chosen.empty()) return false;
    const auto ranges = ai::fillerRanges(res.transcript, chosen, snap->sequence().format.frameRate);
    const auto sum = ai::summarizeRanges(ranges);
    if (!ask(tr("Remove Filler Words"),
             tr("Remove %1 filler word(s), %2 in total?\nThis is one undo step.").arg(chosen.size()).arg(seconds(sum.total))))
        return false;
    ai::RangeSummary removed;
    EditResult r = doc_->edit(tr("Remove Filler Words"), [&](Timeline& tl) { return ai::removeRanges(tl, ranges, &removed); });
    if (!r) {
        log(tr("Remove Filler Words failed: %1").arg(QString::fromStdString(r.error)));
        return false;
    }
    log(tr("Removed %1 filler word(s) (%2)").arg(chosen.size()).arg(seconds(removed.total)));
    return true;
}

bool AiPanel::setSpeed(double factor) {
    const auto ids = clipTargets(0);
    if (ids.empty()) {
        log(tr("Select a media clip (or put the playhead over it) to change its speed"));
        return false;
    }
    const Rational speed = Rational(int64_t(std::lround(factor * 1000)), 1000).reduced();
    const QString label = tr("Speed %1%").arg(factor * 100, 0, 'f', 0);
    EditResult r = doc_->edit(label, [&](Timeline& tl) -> EditResult {
        for (ObjectId id : ids)
            if (auto e = tl.setSpeed(id, speed); !e) return e;
        return {};
    });
    if (!r) {
        log(tr("Speed change failed: %1").arg(QString::fromStdString(r.error)));
        return false;
    }
    log(tr("%1 on %2 clip(s)").arg(label).arg(ids.size()));
    return true;
}

bool AiPanel::fade(bool in, double secs) {
    const auto ids = clipTargets(2);
    if (ids.empty()) {
        log(tr("Select a clip (or put the playhead over it) to fade"));
        return false;
    }
    const FrameRate rate = doc_->sequence().format.frameRate;
    const Ticks frame = rate.frameDuration();
    EditResult r = doc_->edit(in ? tr("Fade In") : tr("Fade Out"), [&](Timeline& tl) -> EditResult {
        for (ObjectId id : ids) {
            auto pc = tl.find(id);
            if (!pc) continue;
            const Clip& c = *pc->clip;
            const Ticks d = std::clamp(rate.roundToFrame(secondsToTicks(secs)), frame, c.duration);
            ClipSettings s = c.settings;
            const Asset* a = doc_->project().findAsset(c.assetId);
            if (c.kind == ClipKind::Media && a && a->info.hasAudio) (in ? s.fadeIn : s.fadeOut) = d;
            if (c.isTitle() || (a && a->info.hasVideo)) {
                // Opacity keyframes in clip-local time; existing keys inside the fade are replaced.
                auto& keys = s.keyframes[prop::kOpacity];
                const Ticks k0 = in ? c.start : c.end() - d, k1 = in ? c.start + d : c.end() - frame;
                const double full = s.animated(prop::kOpacity, s.opacity, in ? k1 : k0);
                keys.erase(std::remove_if(keys.begin(), keys.end(), [&](const Keyframe& k) { return k.t >= k0 && k.t <= k1; }),
                           keys.end());
                keys.push_back({k0, in ? 0.0 : full, Interp::Linear});
                keys.push_back({k1, in ? full : 0.0, Interp::Linear});
                std::sort(keys.begin(), keys.end(), [](const Keyframe& x, const Keyframe& y) { return x.t < y.t; });
            }
            if (auto e = tl.setClipSettings(id, s); !e) return e;
        }
        return {};
    });
    if (!r) {
        log(tr("Fade failed: %1").arg(QString::fromStdString(r.error)));
        return false;
    }
    log(tr("%1 %2 s on %3 clip(s) (audio fade and opacity keyframes)").arg(in ? tr("Fade in") : tr("Fade out")).arg(secs).arg(ids.size()));
    return true;
}

bool AiPanel::runCommand(const QString& text) {
    const ai::Command c = ai::parseCommand(text.toStdString());
    log("> " + text);
    if (!c.ok()) {
        log(QString::fromStdString(c.message));
        return false;
    }
    log("  " + QString::fromStdString(ai::describeCommand(c)));
    const QString lang = c.language == "auto" ? QString() : QString::fromStdString(c.language);
    switch (c.kind) {
        case ai::CommandKind::RemoveSilence:
            if (c.value) threshold_->setValue(*c.value);
            return removeSilence();
        case ai::CommandKind::AddCaptions: return addCaptions(lang);
        case ai::CommandKind::SplitScenes: return detectScenes();
        case ai::CommandKind::MeasureLoudness: return measureLoudness();
        case ai::CommandKind::NormalizeLoudness: return normalizeLoudness(c.value);
        case ai::CommandKind::CreateShort: return createShort(c.value);
        case ai::CommandKind::RemoveFillers: return removeFillers(lang);
        case ai::CommandKind::SetSpeed: return setSpeed(c.value.value_or(1.0));
        case ai::CommandKind::FadeIn: return fade(true, c.value.value_or(1.0));
        case ai::CommandKind::FadeOut: return fade(false, c.value.value_or(1.0));
        case ai::CommandKind::None: break;
    }
    return false;
}

}  // namespace vela
