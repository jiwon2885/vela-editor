// Vertical stereo level meter: RMS bar with the peak level on top, a peak-hold tick
// (held 1.5 s, then falling), and a latching clip indicator (click to reset).
// Scale: -60..0 dBFS. Fed by PlaybackEngine::levelsChanged (~30 Hz); painting happens
// on the GUI thread only.
#pragma once

#include <QElapsedTimer>
#include <QWidget>

namespace vela {

class AudioMeter : public QWidget {
    Q_OBJECT
public:
    static constexpr double kMinDb = -60.0;
    static constexpr double kClipDb = -0.1;  // at or above: clip indicator latches

    explicit AudioMeter(QWidget* parent = nullptr);

    // Current displayed levels (after ballistics), dBFS.
    double peakDb(int ch) const { return ch_[ch & 1].peak; }
    double rmsDb(int ch) const { return ch_[ch & 1].rms; }
    double heldPeakDb(int ch) const { return ch_[ch & 1].hold; }
    bool clipped(int ch) const { return ch_[ch & 1].clip; }
    int updateCount() const { return updates_; }
    void resetClip();

    QSize sizeHint() const override { return {34, 200}; }
    QSize minimumSizeHint() const override { return {44, 60}; }

public slots:
    void setLevels(double peakLeftDb, double peakRightDb, double rmsLeftDb, double rmsRightDb);

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;

private:
    struct Channel {
        double peak = -120, rms = -120, hold = -120;
        qint64 holdSince = 0;  // ms (clock_)
        bool clip = false;
    };
    Channel ch_[2];
    QElapsedTimer clock_;
    qint64 last_ = 0;
    int updates_ = 0;
};

}  // namespace vela
