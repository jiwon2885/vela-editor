#include "MediaBrowser.h"

#include "TimelineWidget.h"

#include "vela/media/Media.h"

#include <QApplication>
#include <QComboBox>
#include <QDrag>
#include <QHBoxLayout>
#include <QFileDialog>
#include <QFileInfo>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QListWidget>
#include <QMimeData>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QThread>
#include <QThreadPool>
#include <QVBoxLayout>

namespace vela {

namespace {

constexpr int kRoleAssetId = Qt::UserRole + 1;
const QSize kThumb(128, 72);

class AssetList : public QListWidget {
public:
    using QListWidget::QListWidget;

protected:
    QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override {
        QStringList ids;
        for (auto* it : items) ids << QString::number(it->data(kRoleAssetId).toULongLong());
        auto* m = new QMimeData;
        m->setData(TimelineWidget::kAssetMime, ids.join(',').toUtf8());
        return m;
    }
    QStringList mimeTypes() const override { return {TimelineWidget::kAssetMime}; }
};

QString describe(const Asset& a) {
    const auto& m = a.info;
    QStringList parts;
    if (m.hasVideo)
        parts << QString("%1×%2").arg(m.width).arg(m.height)
              << (m.isStill ? MediaBrowser::tr("Still image") : QString("%1 fps").arg(QString::fromStdString(m.frameRate.toString())))
              << QString::fromStdString(m.videoCodec);
    if (m.hasAudio) parts << QString("%1 Hz %2ch %3").arg(m.sampleRate).arg(m.channels).arg(QString::fromStdString(m.audioCodec));
    if (!m.isStill) parts << QString::fromStdString(formatTimecode(m.duration, m.hasVideo ? m.frameRate : FrameRate(30, 1)));
    if (m.variableFrameRate) parts << QStringLiteral("VFR");
    return parts.join(" · ");
}

bool proxySupportedAsset(const Asset& a) { return a.online && a.info.hasVideo && !a.info.isStill; }

QString proxyLine(const Asset& a) {
    if (a.proxyPath.empty()) return QObject::tr("Proxy: none");
    return QFileInfo::exists(QString::fromStdString(a.proxyPath))
               ? QObject::tr("Proxy: %1").arg(QString::fromStdString(a.proxyPath))
               : QObject::tr("Proxy: missing (%1); the original is shown").arg(QString::fromStdString(a.proxyPath));
}

// Duration badge in the thumbnail's corner (like Final Cut Pro's browser).
void paintDurationBadge(QPainter& p, const QSize& area, const Asset& a) {
    if (a.info.isStill || a.info.duration <= 0) return;
    // Short form: minutes:seconds (or h:mm:ss), the way clip durations read at a glance.
    const int64_t secs = int64_t(ticksToSeconds(a.info.duration) + 0.5);
    const QString text = secs >= 3600 ? QString("%1:%2:%3").arg(secs / 3600).arg(secs / 60 % 60, 2, 10, QChar('0')).arg(secs % 60, 2, 10, QChar('0'))
                                      : QString("%1:%2").arg(secs / 60).arg(secs % 60, 2, 10, QChar('0'));
    QFont f = p.font();
    f.setPixelSize(10);
    p.setFont(f);
    const QFontMetrics fm(f);
    const QRect box(area.width() - fm.horizontalAdvance(text) - 10, area.height() - fm.height() - 6, fm.horizontalAdvance(text) + 6,
                    fm.height() + 2);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 160));
    p.drawRoundedRect(box, 3, 3);
    p.setPen(QColor(235, 235, 240));
    p.drawText(box, Qt::AlignCenter, text);
}

QIcon placeholderIcon(const Asset& a) {
    QPixmap pm(kThumb);
    pm.fill(a.info.hasVideo ? QColor(44, 52, 66) : QColor(40, 62, 52));
    QPainter p(&pm);
    p.setPen(QColor(170, 170, 180));
    p.drawText(pm.rect(), Qt::AlignCenter, a.info.hasVideo ? QStringLiteral("…") : QStringLiteral("♪ ") + MediaBrowser::tr("Audio"));
    paintDurationBadge(p, pm.size(), a);
    return QIcon(pm);
}

}  // namespace

