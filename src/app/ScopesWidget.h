// Video scopes (histogram, waveform, RGB parade, vectorscope) of the viewer frame.
// Frames arrive from PlaybackEngine::frameReady; the scope is recomputed on the GUI
// thread at most ~10 times per second from a subsampled copy (renderScope is cheap).
#pragma once

#include "vela/media/Effects.h"

#include <QElapsedTimer>
#include <QImage>
#include <QWidget>

class QComboBox;
class QTimer;

namespace vela {

class ScopesWidget : public QWidget {
    Q_OBJECT
public:
    explicit ScopesWidget(QWidget* parent = nullptr);

    // Latest viewer frame (Format_RGBA8888). Cheap: stores it and schedules an update.
    void setFrame(const QImage& frame);
    void setScopeType(ScopeType t);
    ScopeType scopeType() const;
    // The rendered scope picture (null until a frame was processed while visible).
    QImage scopeImage() const { return scope_; }
    int updateCount() const { return updates_; }

protected:
    void paintEvent(QPaintEvent*) override;
    void showEvent(QShowEvent*) override;
    void resizeEvent(QResizeEvent*) override;

private:
    void schedule();
    void recompute();
    QRect scopeArea() const;

    QComboBox* type_;
    QTimer* timer_;
    QElapsedTimer sinceLast_;
    QImage frame_;
    QImage scope_;
    bool dirty_ = false;
    int updates_ = 0;
};

}  // namespace vela
