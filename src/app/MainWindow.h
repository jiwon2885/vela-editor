#pragma once

#include "Document.h"

#include <QMainWindow>
#include <QPointer>

class QLabel;
class QProgressBar;
class QAction;
class QSplitter;
class QComboBox;
class QToolButton;
class QSlider;
class QTabWidget;
class QMenu;

namespace vela {

class ColorBar;
class ScrubBar;
class PlaybackEngine;
class ViewerWidget;
class TimelineWidget;
class MediaBrowser;
class Inspector;
class MediaCache;
class EffectsBrowser;
class ScopesWidget;
class AiPanel;
class ModelManager;
class AudioMeter;
class ProxyManager;
class RenderQueue;
class RenderQueuePanel;
class ShortcutManager;
class AngleViewer;
struct WorkspaceLayout;
struct ExportSettings;

// Default panel widths of the top row (Final Cut Pro proportions) and the version of the
// saved splitter layout (bump to reset saved panel sizes once after a layout change).
inline constexpr int kBrowserWidth = 330;
inline constexpr int kInspectorWidth = 320;
inline constexpr int kLayoutVersion = 2;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;
    bool openFile(const QString& path);
    void importPaths(const QStringList& paths);

    // Background services (also used by GUI tests).
    ProxyManager* proxyManager() const { return proxies_; }
    RenderQueue* renderQueue() const { return queue_; }
    ShortcutManager* shortcutManager() const { return shortcuts_; }
    // Benchmarks (--bench-* options) and GUI tests.
    Document* document() const { return doc_; }
    PlaybackEngine* playbackEngine() const { return playback_; }
    ViewerWidget* viewerWidget() const { return viewer_; }
    TimelineWidget* timelineWidget() const { return timeline_; }
    // Preview resolution factor (1, 0.5 or 0.25), as the viewer's quality menu sets it.
    bool setPreviewQuality(double factor);
    // Queues an export of the current timeline (a snapshot taken now). Returns the job id
    // (0 on error, with the reason in `error`) and shows the Render Queue.
    int queueExport(const ExportSettings& s, QString* error = nullptr);
    void showRenderQueue();
    // Preview: proxy media (where available) or the original media. Export is unaffected.
    void setProxyPreview(bool on);
    bool proxyPreview() const;
    // Workspaces (View > Workspaces): built-in Default / Color / Audio plus saved ones.
    QStringList workspaceNames() const;
    bool applyWorkspace(const QString& name);
    bool saveWorkspace(const QString& name, QString* error = nullptr);
    bool removeWorkspace(const QString& name);
    QString currentWorkspace() const { return currentWorkspace_; }

