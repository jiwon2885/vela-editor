// Vela's own vector icon set, drawn with QPainter (no bitmap or third-party assets).
// Icons render crisply at any device pixel ratio and follow the theme colours.
#pragma once

#include <QIcon>

namespace vela::icons {

enum class Id {
    GoStart, StepBack, Play, Pause, StepForward, GoEnd,
    SelectTool, TrimTool, BladeTool, RangeTool,
    Snapping, Skimming, ZoomIn, ZoomOut, ZoomFit,
    Append, Insert, Connect, Overwrite,
    ColorAdjust, Transform,
};

QIcon icon(Id id);

}  // namespace vela::icons
