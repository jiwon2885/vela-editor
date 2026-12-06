#pragma once

#include <QImage>
#include <QWidget>

namespace vela {

// Displays the current preview frame letterboxed on a neutral background.
class ViewerWidget : public QWidget {
    Q_OBJECT
public:
    explicit ViewerWidget(QWidget* parent = nullptr);
    void setFrame(const QImage& img);
    void setAspect(int w, int h);
    void setOverlayText(const QString& text);
    QSize sizeHint() const override { return {640, 360}; }
    QRect imageRect() const;

signals:
    void resized(QSize devicePixels);

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;

private:
    QImage frame_;
    int aspectW_ = 16, aspectH_ = 9;
    QString overlay_;
};

}  // namespace vela
