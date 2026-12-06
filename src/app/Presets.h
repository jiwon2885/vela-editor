// User presets kept in QSettings (per user, not per project):
//   * export presets: the export dialog's settings under a name, listed after the
//     built-in presets;
//   * effect presets: a clip's video and audio effect chains under a name, applied to
//     other clips from the Effects browser ("Presets" category).
#pragma once

#include "Document.h"

#include "vela/media/Export.h"

#include <QSize>
#include <QString>
#include <QStringList>

#include <vector>

namespace vela {

struct ExportPreset {
    QString name;
    VideoCodec codec = VideoCodec::H264;
    QSize size{0, 0};  // (0,0) = sequence size
    int mbps = 0;      // 0 = automatic
    int audio = 192000;  // AAC bitrate, 0 = no audio
    bool builtIn = false;
};
const std::vector<ExportPreset>& builtInExportPresets();
std::vector<ExportPreset> userExportPresets();
// Saves (or replaces, same name) a user preset. Names of built-in presets are refused.
bool saveUserExportPreset(const ExportPreset& p, QString* error = nullptr);
bool removeUserExportPreset(const QString& name);

struct EffectPreset {
    QString name;
    // Keyframe times are relative to the clip's first frame (local time - Clip::start),
    // so a preset animates the same way on any clip.
    std::vector<Effect> video, audio;
};
std::vector<EffectPreset> userEffectPresets();
const EffectPreset* findEffectPreset(const std::vector<EffectPreset>& all, const QString& name);
// Saves the effect chains of `clip` (which must have at least one effect) as `name`
// (replacing a preset of that name).
bool saveEffectPreset(const QString& name, const Clip& clip, QString* error = nullptr);
bool removeEffectPreset(const QString& name);
// Appends the preset's video effects to the clips that take video effects and its audio
// effects to the clips with audio (one undo step). Fails when no clip can take any.
EditResult applyEffectPreset(Document& doc, const EffectPreset& preset, const std::vector<ObjectId>& videoClips,
                             const std::vector<ObjectId>& audioClips);

}  // namespace vela
