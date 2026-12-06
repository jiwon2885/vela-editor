#include "Presets.h"

#include "vela/core/ProjectIO.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QSettings>

namespace vela {

namespace {

constexpr const char* kExportKey = "presets/export";
constexpr const char* kEffectsKey = "presets/effects";

QJsonArray readArray(const char* key) {
    const QByteArray text = QSettings().value(key).toByteArray();
    if (text.isEmpty()) return {};
    const QJsonDocument d = QJsonDocument::fromJson(text);
    return d.isArray() ? d.array() : QJsonArray{};
}

void writeArray(const char* key, const QJsonArray& a) {
    QSettings().setValue(key, QJsonDocument(a).toJson(QJsonDocument::Compact));
}

void shiftKeys(std::vector<Effect>& fx, Ticks delta) {
    for (auto& e : fx)
        for (auto& [name, p] : e.params)
            for (auto& k : p.keys) k.t += delta;
}

}  // namespace

const std::vector<ExportPreset>& builtInExportPresets() {
    static const std::vector<ExportPreset> presets = {
        {QObject::tr("Web 1080p (H.264)"), VideoCodec::H264, QSize(1920, 1080), 12, 192000, true},
        {QObject::tr("Web 720p (H.264)"), VideoCodec::H264, QSize(1280, 720), 6, 192000, true},
        {QObject::tr("High quality 4K (HEVC)"), VideoCodec::HEVC, QSize(3840, 2160), 40, 320000, true},
        {QObject::tr("Master (ProRes 422 HQ)"), VideoCodec::ProRes422HQ, QSize(0, 0), 0, 320000, true},
        {QObject::tr("Sequence settings (H.264)"), VideoCodec::H264, QSize(0, 0), 0, 192000, true},
    };
    return presets;
}

std::vector<ExportPreset> userExportPresets() {
    std::vector<ExportPreset> out;
    for (const QJsonValue& v : readArray(kExportKey)) {
        const QJsonObject o = v.toObject();
        ExportPreset p;
        p.name = o.value("name").toString();
        if (p.name.isEmpty()) continue;
        const int codec = o.value("codec").toInt();
        if (codec < 0 || codec > int(VideoCodec::ProRes422Proxy)) continue;
        p.codec = VideoCodec(codec);
        p.size = QSize(o.value("width").toInt(), o.value("height").toInt());
        p.mbps = o.value("mbps").toInt();
        p.audio = o.value("audio").toInt();
        out.push_back(p);
    }
    return out;
}

bool saveUserExportPreset(const ExportPreset& p, QString* error) {
    const QString name = p.name.trimmed();
    if (name.isEmpty()) {
        if (error) *error = QObject::tr("Enter a name for the preset.");
        return false;
    }
    for (const auto& b : builtInExportPresets())
        if (b.name.compare(name, Qt::CaseInsensitive) == 0) {
            if (error) *error = QObject::tr("\"%1\" is a built-in preset; choose another name.").arg(name);
            return false;
        }
    QJsonArray out;
    for (const QJsonValue& v : readArray(kExportKey))
        if (v.toObject().value("name").toString() != name) out.append(v);
    out.append(QJsonObject{{"name", name},
                           {"codec", int(p.codec)},
                           {"width", p.size.width()},
                           {"height", p.size.height()},
                           {"mbps", p.mbps},
                           {"audio", p.audio}});
    writeArray(kExportKey, out);
    return true;
}

bool removeUserExportPreset(const QString& name) {
    QJsonArray out;
    bool removed = false;
    for (const QJsonValue& v : readArray(kExportKey)) {
        if (v.toObject().value("name").toString() == name) removed = true;
        else out.append(v);
    }
    if (removed) writeArray(kExportKey, out);
    return removed;
}

std::vector<EffectPreset> userEffectPresets() {
    std::vector<EffectPreset> out;
    for (const QJsonValue& v : readArray(kEffectsKey)) {
        const QJsonObject o = v.toObject();
        EffectPreset p;
        p.name = o.value("name").toString();
        if (p.name.isEmpty()) continue;
        if (!effectChainFromJson(o.value("chain").toString().toStdString(), p.video, p.audio)) continue;
        out.push_back(std::move(p));
    }
    return out;
}

const EffectPreset* findEffectPreset(const std::vector<EffectPreset>& all, const QString& name) {
    for (const auto& p : all)
        if (p.name == name) return &p;
    return nullptr;
}

bool saveEffectPreset(const QString& name, const Clip& clip, QString* error) {
    const QString n = name.trimmed();
    if (n.isEmpty()) {
        if (error) *error = QObject::tr("Enter a name for the preset.");
        return false;
    }
    if (clip.effects.empty() && clip.audioEffects.empty()) {
        if (error) *error = QObject::tr("The clip has no effects to save.");
        return false;
    }
    std::vector<Effect> video = clip.effects, audio = clip.audioEffects;
    shiftKeys(video, -clip.start);
    shiftKeys(audio, -clip.start);
    QJsonArray out;
    for (const QJsonValue& v : readArray(kEffectsKey))
        if (v.toObject().value("name").toString() != n) out.append(v);
    out.append(QJsonObject{{"name", n}, {"chain", QString::fromStdString(effectChainToJson(video, audio))}});
    writeArray(kEffectsKey, out);
    return true;
}

bool removeEffectPreset(const QString& name) {
    QJsonArray out;
    bool removed = false;
    for (const QJsonValue& v : readArray(kEffectsKey)) {
        if (v.toObject().value("name").toString() == name) removed = true;
        else out.append(v);
    }
    if (removed) writeArray(kEffectsKey, out);
    return removed;
}

EditResult applyEffectPreset(Document& doc, const EffectPreset& preset, const std::vector<ObjectId>& videoClips,
                             const std::vector<ObjectId>& audioClips) {
    const bool anyVideo = !preset.video.empty() && !videoClips.empty();
    const bool anyAudio = !preset.audio.empty() && !audioClips.empty();
    if (!anyVideo && !anyAudio)
        return EditResult::fail(QObject::tr("Select clips that can take the preset's effects").toStdString());
    return doc.edit(QObject::tr("Apply Preset %1").arg(preset.name), [&](Timeline& tl) -> EditResult {
        if (!preset.video.empty())
            for (ObjectId id : videoClips) {
                auto pc = tl.find(id);
                if (!pc) continue;
                std::vector<Effect> add = preset.video;
                shiftKeys(add, pc->clip->start);
                std::vector<Effect> fx = pc->clip->effects;
                fx.insert(fx.end(), add.begin(), add.end());
                if (auto r = tl.setEffects(id, std::move(fx)); !r) return r;
            }
        if (!preset.audio.empty())
            for (ObjectId id : audioClips) {
                auto pc = tl.find(id);
                if (!pc) continue;
                std::vector<Effect> add = preset.audio;
                shiftKeys(add, pc->clip->start);
                std::vector<Effect> fx = pc->clip->audioEffects;
                fx.insert(fx.end(), add.begin(), add.end());
                if (auto r = tl.setAudioEffects(id, std::move(fx)); !r) return r;
            }
        return {};
    });
}

}  // namespace vela
