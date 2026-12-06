#pragma once

#include "Document.h"
#include "Presets.h"

#include "vela/media/Export.h"

#include <QDialog>

class QComboBox;
class QLineEdit;
class QSpinBox;
class QLabel;
class QPushButton;

namespace vela {

class ExportDialog : public QDialog {
    Q_OBJECT
public:
    ExportDialog(SnapshotPtr snapshot, QString defaultPath, QWidget* parent = nullptr);
    // Runs the export with a progress dialog. Returns true on success.
    static bool runExport(SnapshotPtr snapshot, const ExportSettings& s, QWidget* parent, QString* message);
    ExportSettings settings() const;
    // True when the dialog was closed with "Add to Queue" (render in the background)
    // instead of "Export" (render now with a progress dialog).
    bool addToQueue() const { return queue_; }

    // Presets: built-in ones first, then the user's (saved in QSettings).
    QStringList presetNames() const;
    bool selectPreset(const QString& name);
    // Saves the current settings as a user preset (replaces one of the same name).
    bool saveUserPreset(const QString& name, QString* error = nullptr);
    bool deleteUserPreset(const QString& name);
    void setOutputPath(const QString& path);
    void setCodec(VideoCodec c);

private:
    void updateCodecState();
    void browse();
    void rebuildPresets(const QString& select = {});
    void applyPreset(const ExportPreset& p);

    SnapshotPtr snap_;
    QComboBox* preset_;
    QComboBox* codec_;
    QComboBox* size_;
    QSpinBox* bitrate_;
    QComboBox* audio_;
    QLineEdit* path_;
    QLabel* encoderInfo_;
    QPushButton* deletePreset_;
    std::vector<ExportPreset> presets_;  // combo rows 1.. (row 0 = Custom)
    bool queue_ = false;
};

}  // namespace vela
