#pragma once

#include "Document.h"

#include <QHash>
#include <QIcon>
#include <QWidget>

class QListWidget;
class QLineEdit;
class QComboBox;
class QThreadPool;

namespace vela {

class MediaBrowser : public QWidget {
    Q_OBJECT
public:
    explicit MediaBrowser(Document* doc, QWidget* parent = nullptr);
    ~MediaBrowser() override;
    std::vector<ObjectId> selectedAssets() const;
    // Selects and scrolls to the asset (Reveal in Browser); clears the search when it hides it.
    bool revealAsset(ObjectId id);

signals:
    void importRequested();
    void assetActivated(ObjectId id);
    void createProxiesRequested();  // for the selected assets
    void removeProxiesRequested();

private:
    void rebuild();
    void requestThumbnail(const Asset& a);

    Document* doc_;
    QListWidget* list_;
    QLineEdit* search_;
    QComboBox* sort_;
    QThreadPool* pool_;
    QHash<quint64, QIcon> thumbs_;
};

}  // namespace vela
