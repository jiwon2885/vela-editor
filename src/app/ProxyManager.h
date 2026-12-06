// Background creation of proxy media (vela/media/Proxy.h) for browser assets.
//
// One worker thread at a time (a bounded queue of jobs); the UI thread polls progress
// with a timer and never blocks. Results are applied to the Document on the UI thread,
// only if the same project is still open (Document::projectEpoch).
//
// Proxies are written to "<project folder>/<project name>.vela-proxies/" for a saved
// project, or to "<app cache>/Proxies/" for an unsaved one.
#pragma once

#include "Document.h"

#include "vela/media/Proxy.h"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <atomic>
#include <deque>
#include <optional>
#include <thread>

namespace vela {

class ProxyManager : public QObject {
    Q_OBJECT
public:
    explicit ProxyManager(Document* doc, QObject* parent = nullptr);
    ~ProxyManager() override;  // cancels and joins the worker

    // Folder new proxies are written to (created on demand).
    QString proxyFolder() const;
    // Overrides the folder for unsaved projects (tests); empty = app cache.
    void setCacheFolder(const QString& dir) { cacheFolder_ = dir; }

    // Queues proxy jobs for the assets. Assets without video, stills, offline media,
    // assets whose proxy file exists and assets already queued are skipped (explained in
    // `note`). Returns the number of jobs queued.
    int createProxies(const std::vector<ObjectId>& assets, QString* note = nullptr);
    // Clears Asset::proxyPath of these assets and deletes their proxy files (jobs for them
    // are cancelled). A file the preview still has open (Windows) is deleted as soon as the
    // preview releases it. Returns the number of assets changed.
    int removeProxies(const std::vector<ObjectId>& assets);
    // Proxy files waiting to be deleted (still open somewhere).
    int pendingDeletes() const { return int(pendingDeletes_.size()); }
    // Cancels the running job and drops the queued ones (partial files are deleted).
    void cancelAll();

    bool busy() const { return running_.has_value() || !queue_.empty(); }
    int pendingJobs() const { return int(queue_.size()) + (running_ ? 1 : 0); }
    // Progress of the running job (0..1) and its asset name.
    double currentProgress() const { return progress_.load(); }
    QString currentName() const { return running_ ? running_->name : QString(); }
    // Jobs finished since the queue was last empty (for "2 of 3" status text).
    int finishedInBatch() const { return batchDone_; }
    // Processes events until no job is left or the timeout passes (tests).
    bool waitForIdle(int timeoutMs);

signals:
    void progressChanged();  // job started/finished or progress moved (UI thread)
    void proxyFinished(quint64 assetId, bool ok, const QString& message);

private:
    struct Job {
        ObjectId asset = 0;
        QString name;
        std::string src, dst;
        uint64_t epoch = 0;
    };
    void startNext();
    void poll();
    void retryDeletes();

    Document* doc_;
    QString cacheFolder_;
    std::deque<Job> queue_;
    std::optional<Job> running_;
    std::thread worker_;
    std::atomic<double> progress_{0.0};
    std::atomic<bool> cancel_{false};
    std::atomic<bool> done_{false};
    ProxyResult result_;  // written by the worker before done_ is set
    QTimer timer_;
    int batchDone_ = 0;
    QStringList pendingDeletes_;
    QTimer deleteTimer_;
    int deleteTries_ = 0;
};

}  // namespace vela
