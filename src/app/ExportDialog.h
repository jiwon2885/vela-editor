#pragma once

#include "Document.h"

#include "vela/media/Export.h"

#include <QDialog>

class QComboBox;
class QLineEdit;
class QSpinBox;
class QLabel;

namespace vela {

class ExportDialog : public QDialog {
    Q_OBJECT
public:
    ExportDialog(SnapshotPtr snapshot, QString defaultPath, QWidget* parent = nullptr);
    // Runs the export with a progress dialog. Returns true on success.
    static bool runExport(SnapshotPtr snapshot, const ExportSettings& s, QWidget* parent, QString* message);
    ExportSettings settings() const;

private:
    void updateCodecState();
    void browse();

    SnapshotPtr snap_;
    QComboBox* codec_;
    QComboBox* size_;
    QSpinBox* bitrate_;
    QComboBox* audio_;
    QLineEdit* path_;
    QLabel* encoderInfo_;
};

}  // namespace vela
