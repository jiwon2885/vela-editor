// Render Queue window: lists queued/rendering/finished exports with progress and ETA,
// and cancels, removes or reveals them. The queue keeps running when it is closed.
#pragma once

#include "RenderQueue.h"

#include <QWidget>

class QTableWidget;
class QPushButton;

namespace vela {

class RenderQueuePanel : public QWidget {
    Q_OBJECT
public:
    explicit RenderQueuePanel(RenderQueue* queue, QWidget* parent = nullptr);
    // Selects the row of a job (tests and "show the job just queued").
    void selectJob(int id);
    int selectedJob() const;
    // Shows the output file in the platform file manager.
    static void revealFile(const QString& path);

private:
    void refresh();
    void updateButtons();

    RenderQueue* queue_;
    QTableWidget* table_;
    QPushButton* cancel_;
    QPushButton* remove_;
    QPushButton* reveal_;
    QPushButton* clear_;
    std::vector<int> rowIds_;
};

}  // namespace vela