MediaBrowser::MediaBrowser(Document* doc, QWidget* parent) : QWidget(parent), doc_(doc) {
    pool_ = new QThreadPool(this);
    pool_->setMaxThreadCount(2);  // bounded background work
    pool_->setThreadPriority(QThread::LowPriority);  // yields to playback
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(6, 6, 6, 6);
    auto* top = new QHBoxLayout;
    search_ = new QLineEdit;
    search_->setPlaceholderText(tr("Search media"));
    search_->setClearButtonEnabled(true);
    sort_ = new QComboBox;
    sort_->addItems({tr("Name"), tr("Duration"), tr("Imported")});
    auto* importBtn = new QPushButton(tr("Import…"));
    top->addWidget(search_, 1);
    top->addWidget(sort_);
    top->addWidget(importBtn);
    lay->addLayout(top);

    list_ = new AssetList;
    list_->setViewMode(QListView::IconMode);
    list_->setIconSize(kThumb);
    list_->setGridSize(QSize(kThumb.width() + 12, kThumb.height() + 30));
    list_->setResizeMode(QListView::Adjust);
    list_->setMovement(QListView::Static);
    list_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list_->setDragEnabled(true);
    list_->setDragDropMode(QAbstractItemView::DragOnly);
    list_->setWordWrap(true);
    lay->addWidget(list_, 1);

    connect(importBtn, &QPushButton::clicked, this, &MediaBrowser::importRequested);
    connect(search_, &QLineEdit::textChanged, this, &MediaBrowser::rebuild);
    connect(sort_, &QComboBox::currentIndexChanged, this, &MediaBrowser::rebuild);
    connect(doc_, &Document::assetsChanged, this, &MediaBrowser::rebuild);
    connect(doc_, &Document::mediaRelinked, this, [this] { thumbs_.clear(); });
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(list_, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QListWidgetItem* it = list_->itemAt(pos);
        if (!it) return;
        ObjectId id = it->data(kRoleAssetId).toULongLong();
        const Asset* a = doc_->project().findAsset(id);
        if (!a) return;
        QMenu menu(this);
        QAction* open = menu.addAction(tr("Open in Viewer"));
        QAction* relink = menu.addAction(a->online ? tr("Relink File…") : tr("Relink Missing File…"));
        menu.addSeparator();
        QAction* makeProxy = menu.addAction(tr("Create Proxy Media"));
        makeProxy->setEnabled(proxySupportedAsset(*a));
        QAction* dropProxy = menu.addAction(tr("Remove Proxy Media"));
        dropProxy->setEnabled(!a->proxyPath.empty());
        if (!it->isSelected()) {  // the commands act on the selection: include the clicked item
            list_->clearSelection();
            it->setSelected(true);
        }
        QAction* chosen = menu.exec(list_->viewport()->mapToGlobal(pos));
        if (chosen == open) emit assetActivated(id);
        if (chosen == makeProxy) emit createProxiesRequested();
        if (chosen == dropProxy) emit removeProxiesRequested();
        if (chosen == relink) {
            QString f = QFileDialog::getOpenFileName(this, tr("Relink %1").arg(QString::fromStdString(a->name)),
                                                     QFileInfo(QString::fromStdString(a->path)).absolutePath());
            if (f.isEmpty()) return;
            QString err;
            if (!doc_->relinkAsset(id, f, &err)) QMessageBox::warning(this, tr("Relink"), err);
        }
    });
    connect(list_, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem* it) { emit assetActivated(it->data(kRoleAssetId).toULongLong()); });
    rebuild();
}

MediaBrowser::~MediaBrowser() {
    pool_->clear();
    pool_->waitForDone();
}

bool MediaBrowser::revealAsset(ObjectId id) {
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < list_->count(); ++i) {
            QListWidgetItem* it = list_->item(i);
            if (it->data(kRoleAssetId).toULongLong() != id) continue;
            list_->clearSelection();
            it->setSelected(true);
            list_->setCurrentItem(it);
            list_->scrollToItem(it);
            return true;
        }
        if (search_->text().isEmpty()) break;
        search_->clear();  // the search hid it: show everything and look again
    }
    return false;
}

