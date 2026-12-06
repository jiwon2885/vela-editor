#include "Theme.h"

#include <QApplication>
#include <QPalette>
#include <QStyleFactory>

namespace vela::theme {

void apply(QApplication& app) {
    app.setStyle(QStyleFactory::create("Fusion"));
    QPalette p;
    p.setColor(QPalette::Window, windowBg());
    p.setColor(QPalette::WindowText, QColor(220, 220, 225));
    p.setColor(QPalette::Base, QColor(24, 24, 27));
    p.setColor(QPalette::AlternateBase, panelBg());
    p.setColor(QPalette::ToolTipBase, QColor(50, 50, 55));
    p.setColor(QPalette::ToolTipText, QColor(230, 230, 235));
    p.setColor(QPalette::Text, QColor(220, 220, 225));
    p.setColor(QPalette::Button, QColor(48, 48, 53));
    p.setColor(QPalette::ButtonText, QColor(225, 225, 230));
    p.setColor(QPalette::BrightText, Qt::white);
    p.setColor(QPalette::Highlight, accent());
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::Link, accent());
    p.setColor(QPalette::PlaceholderText, QColor(120, 120, 128));
    p.setColor(QPalette::Disabled, QPalette::Text, QColor(110, 110, 116));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(110, 110, 116));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(110, 110, 116));
    app.setPalette(p);
    app.setStyleSheet(R"(
        QMainWindow::separator { background: #1a1a1d; width: 3px; height: 3px; }
        QDockWidget::title { background: #2b2b30; padding: 4px 8px; color: #b8b8c0; }
        QToolBar { background: #2a2a2f; border: none; spacing: 4px; padding: 3px; }
        QToolButton { padding: 4px 8px; border-radius: 4px; color: #dcdce2; }
        QToolButton:hover { background: #3a3a41; }
        QToolButton:checked { background: #44506a; }
        QStatusBar { background: #232327; color: #a0a0a8; }
        QListView, QTreeView { border: none; }
        QSplitter::handle { background: #18181b; }
        QGroupBox { border: 1px solid #3a3a40; border-radius: 4px; margin-top: 14px; padding-top: 6px; }
        QGroupBox::title { subcontrol-origin: margin; left: 8px; color: #a8a8b0; }
        QLabel#timecode { font-family: Menlo, Consolas, monospace; font-size: 15px; color: #e6e6ea; }
    )");
}

}  // namespace vela::theme
