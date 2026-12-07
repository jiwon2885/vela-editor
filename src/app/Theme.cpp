#include "Theme.h"

#include <QApplication>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QPalette>
#include <QStyleFactory>
#include <QWidget>

namespace vela::theme {

void apply(QApplication& app) {
    app.setStyle(QStyleFactory::create("Fusion"));
    // Professional editors use small, dense type: 12 pt on macOS (the system default is 13),
    // Windows keeps its 9 pt UI font.
    QFont f = app.font();
#ifdef Q_OS_MACOS
    f.setPointSizeF(12);
#endif
    app.setFont(f);

    QPalette p;
    p.setColor(QPalette::Window, windowBg());
    p.setColor(QPalette::WindowText, QColor(214, 214, 218));
    p.setColor(QPalette::Base, QColor(22, 22, 24));
    p.setColor(QPalette::AlternateBase, panelBg());
    p.setColor(QPalette::ToolTipBase, QColor(46, 46, 50));
    p.setColor(QPalette::ToolTipText, QColor(230, 230, 235));
    p.setColor(QPalette::Text, QColor(214, 214, 218));
    p.setColor(QPalette::Button, QColor(44, 44, 48));
    p.setColor(QPalette::ButtonText, QColor(218, 218, 222));
    p.setColor(QPalette::BrightText, Qt::white);
    p.setColor(QPalette::Highlight, accent());
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::Link, accent());
    p.setColor(QPalette::PlaceholderText, QColor(112, 112, 120));
    p.setColor(QPalette::Mid, QColor(20, 20, 22));
    p.setColor(QPalette::Dark, QColor(14, 14, 15));
    p.setColor(QPalette::Disabled, QPalette::Text, QColor(104, 104, 110));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(104, 104, 110));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(104, 104, 110));
    app.setPalette(p);
    // Dense controls, hairline separators and thin scroll bars (Final Cut Pro / Premiere Pro
    // proportions): panels are separated by 1 px dark lines, not by bevels or gaps.
    app.setStyleSheet(R"(
        QMainWindow::separator { background: #0e0e0f; width: 1px; height: 1px; }
        QSplitter::handle { background: #0e0e0f; }
        QSplitter::handle:horizontal { width: 1px; }
        QSplitter::handle:vertical { height: 1px; }
        QToolTip { border: 1px solid #3a3a40; padding: 3px 6px; }

        QWidget#panelHeader { background: #27272a; border-bottom: 1px solid #0e0e0f; }
        QLabel#panelTitle { color: #c8c8ce; font-weight: 600; padding: 0 2px; }
        QLabel#panelSubtitle { color: #86868e; }
        QWidget#viewerBar { background: #1f1f22; border-top: 1px solid #0e0e0f; }

        QToolBar { background: #232326; border: none; border-bottom: 1px solid #0e0e0f; spacing: 2px; padding: 1px 4px; }
        QToolBar::separator { background: #3a3a40; width: 1px; margin: 5px 4px; }
        QToolButton { padding: 2px 4px; border: 1px solid transparent; border-radius: 4px; color: #d4d4da; }
        QToolButton:hover { background: #34343a; }
        QToolButton:pressed { background: #2b2b30; }
        QToolButton:checked { background: #3b4660; border-color: #4a5878; }

        QPushButton { background: #313136; border: 1px solid #45454c; border-radius: 4px; padding: 2px 10px; min-height: 16px; }
        QPushButton:hover { background: #393940; }
        QPushButton:pressed { background: #2a2a2f; }
        QPushButton:default { border-color: #5a7fc0; }
        QPushButton:disabled { color: #68686e; border-color: #38383d; }

        QComboBox { background: #2c2c31; border: 1px solid #404047; border-radius: 4px; padding: 1px 18px 1px 6px; min-height: 16px; }
        QComboBox:hover { border-color: #55555d; }
        QComboBox::drop-down { border: none; width: 16px; }
        QComboBox QAbstractItemView { background: #2a2a2e; border: 1px solid #45454c; selection-background-color: #3d5a8c; }
        QLineEdit, QSpinBox, QDoubleSpinBox, QTimeEdit { background: #1a1a1c; border: 1px solid #3a3a40; border-radius: 4px; padding: 1px 4px; min-height: 16px; selection-background-color: #3d5a8c; }
        QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus { border-color: #5a7fc0; }
        QPlainTextEdit, QTextEdit { background: #1a1a1c; border: 1px solid #333338; border-radius: 4px; }

        QTabWidget::pane { border: none; }
        QTabBar { background: #232326; }
        QTabBar::tab { background: transparent; color: #9a9aa2; padding: 4px 10px; border: none; border-bottom: 2px solid transparent; }
        QTabBar::tab:hover { color: #d0d0d6; }
        QTabBar::tab:selected { color: #ececf0; border-bottom: 2px solid #5b8ee0; }

        QScrollBar:vertical { background: transparent; width: 9px; margin: 0; }
        QScrollBar:horizontal { background: transparent; height: 9px; margin: 0; }
        QScrollBar::handle { background: #47474e; border-radius: 3px; min-width: 24px; min-height: 24px; margin: 2px; }
        QScrollBar::handle:hover { background: #5c5c64; }
        QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
        QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

        QHeaderView::section { background: #26262a; color: #a4a4ac; border: none; border-right: 1px solid #1a1a1c; border-bottom: 1px solid #111113; padding: 2px 6px; }
        QListView, QTreeView, QTableView { border: none; background: #1c1c1e; alternate-background-color: #212124; }
        QListView::item:selected, QTreeView::item:selected { background: #34507e; color: white; }

        QMenu { background: #2a2a2e; border: 1px solid #45454c; padding: 4px 0; }
        QMenu::item { padding: 3px 22px 3px 20px; }
        QMenu::item:selected { background: #3d5a8c; }
        QMenu::separator { height: 1px; background: #3c3c42; margin: 4px 8px; }
        QMenuBar { background: #1e1e20; }
        QMenuBar::item { padding: 3px 8px; background: transparent; }
        QMenuBar::item:selected { background: #34343a; }

        QGroupBox { border: 1px solid #333338; border-radius: 4px; margin-top: 14px; padding-top: 6px; }
        QGroupBox::title { subcontrol-origin: margin; left: 8px; color: #a8a8b0; }
        QCheckBox::indicator, QRadioButton::indicator { width: 13px; height: 13px; }
        QSlider::groove:horizontal { height: 3px; background: #3a3a40; border-radius: 1px; }
        QSlider::sub-page:horizontal { background: #5b8ee0; border-radius: 1px; }
        QSlider::handle:horizontal { background: #d8d8de; width: 11px; height: 11px; margin: -4px 0; border-radius: 5px; }
        QProgressBar { background: #1a1a1c; border: 1px solid #333338; border-radius: 3px; text-align: center; max-height: 12px; font-size: 10px; }
        QProgressBar::chunk { background: #4f7fd0; border-radius: 2px; }

        QStatusBar { background: #1b1b1d; color: #8e8e96; border-top: 1px solid #0e0e0f; }
        QStatusBar::item { border: none; }
        QDockWidget::title { background: #27272a; padding: 3px 8px; color: #b8b8c0; }
        QLabel#timecode { font-family: Menlo, Consolas, monospace; font-size: 14px; color: #e8e8ec; padding: 0 4px; }
        QLabel#timecodeDuration { font-family: Menlo, Consolas, monospace; color: #7e7e86; }
    )");
}

PanelHeader panelHeader(const QString& title) {
    auto* w = new QWidget;
    w->setObjectName("panelHeader");
    w->setAttribute(Qt::WA_StyledBackground);
    w->setFixedHeight(kPanelHeaderHeight);
    auto* l = new QHBoxLayout(w);
    l->setContentsMargins(8, 0, 4, 0);
    l->setSpacing(4);
    auto* t = new QLabel(title);
    t->setObjectName("panelTitle");
    t->setTextInteractionFlags(Qt::NoTextInteraction);
    l->addWidget(t);
    l->addStretch(1);
    return {w, t, l};
}

}  // namespace vela::theme
