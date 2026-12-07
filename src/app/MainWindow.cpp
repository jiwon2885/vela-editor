#include "MainWindow.h"

#include "Language.h"
#include "Motion.h"

#include "AiPanel.h"
#include "AngleViewer.h"
#include "AudioMeter.h"
#include "ColorBar.h"
#include "EffectsBrowser.h"
#include "ExportDialog.h"
#include "Icons.h"
#include "Inspector.h"
#include "MediaBrowser.h"
#include "MediaCache.h"
#include "ModelManager.h"
#include "Playback.h"
#include "ScrubBar.h"
#include "ProxyManager.h"
#include "RenderQueue.h"
#include "RenderQueuePanel.h"
#include "ScopesWidget.h"
#include "Shortcuts.h"
#include "Theme.h"
#include "TimelineWidget.h"
#include "ViewerWidget.h"
#include "Workspaces.h"

#include "vela/interchange/Fcpxml.h"
#include "vela/media/Effects.h"
#include "vela/media/Media.h"
#include "vela/media/Sync.h"
#include "vela/interchange/Srt.h"

#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QProgressDialog>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QThread>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUuid>
#include <QVBoxLayout>

#include <atomic>
#include <cmath>
#include <thread>

namespace vela {

namespace {
// Runs `work` on a worker thread behind a window-modal progress dialog with Cancel. The
// work receives a progress callback (0..1) that returns false once cancelled.
bool runWithProgress(QWidget* parent, const QString& title, const std::function<bool(const std::function<bool(double)>&)>& work) {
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
    QProgressDialog dlg(title, QObject::tr("Cancel"), 0, 1000, parent);
    dlg.setWindowModality(Qt::WindowModal);
    dlg.setMinimumDuration(0);
    dlg.setAutoClose(false);
    dlg.setAutoReset(false);
    QTimer timer;
    QObject::connect(&dlg, &QProgressDialog::canceled, &dlg, [&] {
        if (!done) cancel = true;
    });
    QObject::connect(&timer, &QTimer::timeout, &dlg, [&] {
        dlg.setValue(int(progress.load() * 1000));
        if (done) dlg.close();
    });
    timer.start(50);
    if (!done) dlg.exec();
    if (!done) cancel = true;  // dialog closed by the user
    worker.join();
    timer.stop();
    return ok && !cancel;
}

const char* kMediaFilter =
    "Media (*.mp4 *.mov *.m4v *.mkv *.avi *.mxf *.mts *.m2ts *.webm *.wav *.mp3 *.m4a *.aac *.flac *.aif *.aiff "
    "*.png *.jpg *.jpeg *.tif *.tiff *.bmp);;All files (*)";
}

MainWindow::MainWindow() {
    doc_ = new Document(this);
    playback_ = new PlaybackEngine(this);
    proxies_ = new ProxyManager(doc_, this);
    queue_ = new RenderQueue(this);
    shortcuts_ = new ShortcutManager(this);
    autosaveId_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    motion::setUserEnabled(QSettings().value(motion::kSettingsKey, true).toBool());
    buildUi();
    buildActions();
    setAcceptDrops(true);

    // Background work: proxy creation and the render queue report in the status bar.
    connect(proxies_, &ProxyManager::progressChanged, this, &MainWindow::updateBackgroundStatus);
    connect(proxies_, &ProxyManager::proxyFinished, this,
            [this](quint64, bool, const QString& message) { statusBar()->showMessage(message, 6000); });
    connect(queue_, &RenderQueue::changed, this, &MainWindow::updateBackgroundStatus);
    connect(queue_, &RenderQueue::jobFinished, this, [this](int, bool ok, const QString& message) {
        statusBar()->showMessage(ok ? tr("Render finished: %1").arg(message) : tr("Render: %1").arg(message), 8000);
    });
    {
        QSettings st;
        setProxyPreview(st.value("view/proxyPreview", false).toBool());
        setPanelVisible(leftTabs_, browserAct_, st.value("window/browserVisible", true).toBool());
        setPanelVisible(inspector_, inspectorAct_, st.value("window/inspectorVisible", true).toBool());
        setPanelVisible(meter_, metersAct_, st.value("window/metersVisible", true).toBool());
    }
    updateBackgroundStatus();

    connect(doc_, &Document::changed, this, [this] {
        if (!sourceAsset_) playback_->setSnapshot(doc_->snapshot());
        const auto& f = doc_->sequence().format;
        viewer_->setAspect(f.width, f.height);
        viewer_->setOverlayText(doc_->sequence().primary.empty() ? tr("Import media and add it to the timeline") : QString());
        updateTimecode(playback_->position());
        updateActions();
    });
    connect(doc_, &Document::fileStateChanged, this, &MainWindow::updateTitle);
    connect(doc_, &Document::selectionChanged, this, &MainWindow::updateActions);
    connect(playback_, &PlaybackEngine::frameReady, this, [this](const QImage& img, qint64) {
        viewer_->setFrame(img);
        scopes_->setFrame(img);
    });
    connect(playback_, &PlaybackEngine::positionChanged, this, [this](qint64 t) {
        timeline_->setPlayhead(t);
        if (!sourceAsset_) inspector_->setPlayhead(t);  // source mode: t is source time
        updateTimecode(t);
        updateAngleViewer();
        updateTransformBox();
    });
    connect(doc_, &Document::changed, this, &MainWindow::updateAngleViewer);
    connect(doc_, &Document::selectionChanged, this, &MainWindow::updateAngleViewer);
    connect(playback_, &PlaybackEngine::playingChanged, this, [this](bool playing) {
        cache_->setPlaying(playing);  // thumbnails/waveforms wait while playing
        playBtn_->setIcon(icons::icon(playing ? icons::Id::Pause : icons::Id::Play));
        if (!playing && playback_->droppedFrames() > 0)
            statusBar()->showMessage(tr("Playback dropped %1 frames").arg(playback_->droppedFrames()), 4000);
    });
    connect(timeline_, &TimelineWidget::seekRequested, playback_, [this](qint64 t) {
        if (sourceAsset_) showTimeline();
        playback_->seek(t);
    });
    connect(timeline_, &TimelineWidget::skimmed, this, [this](qint64 t) {
        if (playback_->isPlaying() || sourceAsset_) return;
        playback_->preview(t);
        updateTimecode(t);
    });
    connect(timeline_, &TimelineWidget::skimEnded, this, [this] {
        playback_->endPreview();
        updateTimecode(playback_->position());
    });
    connect(playback_, &PlaybackEngine::levelsChanged, meter_, &AudioMeter::setLevels);
    connect(playback_, &PlaybackEngine::rateChanged, this, [this](double r) {
        if (r != 1.0) statusBar()->showMessage(tr("Playback speed %1×").arg(r), 2000);
    });
    connect(timeline_, &TimelineWidget::statusMessage, this, [this](const QString& m) { statusBar()->showMessage(m, 3000); });
    connect(viewer_, &ViewerWidget::resized, this, [this](QSize px) {
        viewerPixels_ = px;
        applyPreviewQuality();
    });

    auto* autosaveTimer = new QTimer(this);
    connect(autosaveTimer, &QTimer::timeout, this, &MainWindow::autosave);
    autosaveTimer->start(60'000);

    playback_->setSnapshot(doc_->snapshot());
    updateTitle();
    updateActions();
    updateTimecode(0);
    QTimer::singleShot(0, this, &MainWindow::checkRecovery);
}

MainWindow::~MainWindow() {
    QSettings s;
    s.setValue("window/geometry", saveGeometry());
    s.setValue("window/vsplit", vsplit_->saveState());
    s.setValue("window/hsplit", hsplit_->saveState());
    s.setValue("window/browserVisible", browserAct_->isChecked());
    s.setValue("window/inspectorVisible", inspectorAct_->isChecked());
    s.setValue("window/metersVisible", metersAct_->isChecked());
    // Workers stop before the document they read from goes away.
    proxies_->cancelAll();
    queue_->cancelAll();
}

void MainWindow::buildUi() {
    browser_ = new MediaBrowser(doc_);
    inspector_ = new Inspector(doc_);
    effects_ = new EffectsBrowser(doc_, [this] { return sourceAsset_ ? timelinePos_ : editTime(); });
    models_ = new ModelManager(this);
    ai_ = new AiPanel(doc_, models_, [this] { return sourceAsset_ ? timelinePos_ : editTime(); });
    scopes_ = new ScopesWidget;
    scopes_->hide();  // View > Video Scopes
    viewer_ = new ViewerWidget;
    meter_ = new AudioMeter;
    timeline_ = new TimelineWidget(doc_);
    cache_ = new MediaCache(this);
    timeline_->setMediaCache(cache_);
    connect(doc_, &Document::mediaRelinked, cache_, &MediaCache::clear);

    // Viewer: title bar (what is shown, preview options), picture + level meter, transport bar.
    auto* viewerPanel = new QWidget;
    auto* vl = new QVBoxLayout(viewerPanel);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);
    const theme::PanelHeader viewerHeader = theme::panelHeader(QString());
    viewerTitle_ = viewerHeader.title;
    vl->addWidget(viewerHeader.widget);
    // iMovie-style colour adjustment bar (View > Color Adjustments, or the palette button).
    colorBar_ = new ColorBar(doc_);
    colorBar_->setVisible(QSettings().value("view/colorBar", false).toBool());
    vl->addWidget(colorBar_);
    connect(doc_, &Document::selectionChanged, colorBar_, &ColorBar::refresh);
    connect(doc_, &Document::changed, colorBar_, &ColorBar::refresh);
    colorBtn_ = new QToolButton;
    colorBtn_->setObjectName("colorBarButton");
    colorBtn_->setIcon(icons::icon(icons::Id::ColorAdjust));
    colorBtn_->setIconSize(QSize(16, 16));
    colorBtn_->setAutoRaise(true);
    colorBtn_->setCheckable(true);
    colorBtn_->setChecked(colorBar_->isVisibleTo(viewerPanel));
    colorBtn_->setToolTip(tr("Color adjustments: brightness, contrast, saturation and temperature (Ctrl+6)"));
    connect(colorBtn_, &QToolButton::toggled, this, &MainWindow::setColorBarVisible);
    viewerHeader.layout->addWidget(colorBtn_);  // right side, before the preview options
    transformBtn_ = new QToolButton;
    transformBtn_->setObjectName("transformButton");
    transformBtn_->setIcon(icons::icon(icons::Id::Transform));
    transformBtn_->setIconSize(QSize(16, 16));
    transformBtn_->setAutoRaise(true);
    transformBtn_->setCheckable(true);
    transformBtn_->setToolTip(tr("Transform: drag the selected clip in the viewer to move it, drag a corner to scale (Shift+T)"));
    viewerHeader.layout->addWidget(transformBtn_);
    connect(transformBtn_, &QToolButton::toggled, this, [this](bool on) {
        if (transformAct_ && transformAct_->isChecked() != on) transformAct_->setChecked(on);
        updateTransformBox();
    });
    // On-screen transform: the drag is one gesture (one undo step), applied live.
    connect(viewer_, &ViewerWidget::transformStarted, this, [this] {
        transformClip_ = 0;
        for (const auto& pc : layoutSequence(doc_->sequence()))
            if (doc_->selection().count(pc.clip->id) && doc_->selection().size() == 1) {
                transformClip_ = pc.clip->id;
                transformStart_ = pc.clip->settings;
            }
        if (transformClip_) doc_->beginGesture();
    });
    connect(viewer_, &ViewerWidget::transformChanged, this, [this](QPointF offset, double factor) {
        if (!transformClip_ || !doc_->inGesture()) return;
        const ObjectId id = transformClip_;
        ClipSettings st = transformStart_;
        st.positionX = transformStart_.positionX + offset.x();
        st.positionY = transformStart_.positionY - offset.y();  // +y is up in the model
        st.scale = std::clamp(transformStart_.scale * factor, 0.01, 16.0);
        doc_->previewGesture([&](Timeline& t) { return t.setClipSettings(id, st); });
    });
    connect(viewer_, &ViewerWidget::transformFinished, this, [this] {
        if (doc_->inGesture()) doc_->commitGesture(tr("Transform"));
        transformClip_ = 0;
    });
    connect(doc_, &Document::changed, this, &MainWindow::updateTransformBox);
    connect(doc_, &Document::selectionChanged, this, &MainWindow::updateTransformBox);
    {
        // Viewer with the stereo level meter on its right.
        auto* row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(0);
        row->addWidget(viewer_, 1);
        row->addWidget(meter_);
        vl->addLayout(row, 1);
    }
    auto* transport = new QWidget;
    transport->setObjectName("viewerBar");
    transport->setAttribute(Qt::WA_StyledBackground);
    transport->setFixedHeight(30);
    auto* tl = new QHBoxLayout(transport);
    tl->setContentsMargins(6, 0, 8, 0);
    tl->setSpacing(2);
    quality_ = new QComboBox;
    quality_->addItem(tr("Full quality"), 1.0);
    quality_->addItem(tr("Half"), 0.5);
    quality_->addItem(tr("Quarter"), 0.25);
    quality_->setToolTip(tr("Preview resolution (export always renders at full quality)"));
    connect(quality_, &QComboBox::currentIndexChanged, this, &MainWindow::applyPreviewQuality);
    timecode_ = new QLabel;
    timecode_->setObjectName("timecode");
    durationLabel_ = new QLabel;
    durationLabel_->setObjectName("timecodeDuration");
    auto mkBtn = [&](icons::Id icon, const QString& tip, auto fn) {
        auto* b = new QToolButton;
        b->setIcon(icons::icon(icon));
        b->setIconSize(QSize(16, 16));
        b->setAutoRaise(true);
        b->setToolTip(tip);
        connect(b, &QToolButton::clicked, this, fn);
        return b;
    };
    proxyCombo_ = new QComboBox;
    proxyCombo_->setObjectName("proxyMode");
    proxyCombo_->addItem(tr("Original Media"), false);
    proxyCombo_->addItem(tr("Proxy Media"), true);
    proxyCombo_->setToolTip(tr("Preview from proxy media where it exists (export always uses the original media)"));
    connect(proxyCombo_, &QComboBox::activated, this, [this](int i) { setProxyPreview(proxyCombo_->itemData(i).toBool()); });
    // Preview options sit in the viewer's title bar (like Final Cut Pro's View menu); the
    // transport bar reads timecode | transport | duration (like Premiere Pro's monitor).
    viewerHeader.layout->addWidget(quality_);
    viewerHeader.layout->addWidget(proxyCombo_);
    tl->addWidget(timecode_);
    tl->addStretch(1);
    tl->addWidget(mkBtn(icons::Id::GoStart, tr("Go to start (Home)"), [this] { playback_->seek(0); }));
    tl->addWidget(mkBtn(icons::Id::StepBack, tr("Previous frame (Left)"), [this] { stepFrames(-1); }));
    playBtn_ = mkBtn(icons::Id::Play, tr("Play/Pause (Space)"), [this] { playback_->togglePlay(); });
    tl->addWidget(playBtn_);
    tl->addWidget(mkBtn(icons::Id::StepForward, tr("Next frame (Right)"), [this] { stepFrames(1); }));
    tl->addWidget(mkBtn(icons::Id::GoEnd, tr("Go to end (End)"), [this] {
        playback_->seek(doc_->sequence().format.frameRate.floorToFrame(std::max<Ticks>(0, sequenceDuration(doc_->sequence()) - 1)));
    }));
    tl->addStretch(1);
    tl->addWidget(durationLabel_);
    scrubBar_ = new ScrubBar;
    connect(scrubBar_, &ScrubBar::seekRequested, this, [this](qint64 t) {
        playback_->seek(doc_->sequence().format.frameRate.floorToFrame(Ticks(t)));
    });
    vl->addWidget(scrubBar_);
    // In/Out marks (timeline range, source marks) show on the scrub bar as they change.
    connect(doc_, &Document::rangeChanged, this, [this] { updateTimecode(playback_->position()); });
    connect(doc_, &Document::assetsChanged, this, [this] { updateTimecode(playback_->position()); });
    vl->addWidget(transport);

    // Left: media browser and effects browser as tabs. Centre: optional scopes + viewer.
    auto* leftTabs = new QTabWidget;
    leftTabs_ = leftTabs;
    leftTabs->setObjectName("browserTabs");
    leftTabs->setDocumentMode(true);
    leftTabs->addTab(browser_, tr("Media"));
    leftTabs->addTab(effects_, tr("Effects"));
    leftTabs->addTab(ai_, tr("AI"));
    auto* centre = new QSplitter(Qt::Horizontal);
    centre_ = centre;
    centre->addWidget(scopes_);
    centre->addWidget(viewerPanel);
    centre->setStretchFactor(0, 2);
    centre->setStretchFactor(1, 5);
    hsplit_ = new QSplitter(Qt::Horizontal);
    hsplit_->addWidget(leftTabs);
    hsplit_->addWidget(centre);
    hsplit_->addWidget(inspector_);
    // Final Cut Pro proportions: browser and inspector about a quarter each, viewer between.
    hsplit_->setStretchFactor(0, 0);
    hsplit_->setStretchFactor(1, 1);
    hsplit_->setStretchFactor(2, 0);
    hsplit_->setSizes({kBrowserWidth, 820, kInspectorWidth});

    // Timeline with its own toolbar.
    auto* timelinePanel = new QWidget;
    auto* tv = new QVBoxLayout(timelinePanel);
    tv->setContentsMargins(0, 0, 0, 0);
    tv->setSpacing(0);
    auto* tbar = new QToolBar;
    tbar->setObjectName("timelineToolbar");
    tv->addWidget(tbar);
    tv->addWidget(timeline_, 1);

    vsplit_ = new QSplitter(Qt::Vertical);
    vsplit_->addWidget(hsplit_);
    vsplit_->addWidget(timelinePanel);
    // Top row about 55 %, timeline about 45 % of the height (the timeline is where editing
    // happens; a viewer filling the window wastes it).
    vsplit_->setStretchFactor(0, 11);
    vsplit_->setStretchFactor(1, 9);
    setCentralWidget(vsplit_);
    resize(1500, 920);
    vsplit_->setSizes({500, 410});

    QSettings s;
    restoreGeometry(s.value("window/geometry").toByteArray());
    // Panel sizes saved by an older layout are dropped once, so the new proportions apply.
    if (s.value("window/layoutVersion").toInt() >= kLayoutVersion) {
        vsplit_->restoreState(s.value("window/vsplit").toByteArray());
        hsplit_->restoreState(s.value("window/hsplit").toByteArray());
    }
    s.setValue("window/layoutVersion", kLayoutVersion);

    connect(browser_, &MediaBrowser::importRequested, this, &MainWindow::importMedia);
    connect(browser_, &MediaBrowser::assetActivated, this, &MainWindow::showSource);
    auto showStatus = [this](const QString& m) { statusBar()->showMessage(m, 4000); };
    connect(inspector_, &Inspector::statusMessage, this, showStatus);
    connect(effects_, &EffectsBrowser::statusMessage, this, showStatus);
    connect(colorBar_, &ColorBar::statusMessage, this, showStatus);
    connect(ai_, &AiPanel::statusMessage, this, showStatus);
    connect(browser_, &MediaBrowser::createProxiesRequested, this, &MainWindow::createProxyMedia);
    connect(browser_, &MediaBrowser::removeProxiesRequested, this, &MainWindow::removeProxyMedia);

    // Compact background-task indicators (hidden while idle).
    proxyProgress_ = new QProgressBar;
    proxyProgress_->setObjectName("proxyProgress");
    proxyProgress_->setRange(0, 1000);
    proxyProgress_->setMaximumWidth(220);
    statusBar()->addPermanentWidget(proxyProgress_);
    queueProgress_ = new QProgressBar;
    queueProgress_->setObjectName("renderQueueProgress");
    queueProgress_->setRange(0, 1000);
    queueProgress_->setMaximumWidth(240);
    statusBar()->addPermanentWidget(queueProgress_);
    queueButton_ = new QToolButton;
    queueButton_->setObjectName("renderQueueButton");
    queueButton_->setText(tr("Render Queue"));
    queueButton_->setAutoRaise(true);
    queueButton_->setToolTip(tr("Show the Render Queue"));
    connect(queueButton_, &QToolButton::clicked, this, &MainWindow::showRenderQueue);
    statusBar()->addPermanentWidget(queueButton_);
    statusBar()->showMessage(tr("Ready"));
}

void MainWindow::buildActions() {
    auto add = [this](QMenu* m, const QString& text, const QKeySequence& key, auto fn) {
        QAction* a = m->addAction(text);
        if (!key.isEmpty()) a->setShortcut(key);
        a->setShortcutContext(Qt::WindowShortcut);
        connect(a, &QAction::triggered, this, fn);
        addAction(a);
        return a;
    };

    QMenu* file = menuBar()->addMenu(tr("&File"));
    add(file, tr("&New Project"), QKeySequence::New, [this] { newProject(); });
    add(file, tr("&Open Project…"), QKeySequence::Open, [this] { openProject(); });
    file->addSeparator();
    add(file, tr("&Save"), QKeySequence::Save, [this] { save(); });
    add(file, tr("Save &As…"), QKeySequence("Ctrl+Shift+S"), [this] { saveAs(); });
    file->addSeparator();
    add(file, tr("&Import Media…"), QKeySequence("Ctrl+I"), [this] { importMedia(); });
    add(file, tr("&Export…"), QKeySequence("Ctrl+E"), [this] { exportMovie(); });
    file->addSeparator();
    // Proxy media: half-resolution copies for smoother preview (export uses the originals).
    add(file, tr("Create Proxy Media"), QKeySequence(), [this] { createProxyMedia(); })
        ->setToolTip(tr("Create proxy media for the clips selected in the browser (in the background)"));
    add(file, tr("Remove Proxy Media"), QKeySequence(), [this] { removeProxyMedia(); });
    cancelProxiesAct_ = add(file, tr("Cancel Proxy Creation"), QKeySequence(), [this] { proxies_->cancelAll(); });
    file->addSeparator();
    add(file, tr("Import FCPXML…"), QKeySequence(), [this] { importFcpxml(); });
    add(file, tr("Export FCPXML…"), QKeySequence(), [this] { exportFcpxml(); });
    add(file, tr("Import Captions (SRT)…"), QKeySequence(), [this] { importSrt(); });
    add(file, tr("Export Captions (SRT)…"), QKeySequence(), [this] { exportSrt(); });
    file->addSeparator();
    add(file, tr("Sequence Settings…"), QKeySequence(), [this] { sequenceSettings(); });
    file->addSeparator();
    add(file, tr("&Quit"), QKeySequence::Quit, [this] { close(); });

    QMenu* edit = menuBar()->addMenu(tr("&Edit"));
    undoAct_ = add(edit, tr("&Undo"), QKeySequence::Undo, [this] { doc_->undo(); });
    redoAct_ = add(edit, tr("&Redo"), QKeySequence("Ctrl+Shift+Z"), [this] { doc_->redo(); });
    edit->addSeparator();
    cutAct_ = add(edit, tr("Cu&t"), QKeySequence::Cut, [this] {
        if (copySelection()) deleteSelection(0);
    });
    copyAct_ = add(edit, tr("&Copy"), QKeySequence::Copy, [this] { copySelection(); });
    pasteAct_ = add(edit, tr("&Paste"), QKeySequence::Paste, [this] { paste(false); });
    pasteConnectedAct_ = add(edit, tr("Paste as Connected Clip"), QKeySequence("Alt+V"), [this] { paste(true); });
    edit->addSeparator();
    QAction* del = add(edit, tr("&Delete"), QKeySequence(Qt::Key_Delete), [this] { deleteSelection(0); });
    deleteAct_ = del;
    del->setShortcuts({QKeySequence(Qt::Key_Delete), QKeySequence(Qt::Key_Backspace)});
    add(edit, tr("Replace with &Gap"), QKeySequence("Shift+Del"), [this] { deleteSelection(1); });
    add(edit, tr("Delete, Keep Connected Clips"), QKeySequence("Alt+Del"), [this] { deleteSelection(2); });
    add(edit, tr("Duplicate"), QKeySequence(), [this] {
        for (ObjectId id : std::vector<ObjectId>(doc_->selection().begin(), doc_->selection().end())) report(doc_->edit(tr("Duplicate"), [id](Timeline& t) { return t.duplicateAfter(id); }));
    });
    edit->addSeparator();
    add(edit, tr("Add Title"), QKeySequence("Ctrl+Shift+T"), [this] { addTitle(); });
    edit->addSeparator();
    add(edit, tr("Customize Shortcuts…"), QKeySequence("Ctrl+Alt+K"), [this] { showShortcuts(); });
    edit->addSeparator();
    add(edit, tr("Select &All"), QKeySequence::SelectAll, [this] {
        std::set<ObjectId> ids;
        for (const auto& pc : layoutSequence(doc_->sequence()))
            if (!pc.clip->isStoryline()) ids.insert(pc.clip->id);
        doc_->setSelection(ids);
    });

    QMenu* clip = menuBar()->addMenu(tr("&Clip"));
    add(clip, tr("Append to Storyline"), QKeySequence(Qt::Key_E), [this] { sourceEdit(0); });
    add(clip, tr("Insert"), QKeySequence(Qt::Key_W), [this] { sourceEdit(1); });
    add(clip, tr("Connect"), QKeySequence(Qt::Key_Q), [this] { sourceEdit(2); });
    add(clip, tr("Overwrite"), QKeySequence(Qt::Key_D), [this] { sourceEdit(3); });
    add(clip, tr("Insert Gap"), QKeySequence("Alt+W"), [this] {
        Ticks at = editTime();
        report(doc_->edit(tr("Insert Gap"), [at](Timeline& t) { return t.insertGap(at, 3 * kTicksPerSecond); }));
    });
    clip->addSeparator();
    add(clip, tr("Blade"), QKeySequence("Ctrl+B"), [this] {
        Ticks at = editTime();
        report(doc_->edit(tr("Blade"), [at](Timeline& t) { return t.blade(at); }));
    });
    add(clip, tr("Blade All"), QKeySequence("Ctrl+Shift+B"), [this] {
        Ticks at = editTime();
        report(doc_->edit(tr("Blade All"), [at](Timeline& t) { return t.bladeAll(at); }));
    });
    add(clip, tr("Join Through Edit"), QKeySequence(), [this] {
        if (doc_->selection().size() != 1) return statusBar()->showMessage(tr("Select the left clip of a through edit"), 3000);
        ObjectId id = *doc_->selection().begin();
        report(doc_->edit(tr("Join Clips"), [id](Timeline& t) { return t.joinThroughEdit(id); }));
    });
    clip->addSeparator();
    add(clip, tr("Create Storyline"), QKeySequence("Ctrl+G"), [this] {
        std::vector<ObjectId> ids(doc_->selection().begin(), doc_->selection().end());
        report(doc_->edit(tr("Create Storyline"), [&](Timeline& t) { return t.createStoryline(ids); }));
    });
    // One command for both kinds of container (FCP: Break Apart Clip Items).
    add(clip, tr("Break Apart Clip Items"), QKeySequence("Ctrl+Shift+G"), [this] {
        for (ObjectId id : std::vector<ObjectId>(doc_->selection().begin(), doc_->selection().end()))
            report(doc_->edit(tr("Break Apart"), [id](Timeline& t) { return t.breakApart(id); }));
    });
    clip->addSeparator();
    compoundAct_ = add(clip, tr("New Compound Clip"), QKeySequence("Alt+G"), [this] { newCompoundClip(); });
    add(clip, tr("Open Compound Clip"), QKeySequence(), [this] {
        ObjectId id = clipUnderPlayhead();
        if (!doc_->openCompound(id)) statusBar()->showMessage(tr("Select a compound clip to open"), 3000);
    });
    add(clip, tr("Back to Parent Timeline"), QKeySequence("Ctrl+["), [this] { doc_->closeCompound(); });
    add(clip, tr("Reference New Parent Clip"), QKeySequence(), [this] {
        for (ObjectId id : std::vector<ObjectId>(doc_->selection().begin(), doc_->selection().end()))
            report(doc_->edit(tr("Reference New Parent Clip"), [id](Timeline& t) { return t.referenceNewParentClip(id); }));
    });
    clip->addSeparator();
    add(clip, tr("New Multicam Clip…"), QKeySequence(), [this] { newMulticamFromBrowser(); })
        ->setToolTip(tr("Synchronise the clips selected in the browser as the angles of one multicam clip"));
    {
        // FCP: 1-9 cut and switch at the playhead, Option-1-9 switch without a cut.
        QMenu* mc = clip->addMenu(tr("Multicam"));
        for (int i = 0; i < 9; ++i)
            add(mc, tr("Cut and Switch to Angle %1").arg(i + 1), QKeySequence(Qt::Key(Qt::Key_1 + i)), [this, i] { switchToAngle(i, true); });
        mc->addSeparator();
        for (int i = 0; i < 9; ++i)
            add(mc, tr("Switch to Angle %1").arg(i + 1), QKeySequence(QString("Alt+%1").arg(i + 1)), [this, i] { switchToAngle(i, false); });
    }
    clip->addSeparator();
    add(clip, tr("Lift from Storyline"), QKeySequence("Ctrl+Alt+Up"), [this] {
        std::vector<ObjectId> ids(doc_->selection().begin(), doc_->selection().end());
        report(doc_->edit(tr("Lift from Storyline"), [&](Timeline& t) { return t.liftFromStoryline(ids); }));
    });
    add(clip, tr("Overwrite to Primary Storyline"), QKeySequence("Ctrl+Alt+Down"), [this] {
        for (ObjectId id : std::vector<ObjectId>(doc_->selection().begin(), doc_->selection().end()))
            report(doc_->edit(tr("Overwrite to Primary"), [id](Timeline& t) { return t.overwriteToPrimary(id); }));
    });
    enableAct_ = add(clip, tr("Enable/Disable Clip"), QKeySequence(Qt::Key_V), [this] { toggleClipsEnabled(); });
    detachAudioAct_ = add(clip, tr("Detach Audio"), QKeySequence("Ctrl+Alt+S"), [this] {
        for (ObjectId id : std::vector<ObjectId>(doc_->selection().begin(), doc_->selection().end()))
            report(doc_->edit(tr("Detach Audio"), [id](Timeline& t) { return t.detachAudio(id); }));
    });
    clip->addSeparator();
    dissolveAct_ = add(clip, tr("Add Cross Dissolve"), QKeySequence("Ctrl+T"), [this] { addCrossDissolve(); });
    add(clip, tr("Fade Audio In/Out"), QKeySequence(), [this] { fadeAudio(); });
    QMenu* retime = retimeMenu_ = clip->addMenu(tr("Retime"));
    add(retime, tr("Normal Speed (100%)"), QKeySequence("Shift+N"), [this] { retimeSelection({1, 1}, tr("Normal Speed")); });
    add(retime, tr("Slow 50%"), QKeySequence(), [this] { retimeSelection({1, 2}, tr("Slow 50%")); });
    add(retime, tr("Fast 200%"), QKeySequence(), [this] { retimeSelection({2, 1}, tr("Fast 200%")); });
    add(retime, tr("Reverse Clip"), QKeySequence(), [this] { retimeSelection({-1, 1}, tr("Reverse Clip")); });
    add(retime, tr("Freeze Frame"), QKeySequence(), [this] { retimeSelection({0, 1}, tr("Freeze Frame")); });
    retime->addSeparator();
    add(retime, tr("Blade Speed"), QKeySequence("Shift+B"), [this] { bladeSpeed(); })
        ->setToolTip(tr("Splits the clip's speed into two segments at the playhead (set each one's speed in the Inspector)"));
    add(retime, tr("Speed Ramp to 0%"), QKeySequence(), [this] { speedRampSelection({0, 1}, tr("Speed Ramp to 0%")); });
    add(retime, tr("Speed Ramp to 50%"), QKeySequence(), [this] { speedRampSelection({1, 2}, tr("Speed Ramp to 50%")); });
    add(retime, tr("Speed Ramp to 200%"), QKeySequence(), [this] { speedRampSelection({2, 1}, tr("Speed Ramp to 200%")); });
    retime->addSeparator();
    preservePitchAct_ = add(retime, tr("Preserve Pitch"), QKeySequence(),
                            [this] { setPreservePitchSelection(preservePitchAct_->isChecked()); });
    preservePitchAct_->setCheckable(true);
    preservePitchAct_->setChecked(true);
    preservePitchAct_->setToolTip(tr("Retimed audio keeps its pitch (time-stretched); off: the pitch follows the speed"));
    connect(retime, &QMenu::aboutToShow, this, &MainWindow::updatePreservePitchAction);
    clip->addSeparator();
    add(clip, tr("Trim Start to Playhead"), QKeySequence("Alt+["), [this] { trimToPlayhead(true); });
    add(clip, tr("Trim End to Playhead"), QKeySequence("Alt+]"), [this] { trimToPlayhead(false); });
    add(clip, tr("Nudge Left"), QKeySequence(Qt::Key_Comma), [this] { nudge(-1); });
    add(clip, tr("Nudge Right"), QKeySequence(Qt::Key_Period), [this] { nudge(1); });
    add(clip, tr("Nudge Left 10 Frames"), QKeySequence("Shift+,"), [this] { nudge(-10); });
    add(clip, tr("Nudge Right 10 Frames"), QKeySequence("Shift+."), [this] { nudge(10); });
    clip->addSeparator();
    add(clip, tr("Change Duration…"), QKeySequence("Ctrl+D"), [this] { changeDuration(); });
    add(clip, tr("Extend Edit to Playhead"), QKeySequence("Shift+X"), [this] { extendToPlayhead(); });
    add(clip, tr("Reveal in Browser"), QKeySequence("Shift+F"), [this] {
        ObjectId id = clipUnderPlayhead();
        for (const auto& pc : layoutSequence(doc_->sequence()))
            if (pc.clip->id == id && pc.clip->kind == ClipKind::Media) {
                setPanelVisible(leftTabs_, browserAct_, true);
                leftTabs_->setCurrentWidget(browser_);
                if (!browser_->revealAsset(pc.clip->assetId)) statusBar()->showMessage(tr("The clip's media is not in the browser"), 3000);
                return;
            }
        statusBar()->showMessage(tr("Select a media clip"), 3000);
    });
    add(clip, tr("Add Marker"), QKeySequence(Qt::Key_M), [this] {
        Ticks at = editTime();
        report(doc_->edit(tr("Add Marker"), [at](Timeline& t) { return t.addMarker(at, "Marker"); }));
    });

    QMenu* mark = menuBar()->addMenu(tr("&Mark"));
    add(mark, tr("Set Range Start"), QKeySequence(Qt::Key_I), [this] { markIn(true); });
    add(mark, tr("Set Range End"), QKeySequence(Qt::Key_O), [this] { markIn(false); });
    add(mark, tr("Select Clip Range"), QKeySequence(Qt::Key_X), [this] { markClipRange(); });
    add(mark, tr("Clear Range"), QKeySequence("Alt+X"), [this] {
        if (sourceAsset_) doc_->setAssetRange(sourceAsset_, {0, 0});
        else doc_->setTimelineRange({0, 0});
    });
    mark->addSeparator();
    add(mark, tr("Show Timeline in Viewer"), QKeySequence("Ctrl+1"), [this] { showTimeline(); });

    QMenu* play = menuBar()->addMenu(tr("&Playback"));
    add(play, tr("Play/Pause"), QKeySequence(Qt::Key_Space), [this] { playback_->togglePlay(); });
    add(play, tr("Play Reverse (J: faster)"), QKeySequence(Qt::Key_J), [this] { playback_->shuttle(-1); });
    add(play, tr("Play Forward (L: faster)"), QKeySequence(Qt::Key_L), [this] { playback_->shuttle(1); });
    add(play, tr("Stop"), QKeySequence(Qt::Key_K), [this] { playback_->pause(); });
    play->addSeparator();
    add(play, tr("Previous Frame"), QKeySequence(Qt::Key_Left), [this] { stepFrames(-1); });
    add(play, tr("Next Frame"), QKeySequence(Qt::Key_Right), [this] { stepFrames(1); });
    add(play, tr("Back 10 Frames"), QKeySequence("Shift+Left"), [this] { stepFrames(-10); });
    add(play, tr("Forward 10 Frames"), QKeySequence("Shift+Right"), [this] { stepFrames(10); });
    add(play, tr("Previous Edit"), QKeySequence(Qt::Key_Up), [this] { jumpEdit(-1); });
    add(play, tr("Next Edit"), QKeySequence(Qt::Key_Down), [this] { jumpEdit(1); });
    add(play, tr("Go to Start"), QKeySequence(Qt::Key_Home), [this] { playback_->seek(0); });
    add(play, tr("Go to End"), QKeySequence(Qt::Key_End), [this] {
        playback_->seek(doc_->sequence().format.frameRate.floorToFrame(std::max<Ticks>(0, sequenceDuration(doc_->sequence()) - 1)));
    });

    QMenu* view = menuBar()->addMenu(tr("&View"));
    add(view, tr("Zoom In"), QKeySequence("Ctrl+="), [this] { timeline_->zoomIn(); });
    add(view, tr("Zoom Out"), QKeySequence("Ctrl+-"), [this] { timeline_->zoomOut(); });
    add(view, tr("Zoom to Fit"), QKeySequence("Shift+Z"), [this] { timeline_->zoomToFit(true); });
    snapAct_ = add(view, tr("Snapping"), QKeySequence(Qt::Key_N), [this] { timeline_->setSnapping(snapAct_->isChecked()); });
    snapAct_->setCheckable(true);
    snapAct_->setChecked(true);
    skimAct_ = add(view, tr("Skimming"), QKeySequence(Qt::Key_S), [] {});
    skimAct_->setCheckable(true);
    skimAct_->setChecked(true);
    connect(skimAct_, &QAction::toggled, timeline_, &TimelineWidget::setSkimming);
    // Interface motion (Motion.h): timeline glides, fades and smooth zoom/scroll. Persisted.
    QAction* motionAct = add(view, tr("Interface Animations"), QKeySequence(), [] {});
    motionAct->setCheckable(true);
    motionAct->setChecked(motion::userEnabled());
    motionAct->setToolTip(tr("Animate timeline edits, zooming and scrolling (macOS: also off while Reduce Motion is on)"));
    connect(motionAct, &QAction::toggled, this, [this](bool on) {
        motion::setUserEnabled(on);
        QSettings().setValue(motion::kSettingsKey, on);
        if (!on) timeline_->finishAnimations();
    });
    {
        // Interface language (Language.h). The English word stays visible so a user who picked an
        // unfamiliar language can find the way back.
        QMenu* lang = languageMenu_ = view->addMenu(i18n::current() == QLatin1String("en") ? tr("Language")
                                                                          : tr("Language") + QStringLiteral(" (Language)"));
        lang->setObjectName("languageMenu");
        auto* g = new QActionGroup(this);
        const QString active = i18n::current();
        for (const QString& code : i18n::languages()) {
            QAction* a = lang->addAction(i18n::nativeName(code));
            a->setCheckable(true);
            a->setChecked(code == active);
            a->setData(code);
            g->addAction(a);
            connect(a, &QAction::triggered, this, [this, code] { chooseLanguage(code); });
        }
    }
    view->addSeparator();
    transformAct_ = add(view, tr("Transform"), QKeySequence("Shift+T"), [this] { transformBtn_->setChecked(transformAct_->isChecked()); });
    transformAct_->setCheckable(true);
    colorBarAct_ = add(view, tr("Color Adjustments"), QKeySequence("Ctrl+6"), [this] { setColorBarVisible(colorBarAct_->isChecked()); });
    colorBarAct_->setCheckable(true);
    colorBarAct_->setChecked(colorBar_->isVisibleTo(colorBar_->parentWidget()));
    scopesAct_ = add(view, tr("Video Scopes"), QKeySequence("Ctrl+7"), [this] { scopes_->setVisible(scopesAct_->isChecked()); });
    scopesAct_->setCheckable(true);
    scopesAct_->setChecked(false);
    browserAct_ = add(view, tr("Browser"), QKeySequence(), [this] { setPanelVisible(leftTabs_, browserAct_, browserAct_->isChecked()); });
    inspectorAct_ = add(view, tr("Inspector"), QKeySequence("Ctrl+4"),
                        [this] { setPanelVisible(inspector_, inspectorAct_, inspectorAct_->isChecked()); });
    metersAct_ = add(view, tr("Audio Meters"), QKeySequence(), [this] { setPanelVisible(meter_, metersAct_, metersAct_->isChecked()); });
    for (QAction* a : {browserAct_, inspectorAct_, metersAct_}) {
        a->setCheckable(true);
        a->setChecked(true);
    }
    view->addSeparator();
    {
        QMenu* media = view->addMenu(tr("Preview Media"));
        auto* g = new QActionGroup(this);
        proxyOriginalAct_ = add(media, tr("Original Media"), QKeySequence(), [this] { setProxyPreview(false); });
        proxyMediaAct_ = add(media, tr("Proxy Media"), QKeySequence(), [this] { setProxyPreview(true); });
        proxyMediaAct_->setToolTip(tr("Preview from proxy media where it exists; missing proxies show the original"));
        for (QAction* a : {proxyOriginalAct_, proxyMediaAct_}) {
            a->setCheckable(true);
            g->addAction(a);
        }
        proxyOriginalAct_->setChecked(true);
    }
    add(view, tr("Render Queue"), QKeySequence("Ctrl+9"), [this] { showRenderQueue(); });
    add(view, tr("Angle Viewer"), QKeySequence("Ctrl+Shift+7"), [this] { showAngleViewer(); });

    QMenu* tools = menuBar()->addMenu(tr("&Tools"));
    auto* group = new QActionGroup(this);
    selectToolAct_ = add(tools, tr("Select Tool"), QKeySequence(Qt::Key_A), [this] { timeline_->setTool(EditTool::Select); });
    trimToolAct_ = add(tools, tr("Trim (roll, slip, Alt-drag slide)"), QKeySequence(Qt::Key_T), [this] { timeline_->setTool(EditTool::Trim); });
    bladeToolAct_ = add(tools, tr("Blade Tool"), QKeySequence(Qt::Key_B), [this] { timeline_->setTool(EditTool::Blade); });
    rangeToolAct_ = add(tools, tr("Range Tool"), QKeySequence(Qt::Key_R), [this] { timeline_->setTool(EditTool::Range); });
    for (QAction* a : {selectToolAct_, trimToolAct_, bladeToolAct_, rangeToolAct_}) {
        a->setCheckable(true);
        group->addAction(a);
    }
    selectToolAct_->setChecked(true);
    connect(timeline_, &TimelineWidget::toolChanged, this, [this](EditTool t) {
        (t == EditTool::Select ? selectToolAct_ : t == EditTool::Trim ? trimToolAct_ : t == EditTool::Blade ? bladeToolAct_ : rangeToolAct_)->setChecked(true);
    });

    view->addSeparator();
    sequencesMenu_ = view->addMenu(tr("Sequences"));
    workspacesMenu_ = view->addMenu(tr("Workspaces"));
    workspacesMenu_->setObjectName("workspacesMenu");

    // AI: on-device assistants. Each item runs the same code as the AI panel's buttons.
    QMenu* aiMenu = menuBar()->addMenu(tr("A&I"));
    aiMenu->setToolTipsVisible(true);
    add(aiMenu, tr("Remove Silence…"), QKeySequence(), [this] { ai_->removeSilence(); });
    add(aiMenu, tr("Split Clip at Scene Changes"), QKeySequence(), [this] { ai_->detectScenes(); });
    add(aiMenu, tr("Measure Loudness"), QKeySequence(), [this] { ai_->measureLoudness(); });
    add(aiMenu, tr("Normalize Loudness"), QKeySequence(), [this] { ai_->normalizeLoudness(); });
    add(aiMenu, tr("Create Short…"), QKeySequence(), [this] { ai_->createShort(); });
    aiMenu->addSeparator();
    QAction* capAct = add(aiMenu, tr("Add Captions from Speech"), QKeySequence(), [this] { ai_->addCaptions(); });
    QAction* transAct = add(aiMenu, tr("Add English Captions (Translate Speech)"), QKeySequence(), [this] { ai_->addCaptions({}, true); });
    QAction* fillAct = add(aiMenu, tr("Remove Filler Words…"), QKeySequence(), [this] { ai_->removeFillers(); });
    aiMenu->addSeparator();
    add(aiMenu, tr("Show AI Panel"), QKeySequence(), [this] { showAiPanel(); });
    connect(aiMenu, &QMenu::aboutToShow, this, [this, capAct, transAct, fillAct] {
        QString why;
        const bool ok = ai_->speechReady(&why);
        for (QAction* a : {capAct, transAct, fillAct}) {
            a->setEnabled(ok);
            a->setToolTip(why);
        }
    });

    QMenu* help = menuBar()->addMenu(tr("&Help"));
    add(help, tr("About Chan"), QKeySequence(), [this] {
        QMessageBox::about(this, tr("About Chan"),
                           tr("<b>Chan</b> %1<br>Cross-platform professional video editor.<br><br>%2<br>Qt %3")
                               .arg(QApplication::applicationVersion(), QString::fromStdString(ffmpegVersionString()), qVersion()));
    });

    // Every menu command is customizable (Edit > Customize Shortcuts); dynamic menus
    // (sequences, workspaces, rebuilt at run time) and the language choice are not listed.
    for (QAction* m : menuBar()->actions())
        if (m->menu()) shortcuts_->registerMenu(m->menu(), {sequencesMenu_, workspacesMenu_, languageMenu_});
    shortcuts_->loadSettings();
    rebuildWorkspacesMenu();

    // Timeline toolbar
    auto* tbar = findChild<QToolBar*>("timelineToolbar");
    tbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    tbar->setIconSize(QSize(16, 16));
    auto decorate = [](QAction* a, icons::Id id, const QString& tip) {
        a->setIcon(icons::icon(id));
        a->setToolTip(tip);
    };
    decorate(selectToolAct_, icons::Id::SelectTool, tr("Select tool (A)"));
    decorate(trimToolAct_, icons::Id::TrimTool, tr("Trim tool: roll edit points, slip clips, Alt-drag to slide (T)"));
    decorate(bladeToolAct_, icons::Id::BladeTool, tr("Blade tool (B)"));
    decorate(rangeToolAct_, icons::Id::RangeTool, tr("Range selection tool (R)"));
    decorate(snapAct_, icons::Id::Snapping, tr("Snapping (N)"));
    tbar->addAction(selectToolAct_);
    tbar->addAction(trimToolAct_);
    tbar->addAction(bladeToolAct_);
    tbar->addAction(rangeToolAct_);
    tbar->addSeparator();
    // Compound clip navigation: back button and the path of opened compound clips.
    compoundBack_ = new QToolButton;
    compoundBack_->setObjectName("compoundBack");
    compoundBack_->setText(QStringLiteral("\u2190 ") + tr("Back"));
    compoundBack_->setToolButtonStyle(Qt::ToolButtonTextOnly);
    compoundBack_->setToolTip(tr("Return to the parent timeline (Ctrl+[)"));
    connect(compoundBack_, &QToolButton::clicked, this, [this] { doc_->closeCompound(); });
    breadcrumb_ = new QLabel;
    breadcrumb_->setObjectName("breadcrumb");
    breadcrumb_->setStyleSheet("color: #d8d8de; padding: 0 6px;");  // compound clip path
    compoundBackAct_ = tbar->addWidget(compoundBack_);
    breadcrumbAct_ = tbar->addWidget(breadcrumb_);
    tbar->addSeparator();
    sequenceCombo_ = new QComboBox;
    sequenceCombo_->setObjectName("sequenceCombo");
    sequenceCombo_->setToolTip(tr("Sequence shown in the timeline"));
    sequenceCombo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    tbar->addWidget(sequenceCombo_);
    connect(sequenceCombo_, &QComboBox::activated, this, [this](int i) { switchSequence(i); });
    // Final Cut Pro's timeline bar: tools on the left, the sequence and its duration in the
    // middle, skimming / snapping and the zoom slider on the right.
    auto spacer = [] {
        auto* w = new QWidget;
        w->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        return w;
    };
    tbar->addWidget(spacer());
    timelineInfo_ = new QLabel;
    timelineInfo_->setObjectName("timelineInfo");
    timelineInfo_->setStyleSheet("color: #b4b4bc;");
    tbar->addWidget(timelineInfo_);
    tbar->addWidget(spacer());
    decorate(skimAct_, icons::Id::Skimming, tr("Skimming (S)"));
    tbar->addAction(skimAct_);
    tbar->addAction(snapAct_);
    tbar->addSeparator();
    QAction* zo = tbar->addAction(icons::icon(icons::Id::ZoomOut), tr("Zoom Out"));
    zo->setToolTip(tr("Zoom out (Ctrl+-)"));
    connect(zo, &QAction::triggered, timeline_, &TimelineWidget::zoomOut);
    zoomSlider_ = new QSlider(Qt::Horizontal);
    zoomSlider_->setObjectName("timelineZoom");
    zoomSlider_->setRange(0, 1000);
    zoomSlider_->setFixedWidth(120);
    zoomSlider_->setToolTip(tr("Timeline zoom"));
    tbar->addWidget(zoomSlider_);
    QAction* zi = tbar->addAction(icons::icon(icons::Id::ZoomIn), tr("Zoom In"));
    zi->setToolTip(tr("Zoom in (Ctrl+=)"));
    connect(zi, &QAction::triggered, timeline_, &TimelineWidget::zoomIn);
    QAction* zf = tbar->addAction(icons::icon(icons::Id::ZoomFit), tr("Fit"));
    zf->setToolTip(tr("Zoom to fit (Shift+Z)"));
    connect(zf, &QAction::triggered, timeline_, &TimelineWidget::zoomToFit);
    // The slider is logarithmic over the timeline's zoom range and follows every zoom change.
    const double lmin = std::log(TimelineWidget::kMinZoom), lmax = std::log(TimelineWidget::kMaxZoom);
    auto syncZoom = [this, lmin, lmax](double px) {
        QSignalBlocker b(zoomSlider_);
        zoomSlider_->setValue(int(std::lround((std::log(px) - lmin) / (lmax - lmin) * 1000.0)));
    };
    connect(timeline_, &TimelineWidget::zoomChanged, this, syncZoom);
    connect(zoomSlider_, &QSlider::valueChanged, this, [this, lmin, lmax](int v) {
        timeline_->setZoom(std::exp(lmin + (lmax - lmin) * v / 1000.0));
    });
    syncZoom(timeline_->pixelsPerSecond());
    connect(doc_, &Document::sequencesChanged, this, [this] {
        navPlayheads_.clear();
        rebuildSequenceUi();
        updateBreadcrumb();
        playback_->seek(0);
        timeline_->zoomToFit();
    });
    connect(doc_, &Document::navigationChanged, this, [this] {
        // Entering a compound clip starts at its beginning; returning restores the parent's
        // playhead.
        if (sourceAsset_) showTimeline();
        playback_->pause();
        const size_t depth = doc_->compoundPath().size();
        Ticks t = 0;
        if (depth > navPlayheads_.size()) {
            navPlayheads_.push_back(playback_->position());
        } else {
            while (navPlayheads_.size() > depth) {
                t = navPlayheads_.back();
                navPlayheads_.pop_back();
            }
        }
        updateBreadcrumb();
        timeline_->zoomToFit();
        playback_->seek(t);
    });
    connect(timeline_, &TimelineWidget::contextMenuRequested, this, &MainWindow::showTimelineMenu);
    // Drag an effect onto a clip (or a transition onto a clip: the edit after it; a title
    // anywhere: connected at the drop point), like Final Cut Pro.
    connect(timeline_, &TimelineWidget::effectDropped, this, [this](const QString& item, qint64 clipId, qint64 t) {
        const int colon = item.indexOf(':');
        if (colon < 0) return;
        const auto page = EffectsBrowser::Page(item.left(colon).toInt());
        if (page == EffectsBrowser::TitlesPage) playback_->seek(Ticks(t));
        else if (clipId) doc_->setSelection({ObjectId(clipId)});
        else return;
        if (effects_->selectItem(page, item.mid(colon + 1))) effects_->applyCurrent();
    });
    connect(timeline_, &TimelineWidget::compoundOpenRequested, this, [this](qint64 id) {
        if (!doc_->openCompound(ObjectId(id))) statusBar()->showMessage(tr("Not a compound clip"), 3000);
    });
    updateBreadcrumb();
    connect(ai_, &AiPanel::sequenceAdded, this, [this] { statusBar()->showMessage(tr("New sequence added"), 4000); });
    rebuildSequenceUi();
}

void MainWindow::rebuildSequenceUi() {
    const auto& seqs = doc_->project().sequences;
    const int cur = int(doc_->sequenceIndex());
    sequenceCombo_->blockSignals(true);
    sequenceCombo_->clear();
    for (const auto& s : seqs)
        sequenceCombo_->addItem(QString("%1  (%2×%3)").arg(QString::fromStdString(s.name)).arg(s.format.width).arg(s.format.height));
    sequenceCombo_->setCurrentIndex(cur);
    sequenceCombo_->blockSignals(false);
    sequenceCombo_->setVisible(seqs.size() > 1);
    sequencesMenu_->clear();
    for (int i = 0; i < int(seqs.size()); ++i) {
        QAction* a = sequencesMenu_->addAction(QString::fromStdString(seqs[size_t(i)].name));
        a->setCheckable(true);
        a->setChecked(i == cur);
        connect(a, &QAction::triggered, this, [this, i] { switchSequence(i); });
    }
    sequencesMenu_->addSeparator();
    QAction* del = sequencesMenu_->addAction(tr("Delete Current Sequence…"));
    del->setEnabled(seqs.size() > 1);
    connect(del, &QAction::triggered, this, &MainWindow::deleteSequence);
}

void MainWindow::updateBreadcrumb() {
    const bool in = doc_->inCompound();
    compoundBackAct_->setVisible(in);
    breadcrumbAct_->setVisible(in);
    breadcrumb_->setText(doc_->breadcrumb().join(QStringLiteral("  \u203A  ")));
}

void MainWindow::newCompoundClip() {
    std::vector<ObjectId> ids(doc_->selection().begin(), doc_->selection().end());
    if (ids.empty()) return statusBar()->showMessage(tr("Select clips to put in a compound clip"), 3000);
    const std::string name = tr("Compound Clip %1").arg(doc_->project().compounds.size() + 1).toStdString();
    ObjectId made = 0;
    EditResult r = doc_->edit(tr("New Compound Clip"), [&](Timeline& t) { return t.createCompound(ids, name, &made); });
    report(r);
    if (r && made) doc_->setSelection({made});
}

void MainWindow::switchSequence(int index) {
    if (index < 0 || size_t(index) == doc_->sequenceIndex()) return;
    if (sourceAsset_) showTimeline();
    playback_->pause();
    doc_->setActiveSequence(size_t(index));
}

void MainWindow::deleteSequence() {
    if (doc_->project().sequences.size() < 2) return;
    const QString name = QString::fromStdString(doc_->sequence().name);
    if (QMessageBox::question(this, tr("Delete Sequence"),
                              tr("Delete the sequence \"%1\"? This cannot be undone.").arg(name)) != QMessageBox::Yes)
        return;
    playback_->pause();
    doc_->removeSequence(doc_->sequenceIndex());
}

void MainWindow::showAiPanel() {
    leftTabs_->setCurrentWidget(ai_);
}

// ---------------------------------------------------------------------------------

void MainWindow::updateTitle() {
    QString name = doc_->filePath().isEmpty() ? tr("Untitled Project") : QFileInfo(doc_->filePath()).completeBaseName();
    setWindowTitle(QString("%1%2 — Chan").arg(name, doc_->isDirty() ? "*" : ""));
    setWindowModified(doc_->isDirty());
    updateViewerTitle();
}

void MainWindow::setColorBarVisible(bool on) {
    colorBar_->setVisible(on);
    if (on) colorBar_->refresh();
    QSettings().setValue("view/colorBar", on);
    QSignalBlocker b1(colorBtn_);
    colorBtn_->setChecked(on);
    if (colorBarAct_) colorBarAct_->setChecked(on);
}

void MainWindow::updateTransformBox() {
    if (!viewer_ || !transformBtn_) return;
    QRectF box;
    double rotation = 0;
    // The selected clip under the playhead, when its transform is not keyframed (keyframed
    // values are edited in the Inspector) and it has a picture.
    if (transformBtn_->isChecked() && !sourceAsset_ && doc_->selection().size() == 1) {
        const auto& seq = doc_->sequence();
        const Ticks t = playback_->position();
        for (const auto& pc : layoutSequence(seq)) {
            const Clip& c = *pc.clip;
            if (!doc_->selection().count(c.id) || !pc.range.contains(t) || c.isGap() || c.isStoryline()) continue;
            const auto& k = c.settings.keyframes;
            if (k.count(prop::kScale) || k.count(prop::kPositionX) || k.count(prop::kPositionY) || k.count(prop::kRotation)) break;
            double fw = 1, fh = 1;  // the picture's size before scaling, in frame units
            if (c.kind == ClipKind::Media) {
                const Asset* a = doc_->project().findAsset(c.assetId);
                if (!a || !a->info.hasVideo || a->info.width <= 0 || a->info.height <= 0) break;
                double w = a->info.width * a->info.sampleAspect.toDouble(), h = a->info.height;
                if (a->info.rotation == 90 || a->info.rotation == 270) std::swap(w, h);
                const double fit = std::min(seq.format.width / w, seq.format.height / h);
                fw = w * fit / seq.format.width;
                fh = h * fit / seq.format.height;
            }
            const ClipSettings& st = c.settings;
            const double cx = 0.5 + st.positionX, cy = 0.5 - st.positionY;
            box = QRectF(cx - fw * st.scale / 2, cy - fh * st.scale / 2, fw * st.scale, fh * st.scale);
            rotation = st.rotationDeg;
            break;
        }
    }
    viewer_->setTransformBox(box, rotation);
}

void MainWindow::updateViewerTitle() {
    if (!viewerTitle_) return;
    const Asset* a = sourceAsset_ ? doc_->project().findAsset(sourceAsset_) : nullptr;
    viewerTitle_->setText(a ? QString::fromStdString(a->name) : QString::fromStdString(doc_->sequence().name));
    viewerTitle_->setToolTip(a ? tr("Source clip (Ctrl+1 returns to the timeline)") : tr("Timeline"));
}

void MainWindow::updateActions() {
    undoAct_->setEnabled(doc_->canUndo());
    redoAct_->setEnabled(doc_->canRedo());
    undoAct_->setText(doc_->canUndo() ? tr("&Undo %1").arg(doc_->undoLabel()) : tr("&Undo"));
    redoAct_->setText(doc_->canRedo() ? tr("&Redo %1").arg(doc_->redoLabel()) : tr("&Redo"));
    updatePreservePitchAction();
}

void MainWindow::updateTimecode(Ticks t) {
    const auto& seq = doc_->sequence();
    timecode_->setText(QString::fromStdString(formatTimecode(t, seq.format.frameRate)));
    const QString total = QString::fromStdString(formatTimecode(sequenceDuration(seq), seq.format.frameRate));
    durationLabel_->setText(" / " + total);
    if (scrubBar_) {
        // The scrub bar spans what the viewer shows: the source clip, or the timeline.
        const Asset* src = sourceAsset_ ? doc_->project().findAsset(sourceAsset_) : nullptr;
        if (src) {
            scrubBar_->setDuration(src->info.isStill ? 5 * kTicksPerSecond : src->info.duration);
            scrubBar_->setRange(src->marked);
        } else {
            scrubBar_->setDuration(sequenceDuration(seq));
            scrubBar_->setRange(doc_->timelineRange());
        }
        scrubBar_->setPosition(t);
    }
    if (timelineInfo_) {
        const QString info = QString::fromStdString(seq.name) + QStringLiteral("   ") + total;
        if (timelineInfo_->text() != info) timelineInfo_->setText(info);
    }
}

bool MainWindow::setPreviewQuality(double factor) {
    for (int i = 0; i < quality_->count(); ++i)
        if (std::abs(quality_->itemData(i).toDouble() - factor) < 1e-6) {
            quality_->setCurrentIndex(i);
            applyPreviewQuality();
            return true;
        }
    return false;
}

void MainWindow::applyPreviewQuality() {
    double q = quality_->currentData().toDouble();
    playback_->setPreviewSize(int(viewerPixels_.width() * q), int(viewerPixels_.height() * q));
}

void MainWindow::report(const EditResult& r) {
    if (!r) statusBar()->showMessage(i18n::errorText(r.error), 4000);
}

// ---------------------------------------------------------------------------------
// File handling
// ---------------------------------------------------------------------------------

bool MainWindow::maybeSave() {
    if (!doc_->isDirty()) return true;
    auto b = QMessageBox::warning(this, tr("Unsaved Changes"), tr("Save changes to this project before closing it?"),
                                  QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (b == QMessageBox::Cancel) return false;
    if (b == QMessageBox::Save) return save();
    return true;
}

void MainWindow::newProject() {
    if (!maybeSave()) return;
    playback_->pause();
    QFile::remove(autosavePath());
    cache_->clear();
    releaseEffectCaches();
    doc_->newProject();
    playback_->seek(0);
}

void MainWindow::openProject() {
    if (!maybeSave()) return;
    QString f = QFileDialog::getOpenFileName(this, tr("Open Project"), QSettings().value("lastDir").toString(),
                                             tr("Chan Project (*.vela)"));
    if (!f.isEmpty()) openFile(f);
}

bool MainWindow::openFile(const QString& path) {
    playback_->pause();
    QString err;
    cache_->clear();
    releaseEffectCaches();
    if (!doc_->open(path, &err)) {
        QMessageBox::critical(this, tr("Cannot Open Project"), err);
        return false;
    }
    QSettings().setValue("lastDir", QFileInfo(path).absolutePath());
    int offline = 0;
    for (const auto& [id, a] : doc_->project().assets) offline += a.online ? 0 : 1;
    if (offline) {
        const QString msg = tr("%1 media file(s) could not be found. They are shown in red and render as black.").arg(offline);
        if (qApp->property("vela.nonInteractive").toBool()) statusBar()->showMessage(msg);  // automation: never block
        else QMessageBox::warning(this, tr("Missing Media"), msg);
    }
    // Effects of plug-ins that are not installed here render as no effect: say so (non-blocking).
    if (const auto missing = unknownVideoEffectTypes(doc_->project()); !missing.empty()) {
        QStringList names;
        for (const auto& t : missing) names << QString::fromStdString(t);
        const QString msg = tr("This project uses effects that are not installed (%1); they are rendered without them.")
                                .arg(names.join(", "));
        qWarning("%s", qPrintable(msg));
        statusBar()->showMessage(msg, 15000);
    }
    playback_->seek(0);
    timeline_->zoomToFit();
    return true;
}

bool MainWindow::save() {
    if (doc_->filePath().isEmpty()) return saveAs();
    QString err;
    if (!doc_->save(&err)) {
        QMessageBox::critical(this, tr("Save Failed"), err);
        return false;
    }
    QFile::remove(autosavePath());
    statusBar()->showMessage(tr("Saved"), 2000);
    return true;
}

bool MainWindow::saveAs() {
    QString f = QFileDialog::getSaveFileName(this, tr("Save Project"),
                                             QSettings().value("lastDir").toString() + "/Untitled.vela",
                                             tr("Chan Project (*.vela)"));
    if (f.isEmpty()) return false;
    if (!f.endsWith(".vela", Qt::CaseInsensitive)) f += ".vela";
    QString err;
    if (!doc_->saveAs(f, &err)) {
        QMessageBox::critical(this, tr("Save Failed"), err);
        return false;
    }
    QSettings().setValue("lastDir", QFileInfo(f).absolutePath());
    QFile::remove(autosavePath());
    return true;
}

void MainWindow::importMedia() {
    QStringList files = QFileDialog::getOpenFileNames(this, tr("Import Media"), QSettings().value("mediaDir").toString(),
                                                      tr(kMediaFilter));
    if (files.isEmpty()) return;
    QSettings().setValue("mediaDir", QFileInfo(files.first()).absolutePath());
    importPaths(files);
}

void MainWindow::importPaths(const QStringList& paths) {
    QStringList errors;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    auto ids = doc_->importFiles(paths, &errors);
    QApplication::restoreOverrideCursor();
    if (!errors.isEmpty())
        QMessageBox::warning(this, tr("Import"), tr("Some files could not be imported:\n\n%1").arg(errors.join("\n")));
    statusBar()->showMessage(tr("Imported %1 file(s)").arg(ids.size()), 3000);
}

void MainWindow::exportMovie() {
    if (doc_->sequence().primary.empty()) {
        QMessageBox::information(this, tr("Export"), tr("The timeline is empty."));
        return;
    }
    playback_->pause();
    QString base = doc_->filePath().isEmpty() ? QDir::homePath() + "/Untitled"
                                              : QFileInfo(doc_->filePath()).absolutePath() + "/" +
                                                    QFileInfo(doc_->filePath()).completeBaseName();
    ExportDialog dlg(doc_->snapshot(), base + ".mp4", this, doc_->timelineRange());
    if (dlg.exec() != QDialog::Accepted) return;
    if (dlg.addToQueue()) {
        QString err;
        if (!queueExport(dlg.settings(), &err)) QMessageBox::warning(this, tr("Add to Render Queue"), err);
        return;
    }
    QString msg;
    bool ok = ExportDialog::runExport(doc_->snapshot(), dlg.settings(), this, &msg);
    if (ok) statusBar()->showMessage(msg, 8000);
    else QMessageBox::warning(this, tr("Export"), msg);
}

void MainWindow::importFcpxml() {
    if (!maybeSave()) return;
    QString f = QFileDialog::getOpenFileName(this, tr("Import FCPXML"), QSettings().value("lastDir").toString(),
                                             tr("FCPXML (*.fcpxml *.fcpxmld Info.fcpxml)"));
    if (f.isEmpty()) return;
    playback_->pause();
    Project p;
    auto r = importFcpxmlFile(f.toStdString(), p);
    if (!r.ok) {
        QMessageBox::critical(this, tr("Import FCPXML"), i18n::errorText(r.error));
        return;
    }
    // Media info in FCPXML is partial: refresh it from the files that exist.
    for (auto& [id, asset] : p.assets)
        if (asset.online)
            if (auto pr = probeMedia(asset.path); pr.ok) asset.info = pr.info;
    cache_->clear();
    releaseEffectCaches();
    doc_->replaceProject(std::move(p));
    playback_->seek(0);
    timeline_->zoomToFit();
    QStringList notes;
    for (const auto& w : r.warnings) notes << QString::fromStdString(w);
    int offline = 0;
    for (const auto& [id, a] : doc_->project().assets) offline += a.online ? 0 : 1;
    if (offline) notes << tr("%1 media file(s) were not found; relink them from the browser.").arg(offline);
    if (!notes.isEmpty()) QMessageBox::information(this, tr("Import FCPXML"), notes.join("\n"));
}

void MainWindow::exportFcpxml() {
    QString base = doc_->filePath().isEmpty() ? QDir::homePath() + "/Untitled"
                                              : QFileInfo(doc_->filePath()).absolutePath() + "/" +
                                                    QFileInfo(doc_->filePath()).completeBaseName();
    QString f = QFileDialog::getSaveFileName(this, tr("Export FCPXML"), base + ".fcpxml", tr("FCPXML (*.fcpxml)"));
    if (f.isEmpty()) return;
    auto r = exportFcpxmlFile(doc_->project(), doc_->sequence(), f.toStdString());
    if (!r.ok) {
        QMessageBox::critical(this, tr("Export FCPXML"), i18n::errorText(r.error));
        return;
    }
    QStringList notes{tr("FCPXML 1.10 written. Compatibility with Final Cut Pro has not been verified yet.")};
    for (const auto& w : r.warnings) notes << QString::fromStdString(w);
    QMessageBox::information(this, tr("Export FCPXML"), notes.join("\n"));
}

void MainWindow::importSrt() {
    QString f = QFileDialog::getOpenFileName(this, tr("Import Captions"), QSettings().value("lastDir").toString(),
                                             tr("SubRip subtitles (*.srt)"));
    if (f.isEmpty()) return;
    std::vector<Cue> cues;
    std::string err;
    if (!readSrtFile(f.toStdString(), cues, &err)) {
        QMessageBox::warning(this, tr("Import Captions"), QString::fromStdString(err));
        return;
    }
    // Captions go on their own lane above everything else.
    int lane = 1;
    for (const auto& pc : layoutSequence(doc_->sequence())) lane = std::max(lane, pc.lane + 1);
    report(doc_->edit(tr("Import Captions"), [&](Timeline& t) { return addCaptions(t, cues, lane, defaultCaptionStyle()); }));
    statusBar()->showMessage(tr("Imported %1 captions").arg(cues.size()), 4000);
}

void MainWindow::exportSrt() {
    // One SRT per language: with captions in several languages (e.g. original and
    // translated), choose which to export.
    const auto langs = captionLanguages(doc_->sequence());
    if (langs.empty()) {
        QMessageBox::information(this, tr("Export Captions"), tr("The timeline has no caption clips."));
        return;
    }
    std::string lang = langs.front();
    if (langs.size() > 1) {
        QStringList items;
        for (const auto& l : langs) items << (l.empty() ? tr("Captions without a language") : QString::fromStdString(l));
        bool ok = false;
        const QString pick = QInputDialog::getItem(this, tr("Export Captions"), tr("Captions to export:"), items, 0, false, &ok);
        if (!ok) return;
        lang = langs[size_t(std::max<qsizetype>(0, items.indexOf(pick)))];
    }
    auto cues = captionsFromSequence(doc_->sequence(), &lang);
    const QString suggested = QDir::homePath() + "/captions" + (lang.empty() ? QString() : "." + QString::fromStdString(lang)) + ".srt";
    QString f = QFileDialog::getSaveFileName(this, tr("Export Captions"), suggested, tr("SubRip subtitles (*.srt)"));
    if (f.isEmpty()) return;
    std::string err;
    if (!writeSrtFile(f.toStdString(), cues, &err)) QMessageBox::warning(this, tr("Export Captions"), QString::fromStdString(err));
    else statusBar()->showMessage(tr("Exported %1 captions").arg(cues.size()), 4000);
}

void MainWindow::sequenceSettings() {
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Sequence Settings"));
    auto* form = new QFormLayout(&dlg);
    auto* w = new QSpinBox;
    auto* h = new QSpinBox;
    w->setRange(16, 8192);
    h->setRange(16, 8192);
    w->setSingleStep(2);
    h->setSingleStep(2);
    VideoFormat f = doc_->sequence().format;
    w->setValue(f.width);
    h->setValue(f.height);
    auto* rate = new QComboBox;
    const std::vector<std::pair<QString, FrameRate>> rates = {
        {"23.976", {24000, 1001}}, {"24", {24, 1}}, {"25", {25, 1}}, {"29.97", {30000, 1001}}, {"30", {30, 1}},
        {"50", {50, 1}}, {"59.94", {60000, 1001}}, {"60", {60, 1}}};
    for (size_t i = 0; i < rates.size(); ++i) {
        rate->addItem(rates[i].first);
        if (rates[i].second == f.frameRate) rate->setCurrentIndex(int(i));
    }
    bool locked = !doc_->sequence().primary.empty();
    rate->setEnabled(!locked);
    if (locked) rate->setToolTip(tr("The frame rate cannot change once the timeline contains clips"));
    form->addRow(tr("Width"), w);
    form->addRow(tr("Height"), h);
    form->addRow(tr("Frame rate"), rate);
    auto* limiter = new QCheckBox(tr("Master limiter (−1 dBFS)"));
    limiter->setObjectName("masterLimiter");
    limiter->setToolTip(tr("Limits the mixed audio to −1 dBFS instead of hard clipping at 0 dBFS (preview and export)"));
    limiter->setChecked(doc_->sequence().masterLimiter);
    form->addRow(tr("Audio"), limiter);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(bb);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted) return;
    f.width = w->value() & ~1;
    f.height = h->value() & ~1;
    if (!locked) f.frameRate = rates[size_t(rate->currentIndex())].second;
    doc_->setSequenceFormat(f);
    doc_->setMasterLimiter(limiter->isChecked());
}

QString MainWindow::autosavePath() const {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/Autosave";
    QDir().mkpath(dir);
    return dir + "/" + autosaveId_ + ".vela";
}

void MainWindow::autosave() {
    if (!doc_->isDirty() || doc_->isEmpty()) return;
    QString err;
    if (!doc_->saveAutosave(autosavePath(), &err)) statusBar()->showMessage(tr("Autosave failed: %1").arg(err), 5000);
    // Remember which real file the autosave belongs to.
    QSettings().setValue("autosave/" + autosaveId_, doc_->filePath());
}

void MainWindow::checkRecovery() {
    if (qApp->property("vela.nonInteractive").toBool()) return;  // automation: leave autosaves for a real session
    QDir dir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/Autosave");
    auto files = dir.entryInfoList({"*.vela"}, QDir::Files, QDir::Time);
    for (const auto& fi : files) {
        if (fi.completeBaseName() == autosaveId_) continue;
        auto b = QMessageBox::question(this, tr("Recover Project"),
                                       tr("Chan did not shut down normally. Recover unsaved changes from %1?")
                                           .arg(fi.lastModified().toString()),
                                       QMessageBox::Yes | QMessageBox::No | QMessageBox::Discard);
        if (b == QMessageBox::Yes) {
            QString original = QSettings().value("autosave/" + fi.completeBaseName()).toString();
            QString err;
            if (doc_->open(fi.absoluteFilePath(), &err)) {
                // Recovered work stays unsaved; Save writes to the original project file (if any).
                doc_->adoptRecovered(original);
                statusBar()->showMessage(tr("Recovered project — save to keep the changes"), 8000);
            } else {
                QMessageBox::warning(this, tr("Recover Project"), err);
            }
        }
        if (b != QMessageBox::No) {
            QFile::remove(fi.absoluteFilePath());
            QSettings().remove("autosave/" + fi.completeBaseName());
        }
        break;
    }
}

void MainWindow::chooseLanguage(const QString& code) {
    i18n::setPreferred(code);
    if (code == i18n::current() || qApp->property("vela.nonInteractive").toBool()) return;
    // Asked in the chosen language: that is the language the user wants to read.
    auto text = [&](const char* source) { return i18n::translateTo(code, "vela::MainWindow", source); };
    QMessageBox box(QMessageBox::Question, text(QT_TR_NOOP("Change Language")),
                    text(QT_TR_NOOP("The new language is used after Chan restarts.")), QMessageBox::NoButton, this);
    QPushButton* now = box.addButton(text(QT_TR_NOOP("Restart Now")), QMessageBox::AcceptRole);
    box.addButton(text(QT_TR_NOOP("Later")), QMessageBox::RejectRole);
    box.setDefaultButton(now);
    box.exec();
    if (box.clickedButton() != now) return;
    if (!close()) return;  // unsaved changes or exports kept the window open; the choice stays saved
    QStringList args;
    if (!doc_->filePath().isEmpty()) args << doc_->filePath();
    QProcess::startDetached(QCoreApplication::applicationFilePath(), args);
}

void MainWindow::closeEvent(QCloseEvent* e) {
    if (queue_->busy()) {
        // Background exports: cancel them, wait for them, or keep the window open.
        QMessageBox box(QMessageBox::Question, tr("Exports in Progress"),
                        tr("%n export(s) in the Render Queue have not finished.", nullptr, queue_->remaining()),
                        QMessageBox::NoButton, this);
        QPushButton* wait = box.addButton(tr("Wait, Then Quit"), QMessageBox::AcceptRole);
        QPushButton* stop = box.addButton(tr("Cancel Exports and Quit"), QMessageBox::DestructiveRole);
        QPushButton* keep = box.addButton(tr("Keep Working"), QMessageBox::RejectRole);
        box.setDefaultButton(keep);
        box.exec();
        if (box.clickedButton() == wait) {
            QProgressDialog dlg(tr("Waiting for the Render Queue to finish…"), tr("Stop Waiting"), 0, 1000, this);
            dlg.setWindowModality(Qt::WindowModal);
            dlg.setMinimumDuration(0);
            while (queue_->busy() && !dlg.wasCanceled()) {
                const RenderJob* j = queue_->job(queue_->runningId());
                dlg.setValue(j ? int(j->progress * 1000) : 0);
                dlg.setLabelText(tr("Waiting for %n export(s) to finish…", nullptr, queue_->remaining()));
                QApplication::processEvents(QEventLoop::AllEvents, 50);
                QThread::msleep(20);
            }
            if (queue_->busy()) {  // stopped waiting: stay open
                e->ignore();
                return;
            }
        } else if (box.clickedButton() == stop) {
            queue_->cancelAll();
            queue_->waitForIdle(30000);
        } else {
            e->ignore();
            return;
        }
    }
    if (!maybeSave()) {
        e->ignore();
        return;
    }
    proxies_->cancelAll();
    playback_->pause();
    QFile::remove(autosavePath());
    QSettings().remove("autosave/" + autosaveId_);
    e->accept();
}

void MainWindow::dragEnterEvent(QDragEnterEvent* e) {
    if (e->mimeData()->hasUrls()) e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* e) {
    QStringList paths;
    for (const auto& u : e->mimeData()->urls())
        if (u.isLocalFile()) paths << u.toLocalFile();
    if (paths.size() == 1 && paths.first().endsWith(".vela", Qt::CaseInsensitive)) {
        if (maybeSave()) openFile(paths.first());
        return;
    }
    if (!paths.isEmpty()) importPaths(paths);
}

// ---------------------------------------------------------------------------------
// Editing commands
// ---------------------------------------------------------------------------------

void MainWindow::showSource(ObjectId assetId) {
    const Asset* a = doc_->project().findAsset(assetId);
    if (!a || !a->online) return;
    playback_->pause();
    if (!sourceAsset_) timelinePos_ = playback_->position();
    sourceAsset_ = assetId;
    // A throw-away one-clip sequence in the asset's own format: viewer time == source time.
    auto snap = std::make_shared<Snapshot>();
    snap->project = doc_->project();
    snap->projectEpoch = doc_->snapshot()->projectEpoch;
    Sequence s;
    s.id = 0;
    s.format = doc_->sequence().format;
    if (a->info.hasVideo && a->info.frameRate.isExact()) {
        s.format.width = std::max(16, a->info.width & ~1);
        s.format.height = std::max(16, a->info.height & ~1);
        s.format.frameRate = a->info.frameRate;
    }
    Clip c;
    c.id = 1;
    c.kind = ClipKind::Media;
    c.assetId = a->id;
    c.name = a->name;
    c.duration = a->info.isStill ? 5 * kTicksPerSecond : s.format.frameRate.floorToFrame(a->info.duration);
    s.primary.push_back(c);
    snap->project.sequences = {s};
    snap->sequenceIndex = 0;
    playback_->setSnapshot(snap);
    viewer_->setAspect(s.format.width, s.format.height);
    viewer_->setOverlayText({});
    playback_->seek(a->marked.duration > 0 ? a->marked.start : 0);
    statusBar()->showMessage(tr("Source: %1 — I/O mark a range, E/W/Q/D edit it into the timeline, Ctrl+1 returns")
                                 .arg(QString::fromStdString(a->name)));
    updateViewerTitle();
}

void MainWindow::showTimeline() {
    if (!sourceAsset_) return;
    sourceAsset_ = 0;
    playback_->pause();
    playback_->setSnapshot(doc_->snapshot());
    const auto& f = doc_->sequence().format;
    viewer_->setAspect(f.width, f.height);
    playback_->seek(timelinePos_);
    statusBar()->clearMessage();
    updateViewerTitle();
}

void MainWindow::markIn(bool in) {
    if (sourceAsset_) {
        const Asset* a = doc_->project().findAsset(sourceAsset_);
        if (!a) return;
        Ticks t = playback_->position();
        Ticks len = a->info.isStill ? 5 * kTicksPerSecond : a->info.duration;
        TimeRange r = a->marked.duration > 0 ? a->marked : TimeRange{0, len};
        if (in) r = {t, std::max<Ticks>(0, r.end() - t)};
        else r = {std::min(r.start, t), std::max<Ticks>(0, t - std::min(r.start, t))};
        if (r.duration <= 0) r = in ? TimeRange{t, len - t} : TimeRange{0, t};
        doc_->setAssetRange(sourceAsset_, r);
        statusBar()->showMessage(tr("Source range %1 – %2").arg(
            QString::fromStdString(formatTimecode(r.start, a->info.frameRate)),
            QString::fromStdString(formatTimecode(r.end(), a->info.frameRate))), 3000);
        return;
    }
    Ticks t = editTime();
    TimeRange r = doc_->timelineRange();
    if (in) r = (r.duration > 0 && t < r.end()) ? TimeRange{t, r.end() - t} : TimeRange{t, 0};
    else r = (t > r.start) ? TimeRange{r.start, t - r.start} : TimeRange{0, t};
    doc_->setTimelineRange(r);
}

void MainWindow::markClipRange() {
    Ticks t = editTime();
    for (const auto& pc : layoutSequence(doc_->sequence()))
        if (pc.depth == 0 && pc.range.contains(t)) {
            doc_->setTimelineRange(pc.range);
            return;
        }
}

Ticks MainWindow::editTime() const {
    Ticks s = timeline_->skimTime();
    return s >= 0 ? s : playback_->position();
}

void MainWindow::changeDuration() {
    const ObjectId id = clipUnderPlayhead();
    const Clip* clip = nullptr;
    for (const auto& pc : layoutSequence(doc_->sequence()))
        if (pc.clip->id == id && !pc.clip->isStoryline()) clip = pc.clip;
    if (!clip) {
        statusBar()->showMessage(tr("Select a clip"), 3000);
        return;
    }
    const FrameRate rate = doc_->sequence().format.frameRate;
    bool ok = false;
    const QString text = QInputDialog::getText(this, tr("Change Duration"), tr("New duration (timecode or seconds):"), QLineEdit::Normal,
                                               QString::fromStdString(formatTimecode(clip->duration, rate)), &ok)
                             .trimmed();
    if (!ok || text.isEmpty()) return;
    Ticks d = 0;
    bool secondsOk = false;
    const double secs = text.toDouble(&secondsOk);
    if (secondsOk) d = rate.roundToFrame(secondsToTicks(secs));
    else if (!parseTimecode(text.toStdString(), rate, d)) {
        statusBar()->showMessage(tr("Not a duration: %1").arg(text), 4000);
        return;
    }
    if (d < rate.frameDuration()) {
        statusBar()->showMessage(tr("The duration must be at least one frame"), 4000);
        return;
    }
    const Ticks delta = d - clip->duration;  // ripples, like Final Cut Pro's Change Duration
    report(doc_->edit(tr("Change Duration"), [id, delta](Timeline& t) { return t.rippleTrimEnd(id, delta); }));
}

void MainWindow::extendToPlayhead() {
    // The selected clip's nearer edge moves to the playhead (ripple trim), so the clip
    // reaches it: Final Cut Pro's Extend Edit for a selected clip.
    const ObjectId id = clipUnderPlayhead();
    const Ticks t = doc_->sequence().format.frameRate.floorToFrame(editTime());
    for (const auto& pc : layoutSequence(doc_->sequence())) {
        if (pc.clip->id != id || pc.clip->isGap() || pc.clip->isStoryline()) continue;
        if (t > pc.range.end())
            report(doc_->edit(tr("Extend Edit"), [id, d = t - pc.range.end()](Timeline& tl) { return tl.rippleTrimEnd(id, d); }));
        else if (t < pc.range.start)
            report(doc_->edit(tr("Extend Edit"), [id, d = t - pc.range.start](Timeline& tl) { return tl.rippleTrimStart(id, d); }));
        else if (t - pc.range.start < pc.range.end() - t)
            report(doc_->edit(tr("Extend Edit"), [id, d = t - pc.range.start](Timeline& tl) { return tl.rippleTrimStart(id, d); }));
        else
            report(doc_->edit(tr("Extend Edit"), [id, d = t - pc.range.end()](Timeline& tl) { return tl.rippleTrimEnd(id, d); }));
        return;
    }
    statusBar()->showMessage(tr("Select a clip"), 3000);
}

bool MainWindow::copySelection() {
    std::vector<ObjectId> ids(doc_->selection().begin(), doc_->selection().end());
    clipboard_ = ids.empty() ? std::vector<Clip>{} : doc_->timeline().copyClips(ids);
    clipboardEpoch_ = doc_->snapshot()->projectEpoch;
    if (clipboard_.empty()) {
        statusBar()->showMessage(tr("Select clips to copy"), 3000);
        return false;
    }
    statusBar()->showMessage(tr("%n clip(s) copied", nullptr, int(clipboard_.size())), 3000);
    return true;
}

void MainWindow::paste(bool connected) {
    if (clipboard_.empty() || clipboardEpoch_ != doc_->snapshot()->projectEpoch) {
        statusBar()->showMessage(tr("Nothing to paste: copy clips of this project first"), 3000);
        return;
    }
    const Ticks at = editTime();
    std::vector<Clip> clips = clipboard_;
    report(doc_->edit(connected ? tr("Paste as Connected Clip") : tr("Paste"), [&](Timeline& t) {
        return connected ? t.pasteConnected(std::move(clips), at) : t.pasteInsert(std::move(clips), at);
    }));
}

void MainWindow::toggleClipsEnabled() {
    std::vector<ObjectId> ids;
    bool anyEnabled = false;
    std::set<ObjectId> want = doc_->selection();
    if (want.empty())
        if (ObjectId id = clipUnderPlayhead()) want.insert(id);
    for (const auto& pc : layoutSequence(doc_->sequence()))
        if (want.count(pc.clip->id) && !pc.clip->isGap() && !pc.clip->isStoryline()) {
            ids.push_back(pc.clip->id);
            anyEnabled = anyEnabled || pc.clip->settings.enabled;
        }
    if (ids.empty()) return;
    const bool enable = !anyEnabled;  // like Final Cut Pro: any enabled clip -> disable all
    report(doc_->edit(enable ? tr("Enable Clip") : tr("Disable Clip"), [&](Timeline& t) -> EditResult {
        for (ObjectId id : ids) {
            auto pc = t.find(id);
            if (!pc) return EditResult::fail("Clip not found");
            ClipSettings st = pc->clip->settings;
            st.enabled = enable;
            if (EditResult r = t.setClipSettings(id, st); !r) return r;
        }
        return {};
    }));
}

void MainWindow::showTimelineMenu(const QPoint& globalPos, bool onClip) {
    QMenu menu(this);
    if (onClip) {
        menu.addAction(cutAct_);
        menu.addAction(copyAct_);
    }
    menu.addAction(pasteAct_);
    menu.addAction(pasteConnectedAct_);
    if (onClip) {
        menu.addAction(deleteAct_);
        menu.addSeparator();
        menu.addAction(enableAct_);
        menu.addAction(detachAudioAct_);
        menu.addAction(compoundAct_);
        menu.addAction(dissolveAct_);
        menu.addMenu(retimeMenu_);
    }
    const bool canPaste = !clipboard_.empty() && clipboardEpoch_ == doc_->snapshot()->projectEpoch;
    pasteAct_->setEnabled(canPaste);
    pasteConnectedAct_->setEnabled(canPaste);
    menu.exec(globalPos);
    pasteAct_->setEnabled(true);
    pasteConnectedAct_->setEnabled(true);
}

ObjectId MainWindow::clipUnderPlayhead() const {
    if (doc_->selection().size() == 1) return *doc_->selection().begin();
    Ticks t = editTime();
    ObjectId best = 0;
    int bestLane = INT32_MIN;
    for (const auto& pc : layoutSequence(doc_->sequence()))
        if (pc.range.contains(t) && !pc.clip->isGap() && !pc.clip->isStoryline() && pc.lane > bestLane) {
            best = pc.clip->id;
            bestLane = pc.lane;
        }
    return best;
}

void MainWindow::sourceEdit(int kind) {
    auto assets = sourceAsset_ ? std::vector<ObjectId>{sourceAsset_} : browser_->selectedAssets();
    if (sourceAsset_) showTimeline();  // the edit happens in the timeline
    if (assets.empty()) {
        statusBar()->showMessage(tr("Select media in the browser first"), 3000);
        return;
    }
    static const char* labels[] = {"Append", "Insert", "Connect", "Overwrite"};
    Ticks at = editTime();
    const TimeRange range = doc_->timelineRange();
    Ticks endPos = at;
    report(doc_->edit(tr(labels[kind]), [&](Timeline& tl) -> EditResult {
        for (ObjectId aid : assets) {
            const Asset* a = doc_->project().findAsset(aid);
            if (!a) continue;
            // Source range: browser In/Out if marked, else the whole clip.
            Ticks len = a->info.isStill ? 5 * kTicksPerSecond : a->info.duration;
            TimeRange src = a->marked.duration > 0 ? a->marked : TimeRange{0, len};
            Ticks dur = src.duration;
            // 3-point edit: a timeline range sets position and duration (single clip only).
            if (kind != 0 && range.duration > 0 && assets.size() == 1) {
                at = range.start;
                dur = a->info.isStill ? range.duration : std::min(range.duration, len - src.start);
            }
            Clip c = tl.makeMediaClip(*a, src.start, dur);
            Ticks d = c.duration;
            EditResult r;
            switch (kind) {
                case 0: r = tl.append(std::move(c)); break;
                case 1: r = tl.insert(std::move(c), at); break;
                case 2: r = tl.connect(std::move(c), at, a->info.hasVideo ? 1 : -1); break;
                default: r = tl.overwrite(std::move(c), at); break;
            }
            if (!r) return r;
            at += d;
        }
        endPos = at;
        return {};
    }));
    if (kind == 1 || kind == 3) playback_->seek(endPos);  // playhead moves to the end of the edit
}

void MainWindow::deleteSelection(int mode) {
    std::vector<ObjectId> ids(doc_->selection().begin(), doc_->selection().end());
    TimeRange range = doc_->timelineRange();
    if (mode == 0 && range.duration > 0) {  // range selection takes precedence: ripple-delete the range
        report(doc_->edit(tr("Delete Range"), [&](Timeline& t) { return t.removeRange(range); }));
        doc_->setTimelineRange({0, 0});
        return;
    }
    if (ids.empty()) return;
    if (mode == 0) report(doc_->edit(tr("Delete"), [&](Timeline& t) { return t.remove(ids); }));
    else if (mode == 1) report(doc_->edit(tr("Replace with Gap"), [&](Timeline& t) { return t.replaceWithGap(ids); }));
    else
        report(doc_->edit(tr("Delete"), [&](Timeline& t) -> EditResult {
            for (ObjectId id : ids)
                if (auto r = t.removeKeepConnected(id); !r) return r;
            return {};
        }));
}

void MainWindow::trimToPlayhead(bool start) {
    ObjectId id = clipUnderPlayhead();
    if (!id) return;
    Ticks t = editTime();
    report(doc_->edit(start ? tr("Trim Start") : tr("Trim End"), [&](Timeline& tl) -> EditResult {
        auto pc = tl.find(id);
        if (!pc || !pc->range.contains(t)) return EditResult::fail("The playhead must be inside the clip");
        return start ? tl.rippleTrimStart(id, t - pc->range.start) : tl.rippleTrimEnd(id, t - pc->range.end());
    }));
}

void MainWindow::nudge(int frames) {
    if (doc_->selection().empty()) return;
    Ticks d = doc_->sequence().format.frameRate.frameDuration() * frames;
    std::vector<ObjectId> ids(doc_->selection().begin(), doc_->selection().end());
    report(doc_->edit(tr("Nudge"), [&](Timeline& tl) -> EditResult {
        for (ObjectId id : ids) {
            auto pc = tl.find(id);
            if (!pc) continue;
            if (pc->depth == 0) return EditResult::fail("Primary storyline clips are moved by dragging (magnetic)");
            if (auto r = tl.moveConnected(id, pc->range.start + d, pc->lane); !r) return r;
        }
        return {};
    }));
}

void MainWindow::stepFrames(int frames) {
    if (playback_->isPlaying()) playback_->pause();
    const FrameRate r = doc_->sequence().format.frameRate;
    int64_t f = r.ticksToFrame(playback_->position()) + frames;
    playback_->seek(r.frameToTicks(std::max<int64_t>(0, f)));
}

std::vector<ObjectId> MainWindow::commandTargets() const {
    if (!doc_->selection().empty()) return {doc_->selection().begin(), doc_->selection().end()};
    if (ObjectId id = clipUnderPlayhead()) return {id};
    return {};
}

void MainWindow::addCrossDissolve() {
    ObjectId left = transitionTarget(*doc_, editTime());
    QString note;
    EditResult r = applyTransition(*doc_, left, kTicksPerSecond, "cross-dissolve", &note);
    if (!r) report(r);
    else statusBar()->showMessage(note.isEmpty() ? tr("Added Cross Dissolve") : note, 4000);
}

void MainWindow::retimeSelection(Rational speed, const QString& label) {
    std::vector<ObjectId> ids;
    for (ObjectId id : commandTargets()) {
        auto pc = doc_->timeline().find(id);
        if (pc && pc->clip->kind == ClipKind::Media) ids.push_back(id);
    }
    if (ids.empty()) return statusBar()->showMessage(tr("Select a media clip to retime"), 3000);
    report(doc_->edit(label, [&](Timeline& tl) -> EditResult {
        for (ObjectId id : ids)
            if (auto r = tl.setSpeed(id, speed); !r) return r;
        return {};
    }));
}

void MainWindow::speedRampSelection(Rational target, const QString& label) {
    std::vector<ObjectId> ids;
    for (ObjectId id : commandTargets()) {
        auto pc = doc_->timeline().find(id);
        if (pc && pc->clip->kind == ClipKind::Media) ids.push_back(id);
    }
    if (ids.empty()) return statusBar()->showMessage(tr("Select a media clip to ramp"), 3000);
    report(doc_->edit(label, [&](Timeline& tl) -> EditResult {
        for (ObjectId id : ids)
            if (auto r = tl.speedRampTo(id, target); !r) return r;
        return {};
    }));
}

void MainWindow::setPreservePitchSelection(bool on) {
    std::vector<ObjectId> ids;
    for (ObjectId id : commandTargets()) {
        auto pc = doc_->timeline().find(id);
        if (pc && pc->clip->kind == ClipKind::Media) ids.push_back(id);
    }
    if (ids.empty()) {
        updatePreservePitchAction();
        return statusBar()->showMessage(tr("Select a media clip to change Preserve Pitch"), 3000);
    }
    report(doc_->edit(on ? tr("Preserve Pitch On") : tr("Preserve Pitch Off"), [&](Timeline& tl) -> EditResult {
        for (ObjectId id : ids)
            if (auto r = tl.setPreservePitch(id, on); !r) return r;
        return {};
    }));
    updatePreservePitchAction();
}

// Checked when every targeted media clip preserves pitch (the default when none is targeted).
void MainWindow::updatePreservePitchAction() {
    if (!preservePitchAct_) return;
    bool any = false, all = true;
    for (ObjectId id : commandTargets()) {
        auto pc = doc_->timeline().find(id);
        if (!pc || pc->clip->kind != ClipKind::Media) continue;
        any = true;
        all = all && pc->clip->preservePitch;
    }
    preservePitchAct_->setChecked(!any || all);
}

void MainWindow::bladeSpeed() {
    const Ticks t = editTime();
    ObjectId id = 0;
    Ticks local = 0;
    for (const auto& pc : layoutSequence(doc_->sequence()))
        if (pc.clip->kind == ClipKind::Media && pc.range.contains(t) &&
            (id == 0 || doc_->selection().count(pc.clip->id))) {
            id = pc.clip->id;
            local = pc.clip->start + (t - pc.range.start);
        }
    if (!id) return statusBar()->showMessage(tr("Move the playhead over a media clip to blade its speed"), 3000);
    report(doc_->edit(tr("Blade Speed"), [&](Timeline& tl) { return tl.addSpeedSegment(id, local); }));
}

// ---------------------------------------------------------------------------------
// Multicam
// ---------------------------------------------------------------------------------

ObjectId MainWindow::multicamAt(Ticks t) const {
    ObjectId best = 0;
    int bestLane = INT32_MAX;
    for (const auto& pc : layoutSequence(doc_->sequence())) {
        if (!pc.clip->isMulticam() || !pc.range.contains(t)) continue;
        if (doc_->selection().count(pc.clip->id)) return pc.clip->id;
        if (std::abs(pc.lane) < bestLane) {
            best = pc.clip->id;
            bestLane = std::abs(pc.lane);
        }
    }
    return best;
}

bool MainWindow::newMulticamClip(const std::vector<ObjectId>& assetIds, MulticamSync sync, const QString& name,
                                 QString* message) {
    auto fail = [&](const QString& m) {
        if (message) *message = m;
        statusBar()->showMessage(m, 6000);
        return false;
    };
    if (sourceAsset_) showTimeline();
    std::vector<Asset> assets;  // copies: the sync worker reads them
    for (ObjectId id : assetIds)
        if (const Asset* a = doc_->project().findAsset(id); a && !a->info.isStill && a->info.duration > 0) assets.push_back(*a);
    if (assets.size() < 2) return fail(tr("Select two or more video or audio clips in the browser for a multicam clip"));
    if (assets.size() > 16) return fail(tr("A multicam clip can have at most 16 angles"));
    std::vector<const Asset*> ptrs;
    for (const auto& a : assets) ptrs.push_back(&a);
    SyncResult sr;
    if (sync == MulticamSync::ClipStart) {
        sr.ok = true;
        sr.offsets.assign(assets.size(), 0);
    } else if (sync == MulticamSync::Timecode) {
        // B-035: assets imported before start timecodes were probed (projects saved by older
        // builds) have none recorded: read it from the file now.
        for (auto& a : assets)
            if (a.info.timecode.empty() && a.online)
                if (auto pr = probeMedia(a.path); pr.ok) a.info.timecode = pr.info.timecode;
        sr = syncByTimecode(ptrs);
    } else {
        // B-037: Cancel wins even if the worker had already finished the last angle.
        if (!runWithProgress(this, tr("Synchronising angles by audio…"), [&](const std::function<bool(double)>& p) {
                sr = syncByAudio(ptrs, SyncOptions{}, p);
                return sr.ok;
            }) && sr.ok) {
            sr.ok = false;
            sr.cancelled = true;
        }
    }
    if (!sr.ok)
        return fail(sr.cancelled || sr.error.empty() ? tr("Multicam synchronisation cancelled")
                                                     : tr("Cannot synchronise the angles: %1").arg(i18n::errorText(sr.error)));
    std::vector<ObjectId> ids;
    for (const auto& a : assets) ids.push_back(a.id);
    Multicam def = buildMulticam(doc_->project(), ids, sr.offsets, name.toStdString(), doc_->project().nextId);
    const size_t angles = def.angles.size();
    ObjectId made = 0;
    const Ticks at = editTime();
    EditResult r = doc_->edit(tr("New Multicam Clip"), [&](Timeline& t) { return t.createMulticam(def, at, &made); });
    if (!r) return fail(i18n::errorText(r.error));
    if (made) doc_->setSelection({made});
    QString msg = tr("Created multicam clip \"%1\" with %2 angles").arg(name).arg(angles);
    QStringList notes;
    for (const auto& n : sr.notes) notes << QString::fromStdString(n);
    if (!notes.isEmpty()) msg += " — " + notes.join("; ");
    if (message) *message = msg;
    statusBar()->showMessage(msg, 8000);
    updateAngleViewer();
    return true;
}

void MainWindow::newMulticamFromBrowser() {
    const auto ids = browser_->selectedAssets();
    std::vector<const Asset*> usable;
    for (ObjectId id : ids)
        if (const Asset* a = doc_->project().findAsset(id); a && !a->info.isStill && a->info.duration > 0) usable.push_back(a);
    if (usable.size() < 2) return statusBar()->showMessage(tr("Select two or more video or audio clips in the browser"), 4000);
    QDialog dlg(this);
    dlg.setWindowTitle(tr("New Multicam Clip"));
    auto* form = new QFormLayout(&dlg);
    auto* name = new QLineEdit(tr("Multicam Clip %1").arg(doc_->project().multicams.size() + 1));
    auto* sync = new QComboBox;
    sync->addItem(tr("Audio (waveform match)"), int(MulticamSync::Audio));
    sync->addItem(tr("Start timecode"), int(MulticamSync::Timecode));
    sync->addItem(tr("Start of clips"), int(MulticamSync::ClipStart));
    bool allAudio = true;
    QStringList names;
    for (size_t i = 0; i < usable.size(); ++i) {
        allAudio = allAudio && usable[i]->info.hasAudio;
        names << QString("%1  %2").arg(i + 1).arg(QString::fromStdString(usable[i]->name));
    }
    if (!allAudio) sync->setCurrentIndex(2);
    auto* list = new QLabel(names.join("\n"));
    form->addRow(tr("Name"), name);
    form->addRow(tr("Synchronise by"), sync);
    form->addRow(tr("Angles"), list);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(bb);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted) return;
    std::vector<ObjectId> assetIds;
    for (const Asset* a : usable) assetIds.push_back(a->id);
    QString msg;
    if (!newMulticamClip(assetIds, MulticamSync(sync->currentData().toInt()), name->text().trimmed(), &msg))
        QMessageBox::warning(this, tr("New Multicam Clip"), msg);
}

