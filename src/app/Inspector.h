#pragma once

#include "Document.h"

#include <QWidget>

class QLabel;
class QDoubleSpinBox;
class QCheckBox;
class QGroupBox;

namespace vela {

// Shows and edits the selected clip. Only parameters that the renderer and mixer
// actually apply are exposed.
class Inspector : public QWidget {
    Q_OBJECT
public:
    explicit Inspector(Document* doc, QWidget* parent = nullptr);

private:
    void refresh();
    void apply(const QString& label, const std::function<void(ClipSettings&)>& change);
    ObjectId current() const;

    Document* doc_;
    QLabel* title_;
    QLabel* details_;
    QGroupBox* videoBox_;
    QGroupBox* audioBox_;
    QCheckBox* enabled_;
    QDoubleSpinBox* opacity_;
    QDoubleSpinBox* scale_;
    QDoubleSpinBox* posX_;
    QDoubleSpinBox* posY_;
    QDoubleSpinBox* volume_;
    bool updating_ = false;
};

}  // namespace vela