std::vector<ObjectId> MediaBrowser::selectedAssets() const {
    std::vector<ObjectId> ids;
    for (auto* it : list_->selectedItems()) ids.push_back(it->data(kRoleAssetId).toULongLong());
    return ids;
}

void MediaBrowser::rebuild() {
    auto selected = selectedAssets();
    list_->clear();
    std::vector<const Asset*> assets;
    QString q = search_->text().trimmed();
    for (const auto& [id, a] : doc_->project().assets)
        if (q.isEmpty() || QString::fromStdString(a.name).contains(q, Qt::CaseInsensitive)) assets.push_back(&a);
    int mode = sort_->currentIndex();
    std::stable_sort(assets.begin(), assets.end(), [mode](const Asset* x, const Asset* y) {
        if (mode == 1) return x->info.duration > y->info.duration;
        if (mode == 2) return x->id < y->id;
        return QString::fromStdString(x->name).compare(QString::fromStdString(y->name), Qt::CaseInsensitive) < 0;
    });
    for (const Asset* a : assets) {
        auto* it = new QListWidgetItem(QString::fromStdString(a->name));
        it->setData(kRoleAssetId, quint64(a->id));
        it->setToolTip(QString::fromStdString(a->path) + "\n" + describe(*a) + (a->online ? "" : tr("\nOFFLINE: file not found")) +
                       (a->info.hasVideo && !a->info.isStill ? "\n" + proxyLine(*a) : QString()));
        if (!a->proxyPath.empty()) it->setText(it->text() + QStringLiteral("  \u25C6"));  // has proxy media
        if (thumbs_.contains(a->id)) {
            it->setIcon(thumbs_.value(a->id));
        } else {
            it->setIcon(placeholderIcon(*a));
            if (a->info.hasVideo && a->online) requestThumbnail(*a);
        }
        if (!a->online) it->setForeground(QColor(220, 90, 90));
        list_->addItem(it);
        if (std::find(selected.begin(), selected.end(), a->id) != selected.end()) it->setSelected(true);
    }
}

void MediaBrowser::requestThumbnail(const Asset& a) {
    thumbs_.insert(a.id, placeholderIcon(a));  // mark as pending
    QPointer<MediaBrowser> self(this);
    std::string path = a.path;
    Ticks at = a.info.isStill ? 0 : a.info.duration / 10;
    ObjectId id = a.id;
    const Asset asset = a;
    pool_->start([self, path, at, id, asset] {
        // One picture per clip: the nearest keyframe is enough, with few threads.
        VideoDecoder dec;
        dec.setDecoderThreads(2);
        dec.setConversionThreads(1);
        dec.setKeyframesOnly(true);
        if (!dec.open(path)) return;
        ImagePtr img = dec.frameAt(at, kThumb.width(), kThumb.height());
        if (!img) return;
        // QPixmap is GUI-thread only: compose on a QImage here, convert on the main thread.
        QImage frame(img->pixels.data(), img->width, img->height, img->width * 4, QImage::Format_RGBA8888);
        QImage result(kThumb, QImage::Format_RGB32);
        result.fill(Qt::black);
        {
            QPainter p(&result);
            p.drawImage(QPoint((kThumb.width() - frame.width()) / 2, (kThumb.height() - frame.height()) / 2), frame);
            paintDurationBadge(p, kThumb, asset);
        }
        QMetaObject::invokeMethod(
            qApp,
            [self, id, result] {
                if (!self) return;
                self->thumbs_.insert(id, QIcon(QPixmap::fromImage(result)));
                for (int i = 0; i < self->list_->count(); ++i)
                    if (self->list_->item(i)->data(kRoleAssetId).toULongLong() == id)
                        self->list_->item(i)->setIcon(self->thumbs_.value(id));
            },
            Qt::QueuedConnection);
    });
}

}  // namespace vela
