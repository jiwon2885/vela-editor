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
#include <limits>

namespace vela {

namespace {

QColor argb(uint32_t c) { return QColor::fromRgba(c); }

}  // namespace

ImagePtr rasterizeTitle(const TitleSettings& t, int w, int h, int visibleChars) {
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
        // Typewriter: positions come from the full lines; only a prefix of the characters
        // (code points, line breaks not counted, as titleCharacterCount) is drawn.
        int budget = visibleChars < 0 ? std::numeric_limits<int>::max() : visibleChars;
        for (int i = 0; i < lines.size() && budget > 0; ++i) {
            QString line = lines[i];
            line.remove(QChar('\r'));
            double lw = fm.horizontalAdvance(line);
            double x = t.align == 0 ? ax : t.align == 2 ? ax - lw : ax - lw / 2.0;
            double baseline = ay - blockH / 2.0 + fm.ascent() + i * lineH;
            const QList<uint> cps = line.toUcs4();
            if (int(cps.size()) > budget) line = QString::fromUcs4(reinterpret_cast<const char32_t*>(cps.constData()), budget);
            budget -= std::min<int>(budget, int(cps.size()));
            path.addText(QPointF(x, baseline), font, line);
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

void installTitleRasterizer() {
    setTitleRasterizer([](const TitleSettings& t, int w, int h, int visibleChars) { return rasterizeTitle(t, w, h, visibleChars); });
}

}  // namespace vela
