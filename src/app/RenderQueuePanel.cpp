#include "RenderQueuePanel.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace vela {

namespace {

enum Column { ColName, ColOutput, ColSettings, ColStatus, ColProgress, ColEta, ColCount };

QString formatSeconds(double secs) {
    if (secs < 0) return QStringLiteral("—");
    int s = int(secs + 0.5);
    return s >= 3600 ? QString("%1:%2:%3").arg(s / 3600).arg((s / 60) % 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0'))
                     : QString("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QChar('0'));
}

}  // namespace

RenderQueuePanel::RenderQueuePanel(RenderQueue* queue, QWidget* parent) : QWidget(parent, Qt::Window), queue_(queue) {
    setObjectName("renderQueuePanel");
    setWindowTitle(tr("Render Queue"));
    resize(860, 320);
    auto* lay = new QVBoxLayout(this);
    auto* note = new QLabel(tr("Each job renders the timeline as it was when it was queued, from the original media. "
                               "You can keep editing while jobs render."));
    note->setWordWrap(true);
    note->setStyleSheet("color: #a0a0a8;");
    lay->addWidget(note);
    table_ = new QTableWidget(0, ColCount);
    table_->setObjectName("renderQueueTable");
    table_->setHorizontalHeaderLabels({tr("Sequence"), tr("Output"), tr("Settings"), tr("Status"), tr("Progress"), tr("Remaining")});
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setSectionResizeMode(ColOutput, QHeaderView::Stretch);
    lay->addWidget(table_, 1);
    auto* row = new QHBoxLayout;
    cancel_ = new QPushButton(tr("Cancel Job"));
    cancel_->setObjectName("queueCancel");
    remove_ = new QPushButton(tr("Remove"));
    remove_->setObjectName("queueRemove");
    reveal_ = new QPushButton(tr("Reveal Output"));
    reveal_->setObjectName("queueReveal");
    clear_ = new QPushButton(tr("Clear Finished"));
    clear_->setObjectName("queueClear");
    row->addWidget(cancel_);
    row->addWidget(remove_);
    row->addWidget(reveal_);
    row->addStretch(1);
    row->addWidget(clear_);
    lay->addLayout(row);

    connect(cancel_, &QPushButton::clicked, this, [this] {
        if (int id = selectedJob()) queue_->cancel(id);
    });
    connect(remove_, &QPushButton::clicked, this, [this] {
        if (int id = selectedJob()) queue_->remove(id);
    });
    connect(reveal_, &QPushButton::clicked, this, [this] {
        if (const RenderJob* j = queue_->job(selectedJob())) revealFile(QString::fromStdString(j->settings.path));
    });
    connect(clear_, &QPushButton::clicked, queue_, &RenderQueue::clearFinished);
    connect(table_, &QTableWidget::itemSelectionChanged, this, &RenderQueuePanel::updateButtons);
    connect(queue_, &RenderQueue::changed, this, &RenderQueuePanel::refresh);
    refresh();
}

void RenderQueuePanel::refresh() {
    const auto& jobs = queue_->jobs();
    std::vector<int> ids;
    for (const auto& j : jobs) ids.push_back(j.id);
    const int keep = selectedJob();
    if (ids != rowIds_) {  // list changed: rebuild the rows
        table_->setRowCount(int(jobs.size()));
        for (int r = 0; r < int(jobs.size()); ++r) {
            for (int c = 0; c < ColCount; ++c)
                if (c != ColProgress) table_->setItem(r, c, new QTableWidgetItem);
            auto* bar = new QProgressBar;
            bar->setRange(0, 1000);
            bar->setTextVisible(true);
            table_->setCellWidget(r, ColProgress, bar);
        }
        rowIds_ = ids;
    }
    for (int r = 0; r < int(jobs.size()); ++r) {
        const RenderJob& j = jobs[size_t(r)];
        const QString out = QString::fromStdString(j.settings.path);
        table_->item(r, ColName)->setText(j.name);
        table_->item(r, ColOutput)->setText(QDir::toNativeSeparators(out));
        table_->item(r, ColOutput)->setToolTip(QDir::toNativeSeparators(out));
        table_->item(r, ColSettings)->setText(j.summary);
        table_->item(r, ColStatus)->setText(renderStatusName(j.status));
        table_->item(r, ColStatus)->setToolTip(j.message);
        table_->item(r, ColEta)->setText(j.status == RenderStatus::Rendering ? formatSeconds(j.eta)
                                                                             : j.finished() ? formatSeconds(j.elapsed) : QString());
        if (auto* bar = qobject_cast<QProgressBar*>(table_->cellWidget(r, ColProgress))) {
            bar->setValue(int(j.progress * 1000));
            bar->setFormat(QString("%1%").arg(int(j.progress * 100)));
        }
    }
    if (keep) selectJob(keep);
    updateButtons();
}

void RenderQueuePanel::selectJob(int id) {
    for (int r = 0; r < int(rowIds_.size()); ++r)
        if (rowIds_[size_t(r)] == id) {
            if (table_->currentRow() != r) table_->selectRow(r);
            return;
        }
}

int RenderQueuePanel::selectedJob() const {
    const int r = table_->currentRow();
    if (r < 0 || r >= int(rowIds_.size()) || table_->selectedItems().isEmpty()) return 0;
    return rowIds_[size_t(r)];
}

void RenderQueuePanel::updateButtons() {
    const RenderJob* j = queue_->job(selectedJob());
    cancel_->setEnabled(j && !j->finished());
    remove_->setEnabled(j && j->status != RenderStatus::Rendering);
    reveal_->setEnabled(j && j->status == RenderStatus::Done && QFileInfo::exists(QString::fromStdString(j->settings.path)));
    bool anyFinished = false;
    for (const auto& x : queue_->jobs()) anyFinished |= x.finished();
    clear_->setEnabled(anyFinished);
}

void RenderQueuePanel::revealFile(const QString& path) {
    const QString native = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
#if defined(Q_OS_WIN)
    QProcess::startDetached("explorer.exe", {"/select,", native});
#elif defined(Q_OS_MACOS)
    QProcess::startDetached("open", {"-R", native});
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
#endif
}

}  // namespace vela