bool MainWindow::switchToAngle(int index, bool cut) {
    if (sourceAsset_) return false;
    // B-034: while playing, cut at the frame the user sees (the smoothed clock runs up to a
    // frame ahead of it, and rounding it could land on the next frame or past the clip end).
    const Ticks t = playback_->isPlaying() ? playback_->presentedTime() : editTime();
    const ObjectId id = multicamAt(t);
    if (!id) {
        statusBar()->showMessage(tr("Move the playhead over a multicam clip to switch angles"), 3000);
        return false;
    }
    const Multicam* def = nullptr;
    for (const auto& pc : layoutSequence(doc_->sequence()))
        if (pc.clip->id == id) def = doc_->project().findMulticam(pc.clip->multicamId);
    if (!def || index < 0 || index >= int(def->angles.size())) {
        statusBar()->showMessage(tr("This multicam clip has %n angle(s)", nullptr, def ? int(def->angles.size()) : 0), 3000);
        return false;
    }
    const ObjectId angle = def->angles[size_t(index)].id;
    const QString angleName = QString::fromStdString(def->angles[size_t(index)].name);
    const AngleSwitch which = angleViewer_ ? angleViewer_->switchMode() : AngleSwitch::Both;
    EditResult r = doc_->edit(cut ? tr("Cut and Switch Angle") : tr("Switch Angle"), [&](Timeline& tl) {
        return cut ? tl.cutAndSwitchAngle(id, t, angle, which) : tl.switchAngle(id, angle, which);
    });
    report(r);
    if (r) statusBar()->showMessage(tr("Angle %1: %2").arg(index + 1).arg(angleName), 2000);
    return r.ok;
}

