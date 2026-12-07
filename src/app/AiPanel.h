// AI panel: on-device analysis and editing assistants (silence, scenes, loudness,
// shorts, captions, filler words) plus a local natural-language command line.
//
// Every result is applied as one ordinary, undoable edit through Document::edit (Create
// Short adds a new sequence instead). Long analyses run on a worker thread behind a
// progress dialog with Cancel; the worker only reads an immutable Snapshot. Speech
// features need a downloaded model and are disabled (with the reason as tooltip) without
// one. Nothing is sent over the network except an explicit model download.
#pragma once

#include "Document.h"

#include "vela/ai/Audio.h"
#include "vela/ai/Transcribe.h"

#include <QWidget>

#include <functional>
#include <optional>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;

namespace vela {

class ModelManager;

class AiPanel : public QWidget {
    Q_OBJECT
public:
    AiPanel(Document* doc, ModelManager* models, std::function<Ticks()> playhead, QWidget* parent = nullptr);

    // Feature entry points (buttons, the AI menu, commands and tests). They return true
    // when they changed the project (or, for Measure, produced a measurement).
    bool removeSilence();
    bool detectScenes();
    bool measureLoudness();
    bool normalizeLoudness(std::optional<double> targetLufs = {});
    bool createShort(std::optional<double> seconds = {});
    // `translate` overrides the panel's "Translate to English" option.
    bool addCaptions(const QString& language = {}, std::optional<bool> translate = {});
    // The transcription options Add Captions uses (model, spoken language, translation).
    ai::TranscribeOptions captionOptions(const QString& language = {}) const;
    bool removeFillers(const QString& language = {});
    bool setSpeed(double factor);
    bool fade(bool fadeIn, double seconds);
    // Parses and runs a natural-language command (Korean or English).
    bool runCommand(const QString& text);

    // Whether speech features can run, and why not.
    bool speechReady(QString* why = nullptr) const;
    QStringList logLines() const;

    // Test hooks replacing the modal confirmation and filler review dialogs.
    using ConfirmFn = std::function<bool(const QString& title, const QString& text)>;
    void setConfirmHandler(ConfirmFn f) { confirm_ = std::move(f); }
    using ReviewFn = std::function<bool(const std::vector<ai::FillerHit>& hits, std::vector<bool>& keep)>;
    void setFillerReviewer(ReviewFn f) { review_ = std::move(f); }

signals:
    void statusMessage(const QString& msg);
    void sequenceAdded();

private:
    bool runJob(const QString& title, const std::function<bool(const ai::ProgressFn&)>& work);
    bool ask(const QString& title, const QString& text);
    bool reviewFillers(const std::vector<ai::FillerHit>& hits, std::vector<bool>& keep);
    void log(const QString& line);
    void updateState();
    void rebuildModelRows();
    void downloadModel(const ai::WhisperModel& m);
    std::vector<ObjectId> clipTargets(int kind) const;  // 0 media, 1 video media (moving), 2 media or title
    QString modelPath() const;
    QString seconds(Ticks t) const;

    Document* doc_;
    ModelManager* models_;
    std::function<Ticks()> playhead_;
    ConfirmFn confirm_;
    ReviewFn review_;

    QLineEdit* command_ = nullptr;
    QDoubleSpinBox* threshold_ = nullptr;
    QDoubleSpinBox* minSilence_ = nullptr;
    QDoubleSpinBox* padding_ = nullptr;
    QComboBox* loudTarget_ = nullptr;
    QSpinBox* shortSeconds_ = nullptr;
    QCheckBox* reframe_ = nullptr;
    QComboBox* model_ = nullptr;
    QComboBox* language_ = nullptr;
    QCheckBox* translate_ = nullptr;
    QComboBox* scope_ = nullptr;
    QPushButton* silenceBtn_ = nullptr;
    QPushButton* scenesBtn_ = nullptr;
    QPushButton* measureBtn_ = nullptr;
    QPushButton* normalizeBtn_ = nullptr;
    QPushButton* shortBtn_ = nullptr;
    QPushButton* captionsBtn_ = nullptr;
    QPushButton* fillersBtn_ = nullptr;
    QWidget* modelRows_ = nullptr;
    QPlainTextEdit* log_ = nullptr;
    struct ModelRow {
        QString id;
        QLabel* state = nullptr;
        QPushButton* action = nullptr;
        QProgressBar* bar = nullptr;
    };
    std::vector<ModelRow> rows_;
};

}  // namespace vela
