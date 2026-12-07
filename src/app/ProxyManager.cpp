#include "ProxyManager.h"

#include "Language.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>

namespace vela {

ProxyManager::ProxyManager(Document* doc, QObject* parent) : QObject(parent), doc_(doc) {
    timer_.setInterval(100);
    connect(&timer_, &QTimer::timeout, this, &ProxyManager::poll);
    deleteTimer_.setInterval(200);
    connect(&deleteTimer_, &QTimer::timeout, this, &ProxyManager::retryDeletes);
}

ProxyManager::~ProxyManager() {
    queue_.clear();
    cancel_ = true;
    if (worker_.joinable()) worker_.join();
    for (const QString& f : pendingDeletes_) QFile::remove(f);
}

void ProxyManager::retryDeletes() {
    QStringList left;
    for (const QString& f : pendingDeletes_)
        if (QFileInfo::exists(f) && !QFile::remove(f)) left << f;
    pendingDeletes_ = left;
    // Give up after ~30 s (a file kept open elsewhere); it is only a stray proxy file.
    if (pendingDeletes_.isEmpty() || ++deleteTries_ > 150) {
        pendingDeletes_.clear();
        deleteTimer_.stop();
    }
}

QString ProxyManager::proxyFolder() const {
    const QString project = doc_->filePath();
    if (!project.isEmpty()) {
        QFileInfo fi(project);
        return fi.absolutePath() + "/" + fi.completeBaseName() + ".vela-proxies";
    }
    if (!cacheFolder_.isEmpty()) return cacheFolder_;
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/Proxies";
}

int ProxyManager::createProxies(const std::vector<ObjectId>& assets, QString* note) {
    QStringList skipped;
    int queued = 0;
    const QString folder = proxyFolder();
    for (ObjectId id : assets) {
        const Asset* a = doc_->project().findAsset(id);
        if (!a) continue;
        const QString name = QString::fromStdString(a->name);
        if (!proxySupported(*a)) {
            skipped << tr("%1 (no video, a still image or offline)").arg(name);
            continue;
        }
        if (!a->proxyPath.empty() && QFileInfo::exists(QString::fromStdString(a->proxyPath))) {
            skipped << tr("%1 (already has proxy media)").arg(name);
            continue;
        }
        const bool pending = (running_ && running_->asset == id) ||
                             std::any_of(queue_.begin(), queue_.end(), [id](const Job& j) { return j.asset == id; });
        if (pending) {
            skipped << tr("%1 (already queued)").arg(name);
            continue;
        }
        Job j;
        j.asset = id;
        j.name = name;
        j.src = a->path;
        j.dst = (folder + "/" + QString::fromStdString(proxyFileName(*a))).toStdString();
        j.epoch = doc_->projectEpoch();
        // An old proxy of this asset may still wait for deletion under the same name: the new
        // job replaces it, so the retry timer must not delete the new file later.
        const QString dst = QString::fromStdString(j.dst);
        if (pendingDeletes_.removeAll(dst) > 0) QFile::remove(dst);
        queue_.push_back(std::move(j));
        ++queued;
    }
    if (note) *note = skipped.isEmpty() ? QString() : tr("Skipped: %1").arg(skipped.join(", "));
    if (queued) {
        startNext();
        emit progressChanged();
    }
    return queued;
}

int ProxyManager::removeProxies(const std::vector<ObjectId>& assets) {
    int changed = 0;
    for (ObjectId id : assets) {
        queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [id](const Job& j) { return j.asset == id; }), queue_.end());
        if (running_ && running_->asset == id) cancel_ = true;  // the worker deletes its partial file
        const Asset* a = doc_->project().findAsset(id);
        if (!a || a->proxyPath.empty()) continue;
        const QString file = QString::fromStdString(a->proxyPath);
        // Clear the reference first: the preview then closes its decoder for this file.
        doc_->setAssetProxy(id, {});
        if (QFileInfo::exists(file) && !QFile::remove(file)) pendingDeletes_ << file;
        ++changed;
    }
    if (!pendingDeletes_.isEmpty()) {
        deleteTries_ = 0;
        deleteTimer_.start();
    }
    emit progressChanged();
    return changed;
}

void ProxyManager::cancelAll() {
    queue_.clear();
    if (running_) cancel_ = true;
    emit progressChanged();
}

void ProxyManager::startNext() {
    if (running_ || queue_.empty()) return;
    running_ = queue_.front();
    queue_.pop_front();
    progress_ = 0.0;
    cancel_ = false;
    done_ = false;
    const Job job = *running_;
    // One bounded worker: the job decodes and encodes on its own thread with its own
    // FFmpeg contexts (nothing shared with playback).
    worker_ = std::thread([this, job] {
        ProxyResult r = createProxy(job.src, job.dst, {}, [this](double f) {
            progress_ = f;
            return !cancel_.load();
        });
        result_ = std::move(r);
        done_ = true;
    });
    timer_.start();
}

void ProxyManager::poll() {
    if (!running_) {
        timer_.stop();
        return;
    }
    if (!done_) {
        emit progressChanged();
        return;
    }
    worker_.join();
    const Job job = *running_;
    running_.reset();
    const ProxyResult r = result_;
    ++batchDone_;
    QString message;
    bool ok = false;
    if (r.ok && doc_->projectEpoch() == job.epoch && doc_->project().findAsset(job.asset)) {
        doc_->setAssetProxy(job.asset, job.dst);
        ok = true;
        message = tr("Proxy created for %1 (%2×%3, %4)")
                      .arg(job.name)
                      .arg(r.width)
                      .arg(r.height)
                      .arg(QString::fromStdString(r.encoder));
    } else if (r.ok) {
        // The project changed meanwhile: the file belongs to nothing; remove it.
        QFile::remove(QString::fromStdString(job.dst));
        message = tr("Proxy for %1 discarded (the project changed)").arg(job.name);
    } else if (r.cancelled) {
        message = tr("Proxy creation cancelled for %1").arg(job.name);
    } else {
        message = tr("Proxy creation failed for %1: %2").arg(job.name, i18n::errorText(r.error));
    }
    emit proxyFinished(job.asset, ok, message);
    if (queue_.empty()) {
        timer_.stop();
        batchDone_ = 0;
    }
    startNext();
    emit progressChanged();
}

bool ProxyManager::waitForIdle(int timeoutMs) {
    QDeadlineTimer deadline(timeoutMs);
    while (busy() && !deadline.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(5);
    }
    return !busy();
}

}  // namespace vela