AngleViewer* MainWindow::angleViewer() {
    if (!angleViewer_) {
        angleViewer_ = new AngleViewer(doc_, this);
        connect(angleViewer_, &AngleViewer::angleActivated, this, [this](int i, bool cut) { switchToAngle(i, cut); });
        connect(angleViewer_, &AngleViewer::playPauseRequested, playback_, [this] { playback_->togglePlay(); });
        connect(playback_, &PlaybackEngine::playingChanged, angleViewer_, &AngleViewer::setPlaying);
        angleViewer_->setPlaying(playback_->isPlaying());
    }
    return angleViewer_;
}

void MainWindow::showAngleViewer() {
    AngleViewer* v = angleViewer();
    v->show();
    v->raise();
    updateAngleViewer();
}

void MainWindow::updateAngleViewer() {
    if (!angleViewer_ || !angleViewer_->isVisible() || sourceAsset_) return;
    const Ticks t = playback_->presentedTime();  // the frame on screen (B-034), not the clock ahead of it
    angleViewer_->setTarget(multicamAt(t), t);
}

void MainWindow::addTitle() {
    if (sourceAsset_) showTimeline();
    report(addTitleClip(*doc_, editTime(), titlePresets().front().second));
}

void MainWindow::fadeAudio() {
    std::vector<ObjectId> ids;
    for (ObjectId id : commandTargets()) {
        auto pc = doc_->timeline().find(id);
        if (!pc || pc->clip->kind != ClipKind::Media) continue;
        const Asset* a = doc_->project().findAsset(pc->clip->assetId);
        if (a && a->info.hasAudio && pc->clip->settings.audioEnabled) ids.push_back(id);
    }
    if (ids.empty()) return statusBar()->showMessage(tr("Select a clip with audio"), 3000);
    const FrameRate rate = doc_->sequence().format.frameRate;
    report(doc_->edit(tr("Fade Audio"), [&](Timeline& tl) -> EditResult {
        for (ObjectId id : ids) {
            auto pc = tl.find(id);
            if (!pc) continue;
            ClipSettings s = pc->clip->settings;
            const Ticks f = std::min(rate.roundToFrame(kTicksPerSecond / 2), pc->clip->duration / 2);
            s.fadeIn = s.fadeOut = f;
            if (auto r = tl.setClipSettings(id, s); !r) return r;
        }
        return {};
    }));
}

