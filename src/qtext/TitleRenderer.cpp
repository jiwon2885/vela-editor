#include "TitleRenderer.h"

#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace vela {

namespace {

QColor argb(uint32_t c) { return QColor::fromRgba(c); }

}  // namespace

ImagePtr rasterizeTitle(const TitleSettings& t, int w, int h) {
    QImage canvas(w, h, QImage::Format_RGBA8888_Premultiplied);
    canvas.fill(Qt::transparent);
    {
        QPainter p(&canvas);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);
        QFont font(t.font.empty() ? QStringLiteral("Arial") : QString::fromStdString(t.font));
        font.setPixelSize(std::max(4, int(t.size * h)));
        font.setBold(t.bold);
        const QStringList lines = QString::fromStdString(t.text).split('\n');
        QFontMetricsF fm(font);
        const double lineH = fm.lineSpacing();
        double blockH = lineH * lines.size();
        // Anchor: (x, y) in normalised units, centre origin, +y up.
        const double ax = w / 2.0 + t.x * w;
        const double ay = h / 2.0 - t.y * h;
        QPainterPath path;
        for (int i = 0; i < lines.size(); ++i) {
            double lw = fm.horizontalAdvance(lines[i]);
            double x = t.align == 0 ? ax : t.align == 2 ? ax - lw : ax - lw / 2.0;
            double baseline = ay - blockH / 2.0 + fm.ascent() + i * lineH;
            path.addText(QPointF(x, baseline), font, lines[i]);
        }
        if (t.shadow) {
            QPainterPath shadow = path.translated(font.pixelSize() * 0.06, font.pixelSize() * 0.06);
            p.fillPath(shadow, QColor(0, 0, 0, 150));
        }
        if (t.outline > 0) {
            QPen pen(argb(t.outlineColor), t.outline * font.pixelSize() * 2.0);
            pen.setJoinStyle(Qt::RoundJoin);
            p.strokePath(path, pen);
        }
        p.fillPath(path, argb(t.color));
    }
    // Un-premultiply into the renderer's straight-alpha RGBA.
    QImage straight = canvas.convertToFormat(QImage::Format_RGBA8888);
    auto img = std::make_shared<Image>(w, h);
    for (int y = 0; y < h; ++y) std::memcpy(img->row(y), straight.constScanLine(y), size_t(w) * 4);
    img->hasAlpha = true;
    return img;
}

void ensureGuiApplication() {
    if (QGuiApplication::instance()) return;
    if (!std::getenv("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    static int argc = 1;
    static char name[] = "vela";
    static char* argv[] = {name, nullptr};
    static QGuiApplication* app = new QGuiApplication(argc, argv);  // lives for the process
    (void)app;
}

void installTitleRasterizer() { setTitleRasterizer(rasterizeTitle); }

}  // namespace vela
