#pragma once

#include "Document.h"

#include <QWidget>

#include <functional>
#include <optional>
#include <string>
#include <vector>

class QLabel;
class QDoubleSpinBox;
class QCheckBox;
class QComboBox;
class QFontComboBox;
class QGroupBox;
class QPlainTextEdit;
class QPushButton;
class QSlider;
class QToolButton;
class QVBoxLayout;

namespace vela {

class CurveEditor;
class StabilizeAnalyzer;

// Shows and edits the selected clip. Only parameters that the renderer and mixer
// actually apply are exposed. Animatable values show their value at the playhead;
// the diamond buttons add/remove keyframes at the playhead (clip-local time), and
// while a property has keyframes, editing it changes/creates the keyframe there.
class Inspector : public QWidget {
    Q_OBJECT
public:
    explicit Inspector(Document* doc, QWidget* parent = nullptr);

    // Timeline playhead (sequence time); drives keyframe editing and displayed values.
    void setPlayhead(Ticks t);
    Ticks playhead() const { return playhead_; }
    // Background analysis behind the stabilization effect's Analyze button (tests).
    StabilizeAnalyzer* stabilizer() const { return stab_; }

signals:
    void statusMessage(const QString& msg);

protected:
    bool eventFilter(QObject* obj, QEvent* ev) override;

private:
    struct PropRow {
        const char* prop;
        double ClipSettings::*field;
        double toUi;  // UI value = model value * toUi
        QString label;
        QDoubleSpinBox* spin = nullptr;
        QToolButton* key = nullptr;
    };
    struct ParamRow {
        bool audio = false;  // row of Clip::audioEffects (else Clip::effects)
        size_t effect = 0;
        std::string name;
        double min = 0, max = 1;
        QSlider* slider = nullptr;
        QDoubleSpinBox* spin = nullptr;
        QToolButton* key = nullptr;
    };
    struct EffectRow {
        QCheckBox* enabled = nullptr;
        QLabel* lutLabel = nullptr;
        CurveEditor* curves = nullptr;      // "curves" effect
        QPushButton* analyze = nullptr;     // "stabilize" effect: Analyze / Cancel
        QLabel* stabStatus = nullptr;
    };
    // One effect list editor: video effects (Clip::effects) or audio effects
    // (Clip::audioEffects). Widget object names are prefixed "fx" / "afx".
    struct FxSection {
        bool audio = false;
        QGroupBox* box = nullptr;
        QVBoxLayout* lay = nullptr;
        QWidget* list = nullptr;
        QLabel* empty = nullptr;
        std::string signature;
        std::vector<ParamRow> paramRows;
        std::vector<EffectRow> effectRows;
    };

    void refresh();
    void refreshValues(bool fromPlayhead);
    void buildFxSection(FxSection& sec, bool audio, QVBoxLayout* parentLayout);
    void rebuildEffects(FxSection& sec, const Clip& c);
    FxSection& section(bool audio) { return audio ? audioFx_ : videoFx_; }
    QWidget* makePropRow(PropRow& row, double lo, double hi, double step, int decimals, const QString& suffix);
    ObjectId current() const;
    std::optional<PlacedClip> placed() const;
    Ticks localTime(const PlacedClip& pc) const;
    bool playheadInside(const PlacedClip& pc) const;
    Ticks keyTolerance() const;

    void apply(const QString& label, const std::function<void(ClipSettings&)>& change);
    void setProp(const PropRow& row, double uiValue);
    void toggleKey(const PropRow& row);
    void editEffects(bool audio, const QString& label, const std::function<void(std::vector<Effect>&)>& change,
                     bool preview = false);
    void addEffect(bool audio, const std::string& type);
    void setParam(const ParamRow& row, double v, bool preview);
    void toggleParamKey(const ParamRow& row);
    void chooseLut(size_t effect);
    void setEffectData(size_t effect, const std::string& payload, const QString& label, bool preview);
    void analyzeStabilization(size_t effect);
    void updateStabilizeRows();
    void editTitle(const QString& label, const std::function<void(TitleSettings&)>& change);
    void commitTitleText();
    void pickColor(bool outline);
    void setSpeed(int index);
    void setSpeedMode(int index);
    void setPreservePitch(bool on);
    void rebuildSpeedSegments(const Clip& c);
    void setSegmentSpeed(size_t segment, Rational speed);
    void addSpeedSegmentAtPlayhead();
    void setTransitionFromUi(bool add);

    Document* doc_;
    Ticks playhead_ = 0;
    QLabel* title_;
    QLabel* details_;
    QCheckBox* enabled_;
    QGroupBox* videoBox_;
    QGroupBox* audioBox_;
    QGroupBox* speedBox_;
    QGroupBox* multicamBox_;
    QGroupBox* transBox_;
    QGroupBox* titleBox_;
    std::vector<PropRow> videoRows_;
    PropRow volumeRow_;
    QDoubleSpinBox* fadeIn_;
    QDoubleSpinBox* fadeOut_;
    QComboBox* speed_;
    // Speed ramp: Constant / Ramp mode, one row per speed segment, add at the playhead.
    QComboBox* speedMode_;
    QWidget* segmentRows_;
    QPushButton* addSegment_;
    QCheckBox* preservePitch_;   // Clip::preservePitch (retimed audio keeps its pitch)
    ObjectId rampUi_ = 0;        // clip shown in Ramp mode before it has segments
    std::string segmentsShown_;  // signature of the rows built (rebuilt only on change)
    // Multicam: active video / audio angle.
    QComboBox* videoAngle_;
    QComboBox* audioAngle_;
    QComboBox* blend_;
    // Transition
    QComboBox* transType_;
    QDoubleSpinBox* transDur_;
    QWidget* transTypeRow_;
    QWidget* transDurRow_;
    QPushButton* addTrans_;
    QPushButton* removeTrans_;
    // Title
    QPlainTextEdit* titleText_;
    QFontComboBox* titleFont_;
    QDoubleSpinBox* titleSize_;
    QPushButton* titleColor_;
    QDoubleSpinBox* titleOutline_;
    QPushButton* titleOutlineColor_;
    QCheckBox* titleShadow_;
    QCheckBox* titleBold_;
    QComboBox* titleAlign_;
    QDoubleSpinBox* titleX_;
    QDoubleSpinBox* titleY_;
    QComboBox* titleAnimIn_;
    QComboBox* titleAnimOut_;
    QDoubleSpinBox* titleAnimInDur_;
    QDoubleSpinBox* titleAnimOutDur_;
    bool titleDirty_ = false;
    ObjectId titleClip_ = 0;
    // Effects
    FxSection videoFx_;
    FxSection audioFx_;
    StabilizeAnalyzer* stab_ = nullptr;
    bool updating_ = false;
};

}  // namespace vela