void MainWindow::jumpEdit(int dir) {
    Ticks t = playback_->position();
    std::vector<Ticks> pts;
    for (const auto& pc : layoutSequence(doc_->sequence())) {
        pts.push_back(pc.range.start);
        pts.push_back(pc.range.end());
    }
    std::sort(pts.begin(), pts.end());
    if (dir > 0) {
        auto it = std::upper_bound(pts.begin(), pts.end(), t);
        if (it != pts.end()) playback_->seek(*it);
    } else {
        auto it = std::lower_bound(pts.begin(), pts.end(), t);
        if (it != pts.begin()) playback_->seek(*std::prev(it));
    }
}

// ---------------------------------------------------------------------------------
// Proxy media, render queue, panels, workspaces, shortcuts
// ---------------------------------------------------------------------------------

void MainWindow::createProxyMedia() {
    const auto ids = browser_->selectedAssets();
    if (ids.empty()) return statusBar()->showMessage(tr("Select clips in the browser to create proxy media for"), 4000);
    QString note;
    const int n = proxies_->createProxies(ids, &note);
    QString msg = n ? tr("Creating proxy media for %n clip(s) in the background", nullptr, n) : tr("No proxy media to create");
    if (!note.isEmpty()) msg += "  —  " + note;
    statusBar()->showMessage(msg, 6000);
}

