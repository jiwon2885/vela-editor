#include "RenderQueue.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QFileInfo>
#include <QThread>

#include <algorithm>

namespace vela {

QString renderStatusName(RenderStatus s) {
    switch (s) {
        case RenderStatus::Queued: return QObject::tr("Queued");
        case RenderStatus::Rendering: return QObject::tr("Rendering");
        case RenderStatus::Done: return QObject::tr("Done");
        case RenderStatus::Failed: return QObject::tr("Failed");
        case RenderStatus::Cancelled: return QObject::tr("Cancelled");
    }
    return {};
}

RenderQueue::RenderQueue(QObject* parent) : QObject(parent) {
    timer_.setInterval(100);
    connect(&timer_, &QTimer::timeout, this, &RenderQueue::poll);
}

RenderQueue::~RenderQueue() {
    cancel_ = true;
    if (worker_.joinable()) worker_.join();
}

RenderJob* RenderQueue::find(int id) {
    for (auto& j : jobs_)
        if (j.id == id) return &j;
    return nullptr;
}

const RenderJob* RenderQueue::job(int id) const {
    for (const auto& j : jobs_)
        if (j.id == id) return &j;
    return nullptr;
}

int RenderQueue::add(const QString& name, SnapshotPtr snapshot, const ExportSettings& settings, QString* error) {
    if (!snapshot || sequenceDuration(snapshot->sequence()) <= 0) {
        if (error) *error = tr("The timeline is empty.");
        return 0;
    }
    const QString out = QFileInfo(QString::fromStdString(settings.path)).absoluteFilePath();
    for (const auto& j : jobs_) {
        if (j.finished()) continue;
        if (QFileInfo(QString::fromStdString(j.settings.path)).absoluteFilePath().compare(out, Qt::CaseInsensitive) == 0) {
            if (error) *error = tr("Another job in the queue already writes %1.").arg(out);
            return 0;
        }
    }
    RenderJob j;
    j.id = nextId_++;
    j.name = name;
    j.snapshot = std::move(snapshot);
    j.settings = settings;
    const auto& seq = j.snapshot->sequence();
    const int w = settings.width > 0 ? settings.width : seq.format.width;
    const int h = settings.height > 0 ? settings.height : seq.format.height;
    j.summary = QString("%1, %2×%3, %4")
                    .arg(QString::fromLatin1(videoCodecName(settings.codec)))
                    .arg(w)
                    .arg(h)
                    .arg(settings.audioCodec == AudioCodec::None ? tr("no audio")
                                                                 : tr("AAC %1 kbps").arg(settings.audioBitrate / 1000));
    jobs_.push_back(std::move(j));
    const int id = jobs_.back().id;
    startNext();
    emit changed();
    return id;
}

bool RenderQueue::cancel(int id) {
    RenderJob* j = find(id);
    if (!j || j->finished()) return false;
    if (j->status == RenderStatus::Rendering) {
        cancel_ = true;  // the worker stops at the next frame; poll() records the result
    } else {
        j->status = RenderStatus::Cancelled;
        j->message = tr("Cancelled before it started");
        emit changed();
    }
    return true;
}

bool RenderQueue::remove(int id) {
    auto it = std::find_if(jobs_.begin(), jobs_.end(), [id](const RenderJob& j) { return j.id == id; });
    if (it == jobs_.end() || it->status == RenderStatus::Rendering) return false;
    jobs_.erase(it);
    emit changed();
    return true;
}

void RenderQueue::cancelAll() {
    for (auto& j : jobs_) {
        if (j.status == RenderStatus::Queued) {
            j.status = RenderStatus::Cancelled;
            j.message = tr("Cancelled before it started");
        }
    }
    if (running_) cancel_ = true;
    emit changed();
}

void RenderQueue::clearFinished() {
    jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(), [](const RenderJob& j) { return j.finished(); }), jobs_.end());
    emit changed();
}

bool RenderQueue::busy() const { return remaining() > 0; }

int RenderQueue::remaining() const {
    return int(std::count_if(jobs_.begin(), jobs_.end(), [](const RenderJob& j) { return !j.finished(); }));
}

void RenderQueue::startNext() {
    if (running_) return;
    auto it = std::find_if(jobs_.begin(), jobs_.end(), [](const RenderJob& j) { return j.status == RenderStatus::Queued; });
    if (it == jobs_.end()) {
        timer_.stop();
        return;
    }
    it->status = RenderStatus::Rendering;
    it->progress = 0;
    running_ = it->id;
    progress_ = 0.0;
    cancel_ = false;
    done_ = false;
    clock_.start();
    // The worker owns copies of what it reads: the snapshot is immutable and shared.
    SnapshotPtr snap = it->snapshot;
    ExportSettings settings = it->settings;
    worker_ = std::thread([this, snap, settings] {
        ExportResult r = exportSequence(snap->project, snap->sequence(), settings, [this](double f) {
            progress_ = f;
            return !cancel_.load();
        });
        result_ = std::move(r);
        done_ = true;
    });
    timer_.start();
}

void RenderQueue::poll() {
    RenderJob* j = find(running_);
    if (!running_) {
        timer_.stop();
        return;
    }
    if (!done_) {
        if (j) {
            j->progress = progress_.load();
            j->elapsed = clock_.elapsed() / 1000.0;
            j->eta = j->progress > 0.02 ? j->elapsed / j->progress - j->elapsed : -1;
        }
        emit changed();
        return;
    }
    worker_.join();
    const ExportResult r = result_;
    const int id = running_;
    running_ = 0;
    j = find(id);  // remove() refuses running jobs, so it is still listed
    bool ok = false;
    QString message;
    if (r.ok) {
        ok = true;
        message = tr("Exported %1 frames in %2 s (%3)").arg(r.frames).arg(r.seconds, 0, 'f', 1).arg(QString::fromStdString(r.encoder));
    } else if (r.cancelled) {
        message = tr("Cancelled");
    } else {
        message = QString::fromStdString(r.error);
    }
    if (j) {
        j->status = ok ? RenderStatus::Done : r.cancelled ? RenderStatus::Cancelled : RenderStatus::Failed;
        j->progress = ok ? 1.0 : j->progress;
        j->elapsed = r.seconds;
        j->eta = -1;
        j->message = message;
        j->snapshot.reset();  // finished jobs do not keep a copy of the project alive
    }
    emit jobFinished(id, ok, message);
    startNext();
    emit changed();
}

bool RenderQueue::waitForIdle(int timeoutMs) {
    QDeadlineTimer deadline(timeoutMs);
    while (busy() && !deadline.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(5);
    }
    return !busy();
}

}  // namespace vela
