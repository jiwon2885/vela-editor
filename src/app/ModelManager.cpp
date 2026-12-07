#include "ModelManager.h"

#include <QDir>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>

namespace vela {

ModelManager::ModelManager(QObject* parent) : QObject(parent) {
    dir_ = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/models";
}

ModelManager::~ModelManager() {
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
        reply_->deleteLater();
        reply_ = nullptr;
    }
    if (part_) {
        part_->close();
        part_->remove();
    }
}

QString ModelManager::pathFor(const ai::WhisperModel& m) const {
    return dir_ + "/" + QString::fromStdString(m.fileName);
}

bool ModelManager::isInstalled(const ai::WhisperModel& m) const {
    return ai::checkModelFile(pathFor(m).toStdString(), m) == ai::ModelFileState::Ready;
}

QString ModelManager::installedPath(const QString& id) const {
    const auto& models = ai::whisperModels();
    for (auto it = models.rbegin(); it != models.rend(); ++it) {  // catalog is ordered small to large
        if (!id.isEmpty() && QString::fromStdString(it->id) != id) continue;
        if (isInstalled(*it)) return pathFor(*it);
    }
    return {};
}

bool ModelManager::download(const ai::WhisperModel& m) {
    if (reply_) return false;
    if (!QDir().mkpath(dir_)) {
        emit finished(QString::fromStdString(m.id), false, tr("Cannot create %1").arg(dir_));
        return false;
    }
    current_ = m;
    cancelled_ = false;
    received_ = 0;
    part_ = std::make_unique<QFile>(pathFor(m) + ".part");
    if (!part_->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        const QString msg = tr("Cannot write %1: %2").arg(part_->fileName(), part_->errorString());
        part_.reset();
        current_.reset();
        emit finished(QString::fromStdString(m.id), false, msg);
        return false;
    }
    hash_ = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
    if (!net_) net_ = new QNetworkAccessManager(this);
    QNetworkRequest req(QUrl(QString::fromStdString(m.url)));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Chan"));
    reply_ = net_->get(req);
    connect(reply_, &QNetworkReply::readyRead, this, &ModelManager::onReadyRead);
    connect(reply_, &QNetworkReply::finished, this, &ModelManager::onFinished);
    connect(reply_, &QNetworkReply::downloadProgress, this, [this](qint64 got, qint64 total) {
        if (current_) emit progress(QString::fromStdString(current_->id), got, total > 0 ? total : current_->size);
    });
    return true;
}

void ModelManager::onReadyRead() {
    if (!reply_ || !part_) return;
    const QByteArray data = reply_->readAll();
    received_ += data.size();
    if (received_ > current_->size) {  // never write more than the published size
        fail(tr("The server sent more data than expected"));
        return;
    }
    hash_->addData(data);
    if (part_->write(data) != data.size()) fail(tr("Write failed: %1").arg(part_->errorString()));
}

void ModelManager::cancel() {
    if (!reply_) return;
    cancelled_ = true;
    reply_->abort();  // emits finished -> cleanup
}

void ModelManager::fail(const QString& message) {
    const QString id = current_ ? QString::fromStdString(current_->id) : QString();
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
        reply_->deleteLater();
        reply_ = nullptr;
    }
    if (part_) {
        part_->close();
        part_->remove();
        part_.reset();
    }
    hash_.reset();
    current_.reset();
    emit finished(id, false, message);
}

void ModelManager::onFinished() {
    if (!reply_) return;
    if (cancelled_) return fail(tr("Download cancelled"));
    if (reply_->error() != QNetworkReply::NoError) return fail(tr("Download failed: %1").arg(reply_->errorString()));
    onReadyRead();
    if (!reply_) return;  // failed while writing the tail
    const ai::WhisperModel m = *current_;
    reply_->deleteLater();
    reply_ = nullptr;
    part_->flush();
    part_->close();
    const QString target = pathFor(m);
    if (received_ != m.size) {
        return fail(tr("Size mismatch: received %1 bytes, expected %2").arg(received_).arg(m.size));
    }
    const QString digest = QString::fromLatin1(hash_->result().toHex());
    if (!m.sha256.empty() && digest != QString::fromStdString(m.sha256)) {
        return fail(tr("Checksum mismatch (SHA-256 %1); the file was discarded").arg(digest));
    }
    QFile::remove(target);
    if (!part_->rename(target)) return fail(tr("Cannot move the model into place: %1").arg(part_->errorString()));
    part_.reset();
    hash_.reset();
    current_.reset();
    emit finished(QString::fromStdString(m.id), true, tr("Installed %1 (SHA-256 verified)").arg(QString::fromStdString(m.fileName)));
    emit changed();
}

bool ModelManager::remove(const ai::WhisperModel& m, QString* error) {
    if (current_ && current_->id == m.id) {
        if (error) *error = tr("The model is being downloaded");
        return false;
    }
    QFile f(pathFor(m));
    if (f.exists() && !f.remove()) {
        if (error) *error = f.errorString();
        return false;
    }
    emit changed();
    return true;
}

}  // namespace vela