void MainWindow::removeProxyMedia() {
    const auto ids = browser_->selectedAssets();
    if (ids.empty()) return statusBar()->showMessage(tr("Select clips in the browser first"), 4000);
    const int n = proxies_->removeProxies(ids);
    statusBar()->showMessage(n ? tr("Removed proxy media of %n clip(s)", nullptr, n) : tr("The selected clips have no proxy media"), 4000);
}

void MainWindow::updateBackgroundStatus() {
    const bool proxyBusy = proxies_->busy();
    proxyProgress_->setVisible(proxyBusy);
    cancelProxiesAct_->setEnabled(proxyBusy);
    if (proxyBusy) {
        proxyProgress_->setValue(int(proxies_->currentProgress() * 1000));
        proxyProgress_->setFormat(tr("Proxy %p%"));
        proxyProgress_->setToolTip(tr("Creating proxy media: %1 (%2 done, %3 left)")
                                       .arg(proxies_->currentName())
                                       .arg(proxies_->finishedInBatch())
                                       .arg(proxies_->pendingJobs()));
    }
    const int remaining = queue_->remaining();
    queueProgress_->setVisible(remaining > 0);
    if (remaining > 0) {
        const RenderJob* j = queue_->job(queue_->runningId());
        queueProgress_->setValue(j ? int(j->progress * 1000) : 0);
        queueProgress_->setFormat(tr("Rendering %p% (%1 left)").arg(remaining));
        QString tip = j ? tr("%1 → %2").arg(j->name, QString::fromStdString(j->settings.path)) : QString();
        if (j && j->eta >= 0) tip += tr("\nAbout %1 s remaining").arg(int(j->eta + 0.5));
        queueProgress_->setToolTip(tip);
    }
    queueButton_->setVisible(!queue_->jobs().empty());
}

