// Qt-based title rasterizer (QtGui only; usable from worker threads on QImage).
// Requires a QGuiApplication instance (the app has one; the CLI and tests create an
// offscreen one via ensureGuiApplication()).
#pragma once

#include "vela/media/Render.h"

namespace vela {

ImagePtr rasterizeTitle(const TitleSettings& t, int w, int h);
// Creates an offscreen QGuiApplication if none exists (CLI/tests). Call on the main thread.
void ensureGuiApplication();
// Installs rasterizeTitle as the renderer's title rasterizer.
void installTitleRasterizer();

}  // namespace vela
