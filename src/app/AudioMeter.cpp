#include "AudioMeter.h"

#include <QMouseEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <utility>

namespace vela {

namespace {
constexpr double kPeakFallDbPerSec = 24.0;
constexpr double kHoldFallDbPerSec = 20.0;
constexpr qint64 kHoldMs = 1500;
constexpr int kScaleW = 20, kBarW = 9, kGap = 2, kClipH = 6;

QColor zoneColor(double db) {
    if (db >= -6) return QColor(0xe5, 0x53, 0x4b);
    if (db >= -18) return QColor(0xe6, 0xc8, 0x4a);
    return QColor(0x3e, 0xc4, 0x6d);
}
}  // namespace

AudioMeter::AudioMeter(QWidget* parent) : QWidget(parent) {
    setObjectName("audioMeter");
    setToolTip(tr("Audio levels (dBFS): bar = RMS, top = peak, line = peak hold.\nClick to reset the clip indicators."));
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    clock_.start();
}

void AudioMeter::resetClip() {
    ch_[0].clip = ch_[1].clip = false;
    update();
}

void AudioMeter::setLevels(double peakLeftDb, double peakRightDb, double rmsLeftDb, double rmsRightDb) {
    const qint64 now = clock_.elapsed();
    const double dt = std::clamp(double(now - last_), 0.0, 500.0) / 1000.0;
    last_ = now;
    ++updates_;
    const double peaks[2] = {peakLeftDb, peakRightDb}, rms[2] = {rmsLeftDb, rmsRightDb};
    for (int c = 0; c < 2; ++c) {
        Channel& ch = ch_[c];
        ch.peak = std::max(peaks[c], ch.peak - kPeakFallDbPerSec * dt);
        ch.rms = rms[c];
        if (peaks[c] >= ch.hold) {
            ch.hold = peaks[c];
            ch.holdSince = now;
        } else if (now - ch.holdSince > kHoldMs) {
            ch.hold = std::max(ch.peak, ch.hold - kHoldFallDbPerSec * dt);
        }
        if (peaks[c] >= kClipDb) ch.clip = true;
    }
    update();
}

void AudioMeter::mousePressEvent(QMouseEvent* e) {
    resetClip();
    e->accept();
}

void AudioMeter::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(0x1b, 0x1b, 0x1f));
    const int top = kClipH + 3, bottom = height() - 3;
    const int h = std::max(1, bottom - top);
    auto dbToY = [&](double db) {
        const double f = std::clamp((db - kMinDb) / -kMinDb, 0.0, 1.0);
        return bottom - int(std::lround(f * h));
    };
    // Scale
    QFont f = font();
    f.setPointSizeF(std::max(6.0, f.pointSizeF() * 0.7));
    p.setFont(f);
    const int textH = QFontMetrics(f).height();
    int lastY = -1000;
    for (int db : {0, -6, -12, -18, -24, -36, -48, -60}) {
        const int y = dbToY(db);
        if (std::abs(y - lastY) < textH) continue;
        lastY = y;
        p.setPen(QColor(0x8a, 0x8a, 0x92));
        p.drawText(QRect(0, y - textH / 2, kScaleW - 3, textH), Qt::AlignRight | Qt::AlignVCenter, QString::number(-db));
        p.setPen(QColor(0x3a, 0x3a, 0x40));
        p.drawLine(kScaleW - 2, y, width(), y);
    }
    // Bars
    for (int c = 0; c < 2; ++c) {
        const Channel& ch = ch_[c];
        const int x = kScaleW + c * (kBarW + kGap);
        p.fillRect(QRect(x, top, kBarW, h + 1), QColor(0x26, 0x26, 0x2b));
        // Coloured zones up to the level, the peak part (above RMS) translucent.
        auto fillTo = [&](double db, int alpha) {
            const int yLevel = dbToY(db);
            for (auto [lo, hi] : {std::pair{kMinDb, -18.0}, std::pair{-18.0, -6.0}, std::pair{-6.0, 0.0}}) {
                if (db <= lo) break;
                const int y0 = dbToY(std::min(db, hi)), y1 = dbToY(lo);
                QColor col = zoneColor(lo);
                col.setAlpha(alpha);
                p.fillRect(QRect(x, std::max(y0, yLevel), kBarW, y1 - std::max(y0, yLevel)), col);
            }
        };
        if (ch.peak > kMinDb) fillTo(ch.peak, 110);
        if (ch.rms > kMinDb) fillTo(ch.rms, 255);
        if (ch.hold > kMinDb) {
            p.fillRect(QRect(x, dbToY(ch.hold) - 1, kBarW, 2), ch.hold >= -6 ? zoneColor(0) : QColor(0xf0, 0xf0, 0xf0));
        }
        p.fillRect(QRect(x, 1, kBarW, kClipH), ch.clip ? QColor(0xff, 0x30, 0x30) : QColor(0x40, 0x22, 0x22));
    }
}

}  // namespace vela