    // ---- multicam (Clip > New Multicam Clip, Clip > Multicam, View > Angle Viewer) ----
    enum class MulticamSync { ClipStart, Timecode, Audio };
    // Builds a multicam clip from browser assets (angle order = list order), synchronised
    // as asked (audio sync runs on a worker thread with a progress dialog), and inserts it
    // at the playhead as one undo step. `message` receives notes (sync quality) or the error.
    bool newMulticamClip(const std::vector<ObjectId>& assets, MulticamSync sync, const QString& name,
                         QString* message = nullptr);
    // Angle `index` (0-based) of the multicam clip under the playhead: cut at the playhead and
    // switch (cut = true, keys 1-9) or switch the whole clip (Alt+1-9). Uses the Angle
    // Viewer's switch mode (video and audio, video only, audio only).
    bool switchToAngle(int index, bool cut);
    // The multicam clip at timeline time t: the selected one if it covers t, otherwise the
    // one nearest the primary storyline. 0 if none.
    ObjectId multicamAt(Ticks t) const;
    AngleViewer* angleViewer();  // created on first use
    void showAngleViewer();

protected:
    void closeEvent(QCloseEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dropEvent(QDropEvent*) override;

private:
    void buildUi();
    void buildActions();
    void updateTitle();
    void updateViewerTitle();  // viewer title bar: sequence, or the source clip shown
    void setColorBarVisible(bool on);  // View > Color Adjustments
    void updateTransformBox();         // on-screen transform box for the selected clip (View > Transform)
    bool copySelection();                // Edit > Copy (in-app clipboard of this project)
    void changeDuration();               // Clip > Change Duration (Ctrl+D)
    void extendToPlayhead();             // Clip > Extend Edit to Playhead (Shift+X)
    void paste(bool connected);          // Edit > Paste / Paste as Connected Clip
    void toggleClipsEnabled();           // Clip > Enable/Disable Clip (V)
    void showTimelineMenu(const QPoint& globalPos, bool onClip);
    void updateActions();
    void updateTimecode(Ticks t);
    bool maybeSave();
    // View > Language: stores the choice and offers to restart in that language.
    void chooseLanguage(const QString& code);
    void newProject();
    void openProject();
    bool save();
    bool saveAs();
    void importMedia();
    void exportMovie();
    void importFcpxml();
    void exportFcpxml();
    void importSrt();
    void exportSrt();
    void sequenceSettings();
    void autosave();
    void checkRecovery();
    QString autosavePath() const;

    // Edits driven by keyboard/menu.
    void sourceEdit(int kind);  // 0 append, 1 insert, 2 connect, 3 overwrite
    void deleteSelection(int mode);  // 0 ripple, 1 replace with gap, 2 keep connected
    void trimToPlayhead(bool start);
    void nudge(int frames);
    void stepFrames(int frames);
    void jumpEdit(int dir);
    ObjectId clipUnderPlayhead() const;
    Ticks editTime() const;  // skimmer if active, else playhead
    void report(const EditResult& r);
    void applyPreviewQuality();
    void showSource(ObjectId asset);  // viewer shows a browser clip (I/O mark its range)
    void showTimeline();
    void markIn(bool in);
    void markClipRange();
    // Clip commands for effects, transitions, retiming, titles and fades.
    void addCrossDissolve();
    void retimeSelection(Rational speed, const QString& label);
    void addTitle();
    void fadeAudio();
    std::vector<ObjectId> commandTargets() const;  // selection, else the clip under the playhead
    // Multiple sequences (Create Short adds one): switcher in the timeline toolbar and View menu.
    void rebuildSequenceUi();
    void switchSequence(int index);
    void deleteSequence();
    void showAiPanel();
    // Proxy media for the browser selection; background status in the status bar.
    void createProxyMedia();
    void removeProxyMedia();
    void updateBackgroundStatus();
    // Panels and workspaces.
    void setPanelVisible(QWidget* panel, QAction* act, bool on);
    void applyLayout(const WorkspaceLayout& w);
    void rebuildWorkspacesMenu();
    void saveWorkspaceAs();
    void removeWorkspaceAsk();
    void showShortcuts();
    // Compound clips: Alt+G, and the timeline toolbar's back button / path.
    void newCompoundClip();
    void updateBreadcrumb();
    // Multicam and speed ramp commands.
    void newMulticamFromBrowser();
    void updateAngleViewer();
    void speedRampSelection(Rational target, const QString& label);
    // Clip > Retime > Preserve Pitch (checkable): sets Clip::preservePitch on the targets.
    void setPreservePitchSelection(bool on);
    void updatePreservePitchAction();
    void bladeSpeed();

    Document* doc_;
    PlaybackEngine* playback_;
    ViewerWidget* viewer_;
    AudioMeter* meter_ = nullptr;
    TimelineWidget* timeline_;
    MediaBrowser* browser_;
    Inspector* inspector_;
    EffectsBrowser* effects_ = nullptr;
    ScopesWidget* scopes_ = nullptr;
    ColorBar* colorBar_ = nullptr;
    QToolButton* colorBtn_ = nullptr;
    QAction* colorBarAct_ = nullptr;
    QToolButton* transformBtn_ = nullptr;
    QAction* transformAct_ = nullptr;
    ObjectId transformClip_ = 0;       // clip being transformed in the viewer
    ClipSettings transformStart_;      // its settings when the drag started
    AiPanel* ai_ = nullptr;
    ModelManager* models_ = nullptr;
    QTabWidget* leftTabs_ = nullptr;
    QComboBox* sequenceCombo_ = nullptr;
    QToolButton* compoundBack_ = nullptr;
    QLabel* breadcrumb_ = nullptr;
    QAction* compoundBackAct_ = nullptr;
    QAction* breadcrumbAct_ = nullptr;
    std::vector<Ticks> navPlayheads_;  // parent playheads while compound clips are open
    QMenu* sequencesMenu_ = nullptr;
    QAction* scopesAct_ = nullptr;
    QAction* skimAct_ = nullptr;
    QAction *cutAct_ = nullptr, *copyAct_ = nullptr, *pasteAct_ = nullptr, *pasteConnectedAct_ = nullptr;
    QAction *deleteAct_ = nullptr, *enableAct_ = nullptr, *detachAudioAct_ = nullptr, *compoundAct_ = nullptr;
    QAction* dissolveAct_ = nullptr;
    QMenu* retimeMenu_ = nullptr;
    std::vector<Clip> clipboard_;      // copied clips (this project's assets)
    uint64_t clipboardEpoch_ = 0;      // project the clipboard belongs to
    QLabel* timelineInfo_ = nullptr;   // timeline bar: sequence name and duration
    QSlider* zoomSlider_ = nullptr;
    QAction* browserAct_ = nullptr;
    QAction* inspectorAct_ = nullptr;
    QAction* metersAct_ = nullptr;
    QAction* proxyOriginalAct_ = nullptr;
    QAction* proxyMediaAct_ = nullptr;
    QAction* cancelProxiesAct_ = nullptr;
    QMenu* workspacesMenu_ = nullptr;
    QMenu* languageMenu_ = nullptr;
    QSplitter* centre_ = nullptr;
    QComboBox* proxyCombo_ = nullptr;
    QProgressBar* proxyProgress_ = nullptr;
    QProgressBar* queueProgress_ = nullptr;
    QToolButton* queueButton_ = nullptr;
    ProxyManager* proxies_ = nullptr;
    RenderQueue* queue_ = nullptr;
    QPointer<RenderQueuePanel> queuePanel_;
    QPointer<AngleViewer> angleViewer_;
    ShortcutManager* shortcuts_ = nullptr;
    QString currentWorkspace_;
    MediaCache* cache_;
    QSplitter* vsplit_ = nullptr;
    QSplitter* hsplit_ = nullptr;
    QLabel* timecode_ = nullptr;
    ScrubBar* scrubBar_ = nullptr;  // under the viewer
    QLabel* viewerTitle_ = nullptr;
    QLabel* durationLabel_ = nullptr;
    QToolButton* playBtn_ = nullptr;
    QComboBox* quality_ = nullptr;
    QAction* undoAct_ = nullptr;
    QAction* preservePitchAct_ = nullptr;
    QAction* redoAct_ = nullptr;
    QAction* snapAct_ = nullptr;
    QAction* selectToolAct_ = nullptr;
    QAction* trimToolAct_ = nullptr;
    QAction* bladeToolAct_ = nullptr;
    QAction* rangeToolAct_ = nullptr;
    QSize viewerPixels_{960, 540};
    QString autosaveId_;
    ObjectId sourceAsset_ = 0;  // non-zero while the viewer shows a browser clip
    Ticks timelinePos_ = 0;    // playhead to restore when returning to the timeline
};

}  // namespace vela
