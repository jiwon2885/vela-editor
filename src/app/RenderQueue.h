// Render queue: background exports while the user keeps editing.
//
// Each job renders the immutable Snapshot taken when it was queued (later edits do not
// change it) with exportSequence, i.e. the same renderer and mixer as preview, from the
// original media (never proxies). Jobs run one at a time, in order, on a worker thread;
// the UI thread polls their progress with a timer and never blocks.
#pragma once

#include "Document.h"

#include "vela/media/Export.h"

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>

#include <atomic>
#include <thread>
#include <vector>

namespace vela {

enum class RenderStatus { Queued, Rendering, Done, Failed, Cancelled };
QString renderStatusName(RenderStatus s);

struct RenderJob {
    int id = 0;
    QString name;            // sequence name
    SnapshotPtr snapshot;    // what is rendered (taken when queued)
    ExportSettings settings;
    QString summary;         // codec, size, audio (for the queue list)
    RenderStatus status = RenderStatus::Queued;
    double progress = 0;     // 0..1
    double elapsed = 0;      // seconds
    double eta = -1;         // seconds remaining, < 0 = unknown
    QString message;         // result or error
    bool finished() const { return status == RenderStatus::Done || status == RenderStatus::Failed || status == RenderStatus::Cancelled; }
};

class RenderQueue : public QObject {
    Q_OBJECT
public:
    explicit RenderQueue(QObject* parent = nullptr);
    ~RenderQueue() override;  // cancels everything and joins the worker

    // Queues a job; returns its id, or 0 with `error` set (empty timeline, another
    // pending job writes the same file).
    int add(const QString& name, SnapshotPtr snapshot, const ExportSettings& settings, QString* error = nullptr);
    const std::vector<RenderJob>& jobs() const { return jobs_; }
    const RenderJob* job(int id) const;
    // Cancels a queued or running job (a running one stops and deletes its partial file).
    bool cancel(int id);
    // Removes a job that is not running from the list.
    bool remove(int id);
    void cancelAll();
    void clearFinished();

    bool busy() const;            // a job is queued or rendering
    int remaining() const;        // queued + rendering
    int runningId() const { return running_; }
    // Processes events until no job is left or the timeout passes (tests, close-and-wait).
    bool waitForIdle(int timeoutMs);

signals:
    void changed();  // list, status or progress changed (UI thread)
    void jobFinished(int id, bool ok, const QString& message);

private:
    void startNext();
    void poll();
    RenderJob* find(int id);

    std::vector<RenderJob> jobs_;
    int nextId_ = 1;
    int running_ = 0;
    std::thread worker_;
    std::atomic<double> progress_{0.0};
    std::atomic<bool> cancel_{false};
    std::atomic<bool> done_{false};
    ExportResult result_;  // written by the worker before done_ is set
    QElapsedTimer clock_;
    QTimer timer_;
};

}  // namespace vela
