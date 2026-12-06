// Speech model files: where they live, whether they are installed, and user-initiated
// downloads. Nothing is downloaded automatically and nothing else is sent: the only
// network traffic is a plain GET of the model URL from the catalog after the user
// clicks Download. Files are written to "<name>.part", verified (exact size and the
// published SHA-256) and only then renamed into place.
#pragma once

#include "vela/ai/Transcribe.h"

#include <QCryptographicHash>
#include <QFile>
#include <QObject>
#include <QString>

#include <memory>
#include <optional>

class QNetworkAccessManager;
class QNetworkReply;

namespace vela {

class ModelManager : public QObject {
    Q_OBJECT
public:
    explicit ModelManager(QObject* parent = nullptr);
    ~ModelManager() override;

    // <AppData>/models unless overridden (tests).
    QString modelsDir() const { return dir_; }
    void setModelsDir(const QString& dir) {
        dir_ = dir;
        emit changed();
    }

    QString pathFor(const ai::WhisperModel& m) const;
    bool isInstalled(const ai::WhisperModel& m) const;
    // Path of the installed model with this id, or of the best installed one when the id
    // is empty (small > base > tiny); empty if none.
    QString installedPath(const QString& id = {}) const;
    bool anyInstalled() const { return !installedPath().isEmpty(); }

    // Starts a download (asynchronous). False if another download is running.
    bool download(const ai::WhisperModel& m);
    void cancel();
    bool busy() const { return reply_ != nullptr; }
    QString downloadingId() const { return busy() ? QString::fromStdString(current_->id) : QString(); }
    bool remove(const ai::WhisperModel& m, QString* error = nullptr);

signals:
    void progress(const QString& id, qint64 received, qint64 total);
    void finished(const QString& id, bool ok, const QString& message);
    void changed();  // installed set changed

private:
    void onReadyRead();
    void onFinished();
    void fail(const QString& message);

    QString dir_;
    QNetworkAccessManager* net_ = nullptr;
    QNetworkReply* reply_ = nullptr;
    std::optional<ai::WhisperModel> current_;
    std::unique_ptr<QFile> part_;
    std::unique_ptr<QCryptographicHash> hash_;
    qint64 received_ = 0;
    bool cancelled_ = false;
};

}  // namespace vela