int MainWindow::queueExport(const ExportSettings& s, QString* error) {
    QString name = QString::fromStdString(doc_->rootSequence().name);
    if (doc_->inCompound()) name = doc_->breadcrumb().join(QStringLiteral(" \u203A "));
    const int id = queue_->add(name, doc_->snapshot(), s, error);
    if (!id) return 0;
    showRenderQueue();
    queuePanel_->selectJob(id);
    statusBar()->showMessage(tr("Added to the Render Queue: %1").arg(QDir::toNativeSeparators(QString::fromStdString(s.path))), 5000);
    return id;
}

void MainWindow::showRenderQueue() {
    if (!queuePanel_) queuePanel_ = new RenderQueuePanel(queue_, this);
    queuePanel_->show();
    queuePanel_->raise();
    queuePanel_->activateWindow();
}

void MainWindow::setProxyPreview(bool on) {
    playback_->setUseProxies(on);
    proxyCombo_->setCurrentIndex(on ? 1 : 0);
    (on ? proxyMediaAct_ : proxyOriginalAct_)->setChecked(true);
    QSettings().setValue("view/proxyPreview", on);
    if (!on) return;
    int with = 0;
    for (const auto& [id, a] : doc_->project().assets) with += a.proxyPath.empty() ? 0 : 1;
    if (!with)
        statusBar()->showMessage(tr("No proxy media yet: the original media is shown (File > Create Proxy Media)"), 5000);
}

