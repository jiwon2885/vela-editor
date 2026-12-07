// Vela's own dark design system (colours, palette, widget style).
#pragma once

#include <QColor>
#include <QString>

class QApplication;
class QHBoxLayout;
class QLabel;
class QWidget;

namespace vela::theme {

void apply(QApplication& app);

// A panel's title bar (26 px, like Final Cut Pro's): `title` on the left; callers append
// controls to `layout`, which ends right-aligned after a stretch.
struct PanelHeader {
    QWidget* widget;
    QLabel* title;
    QHBoxLayout* layout;
};
PanelHeader panelHeader(const QString& title);
inline constexpr int kPanelHeaderHeight = 26;

inline QColor windowBg() { return {30, 30, 32}; }
inline QColor panelBg() { return {35, 35, 38}; }
inline QColor timelineBg() { return {26, 26, 29}; }
inline QColor primaryLaneBg() { return {33, 33, 37}; }
inline QColor rulerBg() { return {40, 40, 45}; }
inline QColor rulerLine() { return {86, 86, 94}; }
inline QColor rulerText() { return {170, 170, 178}; }
inline QColor clipVideo() { return {58, 98, 156}; }
inline QColor clipAudio() { return {48, 120, 88}; }
inline QColor clipGap() { return {46, 46, 50}; }
inline QColor clipOffline() { return {140, 46, 46}; }
inline QColor clipText() { return {236, 238, 242}; }
inline QColor textDim() { return {140, 140, 148}; }
inline QColor selection() { return {247, 196, 32}; }  // Final Cut Pro's selection yellow
inline QColor stem() { return {150, 150, 160}; }
inline QColor playhead() { return {238, 238, 240}; }
inline QColor skimmer() { return {226, 92, 82}; }
inline QColor snapGuide() { return {242, 170, 60}; }
inline QColor marker() { return {86, 160, 230}; }
inline QColor accent() { return {74, 140, 230}; }
inline QColor clipTitle() { return {118, 78, 168}; }
inline QColor clipCompound() { return {40, 122, 132}; }
inline QColor clipMulticam() { return {74, 88, 150}; }
// Angle Viewer frames: active video and audio angle, video only, audio only (like FCP's
// yellow / blue / green convention).
inline QColor angleBoth() { return {245, 197, 24}; }
inline QColor angleVideo() { return {61, 139, 253}; }
inline QColor angleAudio() { return {62, 207, 110}; }
inline QColor transitionBand() { return {236, 236, 242, 70}; }
inline QColor transitionLine() { return {236, 236, 242, 200}; }
inline QColor speedBadgeSlow() { return {230, 150, 60}; }
inline QColor speedBadgeFast() { return {90, 190, 120}; }
inline QColor keyframeTick() { return {250, 214, 90}; }

}  // namespace vela::theme
