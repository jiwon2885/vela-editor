// Background stabilization analysis (vela/media/Stabilize.h) for one clip's "stabilize"
// effect, started from the Inspector's Analyze button.
//
// One job at a time on its own worker thread (own decoder, nothing shared with playback);
// the UI thread polls progress with a timer and never blocks. The result is applied on the
// UI thread as one undo step ("Analyze Stabilization") that stores the motion data in the
// effect, only if the same project is still open and the clip still uses the same media.
#pragma once

#include "Document.h"

#include "vela/media/Stabilize.h"

#include <QObject>
#include <QString>
#include <QTimer>

#include <atomic>
#include <thread>

namespace vela {

// Analysis status of a stabilize effect on a clip, for the Inspector.
enum class StabilizeState { NotApplicable, NotAnalysed, Unreadable, OtherMedia, Partial, Current };
StabilizeState stabilizeState(const Project& project, const Clip& clip, const Effect& effect, int* frames = nullptr);
QString stabilizeStateText(StabilizeState s, int frames);
// Media range analysed for a clip: its media span plus 1 s handles (clamped at 0).
TimeRange stabilizeAnalysisRange(const Clip& clip);

class StabilizeAnalyzer : public QObject {
    Q_OBJECT
public:
    explicit StabilizeAnalyzer(Document* doc, QObject* parent = nullptr);
    ~StabilizeAnalyzer() override;  // cancels and joins the worker

    // Starts analysing the media of clip `clipId` (current timeline) for its stabilize
    // effect at `effectIndex`. Returns false with a reason when the clip has no video media
    // or a job is already running.
    bool start(ObjectId clipId, size_t effectIndex, QString* error = nullptr);
    void cancel();
    bool busy() const { return running_; }
    ObjectId clipId() const { return clip_; }
    size_t effectIndex() const { return effect_; }
    double progress() const { return progress_.load(); }
    // Processes events until the job is done or the timeout passes (tests).
    bool waitForIdle(int timeoutMs);

signals:
    void progressChanged();
    void finished(bool ok, const QString& message);

private:
    void poll();

    Document* doc_;
    bool running_ = false;
    ObjectId clip_ = 0;
    ObjectId asset_ = 0;
    size_t effect_ = 0;
    uint64_t epoch_ = 0;
    std::thread worker_;
    std::atomic<double> progress_{0.0};
    std::atomic<bool> cancel_{false};
    std::atomic<bool> done_{false};
    StabilizeAnalysisResult result_;  // written by the worker before done_ is set
    QTimer timer_;
};

}  // namespace vela