bool MainWindow::proxyPreview() const { return playback_->useProxies(); }

void MainWindow::setPanelVisible(QWidget* panel, QAction* act, bool on) {
    panel->setVisible(on);
    act->setChecked(on);
}

QStringList MainWindow::workspaceNames() const {
    QStringList names;
    for (const auto& w : builtInWorkspaces()) names << w.name;
    for (const auto& w : userWorkspaces()) names << w.name;
    return names;
}

void MainWindow::applyLayout(const WorkspaceLayout& w) {
    setPanelVisible(leftTabs_, browserAct_, w.browser);
    setPanelVisible(inspector_, inspectorAct_, w.inspector);
    setPanelVisible(scopes_, scopesAct_, w.scopes);
    setPanelVisible(meter_, metersAct_, w.meters);
    leftTabs_->setCurrentIndex(std::clamp(w.browserTab, 0, leftTabs_->count() - 1));
    if (w.builtIn) {
        // Proportions of the current size, so built-ins fit any window.
        auto scale = [](QSplitter* sp, const QList<int>& ratio) {
            if (ratio.size() != sp->count()) return;
            int total = 0;
            for (int v : sp->sizes()) total += v;
            if (total <= 0) total = sp->orientation() == Qt::Horizontal ? sp->width() : sp->height();
            int sum = 0;
            for (int r : ratio) sum += r;
            QList<int> sizes;
            for (int r : ratio) sizes << (sum > 0 ? total * r / sum : 0);
            sp->setSizes(sizes);
        };
        scale(hsplit_, w.hRatio);
        scale(vsplit_, w.vRatio);
        scale(centre_, w.cRatio);
    } else {
        if (!w.hsplit.isEmpty()) hsplit_->restoreState(w.hsplit);
        if (!w.vsplit.isEmpty()) vsplit_->restoreState(w.vsplit);
        if (!w.centre.isEmpty()) centre_->restoreState(w.centre);
    }
}

