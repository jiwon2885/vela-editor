// Colour adjustment bar above the viewer (like iMovie's colour correction): three gradient
// sliders that edit the selected clips' "Color Adjust" effect directly.
//   Light:       black→white track, three handles — the middle one sets brightness (exposure),
//                the outer two move together to set contrast (closer = more contrast).
//   Saturation:  grey→vivid track.
//   Temperature: blue→orange track.
// A drag is one undo step and previews live; double-click a slider to reset it.
#pragma once

#include "vela/core/Model.h"

#include <QWidget>

#include <functional>
#include <vector>

class QLabel;
class QPushButton;

namespace vela {

class Document;

// A horizontal track painted with a colour gradient and one or more round handles at
// normalised positions (0..1). Handles move between `min` and `max` of their slot.
class AdjustSlider : public QWidget {
    Q_OBJECT
public:
    explicit AdjustSlider(QWidget* parent = nullptr);

    void setGradient(const std::vector<std::pair<double, QColor>>& stops);
    // Replaces the handles; `main` is drawn larger (the one a click on the track moves).
    void setHandles(const std::vector<double>& positions, int main);
    const std::vector<double>& handles() const { return pos_; }
    // Called while dragging handle `index` to `pos` (already clamped to 0..1); returns the
    // positions of all handles after the move (lets a slider couple handles).
    void setConstraint(std::function<std::vector<double>(int index, double pos, const std::vector<double>&)> f) {
        constrain_ = std::move(f);
    }
    bool dragging() const { return active_ >= 0; }

    QSize sizeHint() const override { return {150, 22}; }
    QSize minimumSizeHint() const override { return {80, 22}; }

signals:
    void dragStarted();
    void moved();  // handles() changed by the user
    void dragFinished();
    void resetRequested();  // double-click

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;

private:
    QRectF track() const;
    double toPos(double x) const;
    void moveActive(double x);

    std::vector<std::pair<double, QColor>> stops_;
    std::vector<double> pos_;
    int main_ = 0;
    int active_ = -1;
    double grabOffset_ = 0;
    std::function<std::vector<double>(int, double, const std::vector<double>&)> constrain_;
};

class ColorBar : public QWidget {
    Q_OBJECT
public:
    explicit ColorBar(Document* doc, QWidget* parent = nullptr);

    // Re-reads the selected clips (selection or model changed).
    void refresh();

    // Value mapping (public for tests): slider positions <-> Color Adjust parameters.
    static std::vector<double> lightHandles(double exposure, double contrast);
    static void lightValues(const std::vector<double>& handles, double* exposure, double* contrast);
    static double saturationPos(double saturation) { return saturation / 2.0; }
    static double temperaturePos(double temperature) { return (temperature + 1.0) / 2.0; }

    AdjustSlider* lightSlider() const { return light_; }
    AdjustSlider* saturationSlider() const { return sat_; }
    AdjustSlider* temperatureSlider() const { return temp_; }

signals:
    void statusMessage(const QString& text);

private:
    std::vector<ObjectId> targets() const;  // selected clips that can carry video effects
    // Sets the given Color Adjust parameters on every target (adds the effect when missing).
    void apply(const QString& label, const std::vector<std::pair<std::string, double>>& values, bool preview);
    void resetAll();
    void connectSlider(AdjustSlider* s, const QString& label, std::function<std::vector<std::pair<std::string, double>>()> values,
                       std::vector<std::pair<std::string, double>> defaults);

    Document* doc_;
    AdjustSlider* light_;
    AdjustSlider* sat_;
    AdjustSlider* temp_;
    QPushButton* resetAll_;
    QLabel* hint_;
    bool updating_ = false;
};

}  // namespace vela