bool MainWindow::applyWorkspace(const QString& name) {
    for (const auto& w : builtInWorkspaces())
        if (w.name == name) {
            applyLayout(w);
            currentWorkspace_ = name;
            rebuildWorkspacesMenu();
            return true;
        }
    for (const auto& w : userWorkspaces())
        if (w.name == name) {
            applyLayout(w);
            currentWorkspace_ = name;
            rebuildWorkspacesMenu();
            return true;
        }
    return false;
}

bool MainWindow::saveWorkspace(const QString& name, QString* error) {
    WorkspaceLayout w;
    w.name = name.trimmed();
    w.browser = browserAct_->isChecked();
    w.inspector = inspectorAct_->isChecked();
    w.scopes = scopesAct_->isChecked();
    w.meters = metersAct_->isChecked();
    w.browserTab = leftTabs_->currentIndex();
    w.hsplit = hsplit_->saveState();
    w.vsplit = vsplit_->saveState();
    w.centre = centre_->saveState();
    if (!saveUserWorkspace(w, error)) return false;
    currentWorkspace_ = w.name;
    rebuildWorkspacesMenu();
    return true;
}

bool MainWindow::removeWorkspace(const QString& name) {
    if (!removeUserWorkspace(name)) return false;
    if (currentWorkspace_ == name) currentWorkspace_.clear();
    rebuildWorkspacesMenu();
    return true;
}

void MainWindow::rebuildWorkspacesMenu() {
    workspacesMenu_->clear();
    auto addItem = [this](const QString& name) {
        QAction* a = workspacesMenu_->addAction(name);
        a->setCheckable(true);
        a->setChecked(name == currentWorkspace_);
        connect(a, &QAction::triggered, this, [this, name] { applyWorkspace(name); });
    };
    for (const auto& w : builtInWorkspaces()) addItem(w.name);
    const auto user = userWorkspaces();
    if (!user.empty()) workspacesMenu_->addSeparator();
    for (const auto& w : user) addItem(w.name);
    workspacesMenu_->addSeparator();
    connect(workspacesMenu_->addAction(tr("Save Workspace As…")), &QAction::triggered, this, &MainWindow::saveWorkspaceAs);
    QAction* rm = workspacesMenu_->addAction(tr("Remove Workspace…"));
    rm->setEnabled(!user.empty());
    connect(rm, &QAction::triggered, this, &MainWindow::removeWorkspaceAsk);
}

void MainWindow::saveWorkspaceAs() {
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Save Workspace"), tr("Workspace name:"), QLineEdit::Normal,
                                               currentWorkspace_, &ok);
    if (!ok) return;
    QString err;
    if (!saveWorkspace(name, &err)) QMessageBox::warning(this, tr("Save Workspace"), err);
    else statusBar()->showMessage(tr("Saved workspace %1").arg(name.trimmed()), 3000);
}

void MainWindow::removeWorkspaceAsk() {
    QStringList names;
    for (const auto& w : userWorkspaces()) names << w.name;
    if (names.isEmpty()) return;
    bool ok = false;
    const QString name = QInputDialog::getItem(this, tr("Remove Workspace"), tr("Workspace:"), names, 0, false, &ok);
    if (ok) removeWorkspace(name);
}

void MainWindow::showShortcuts() {
    ShortcutsDialog dlg(shortcuts_, this);
    dlg.exec();
}

}  // namespace vela
