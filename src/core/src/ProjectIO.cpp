#include "vela/core/ProjectIO.h"
#include "vela/core/Timeline.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <random>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using nlohmann::json;

namespace vela {

std::filesystem::path pathFromUtf8(const std::string& s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

std::string pathToUtf8(const std::filesystem::path& p) {
    auto u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

namespace {

constexpr const char* kFormatTag = "vela.project";

const char* kindName(ClipKind k) {
    switch (k) {
        case ClipKind::Media: return "media";
        case ClipKind::Gap: return "gap";
        case ClipKind::Storyline: return "storyline";
        case ClipKind::Title: return "title";
        case ClipKind::Compound: return "compound";
        case ClipKind::Multicam: return "multicam";
    }
    return "media";
}

ClipKind kindFromName(const std::string& s) {
    if (s == "gap") return ClipKind::Gap;
    if (s == "storyline") return ClipKind::Storyline;
    if (s == "title") return ClipKind::Title;
    if (s == "compound") return ClipKind::Compound;
    if (s == "multicam") return ClipKind::Multicam;
    return ClipKind::Media;
}

json rationalJson(const Rational& r) { return json::array({r.num, r.den}); }
Rational rationalFrom(const json& j) {
    Rational r{j.at(0).get<int64_t>(), j.at(1).get<int64_t>()};
    if (r.den <= 0) throw std::runtime_error("invalid rational number");
    return r;
}

// JSON has no NaN/inf (nlohmann writes null, which then fails to load): never store them.
double fin(double v) { return std::isfinite(v) ? v : 0.0; }

json keyframesJson(const std::vector<Keyframe>& keys) {
    json a = json::array();
    for (const auto& k : keys) a.push_back({k.t, fin(k.v), int(k.interp)});
    return a;
}

std::vector<Keyframe> keyframesFrom(const json& a) {
    std::vector<Keyframe> keys;
    for (const auto& k : a) keys.push_back({k.at(0).get<Ticks>(), k.at(1).get<double>(), Interp(std::clamp(k.at(2).get<int>(), 0, 2))});
    std::stable_sort(keys.begin(), keys.end(), [](const Keyframe& x, const Keyframe& y) { return x.t < y.t; });  // evaluation assumes order
    return keys;
}

// Video and audio effect lists share one representation.
json effectsJson(const std::vector<Effect>& effects) {
    json fx = json::array();
    for (const auto& e : effects) {
        json je{{"type", e.type}, {"enabled", e.enabled}};
        if (!e.data.empty()) je["data"] = e.data;
        json params = json::object();
        for (const auto& [name, p] : e.params) {
            json jp{{"value", fin(p.value)}};
            if (!p.keys.empty()) jp["keys"] = keyframesJson(p.keys);
            params[name] = std::move(jp);
        }
        je["params"] = std::move(params);
        fx.push_back(std::move(je));
    }
    return fx;
}

std::vector<Effect> effectsFrom(const json& a) {
    std::vector<Effect> out;
    for (const auto& je : a) {
        Effect e;
        e.type = je.value("type", "");
        e.enabled = je.value("enabled", true);
        e.data = je.value("data", "");
        if (je.contains("params"))
            for (const auto& [name, jp] : je["params"].items()) {
                EffectParam p;
                p.value = jp.value("value", 0.0);
                if (jp.contains("keys")) p.keys = keyframesFrom(jp["keys"]);
                e.params[name] = std::move(p);
            }
        out.push_back(std::move(e));
    }
    return out;
}

json clipJson(const Clip& c) {
    json j;
    j["id"] = c.id;
    j["kind"] = kindName(c.kind);
    if (c.kind == ClipKind::Media) j["asset"] = c.assetId;
    if (c.isCompound()) j["compound"] = c.compoundId;
    if (c.isMulticam()) j["multicam"] = {{"id", c.multicamId}, {"video", c.videoAngle}, {"audio", c.audioAngle}};
    j["name"] = c.name;
    if (c.lane != 0) {
        j["lane"] = c.lane;
        j["offset"] = c.offset;
    }
    j["start"] = c.start;
    j["duration"] = c.duration;
    const auto& s = c.settings;
    if (!(s == ClipSettings{})) {
        j["settings"] = {{"enabled", s.enabled},       {"video", s.videoEnabled},      {"audio", s.audioEnabled},
                         {"volumeDb", fin(s.volumeDb)}, {"opacity", fin(s.opacity)},    {"scale", fin(s.scale)},
                         {"positionX", fin(s.positionX)}, {"positionY", fin(s.positionY)}, {"rotation", fin(s.rotationDeg)},
                         {"fadeIn", s.fadeIn},         {"fadeOut", s.fadeOut}};
        if (s.blendMode != BlendMode::Normal) j["settings"]["blend"] = blendModeName(s.blendMode);  // absent = normal
        if (!s.keyframes.empty()) {
            json k = json::object();
            for (const auto& [name, keys] : s.keyframes) k[name] = keyframesJson(keys);
            j["settings"]["keyframes"] = std::move(k);
        }
    }
    if (!c.effects.empty()) j["effects"] = effectsJson(c.effects);
    if (!c.audioEffects.empty()) j["audioEffects"] = effectsJson(c.audioEffects);
    if (c.kind == ClipKind::Title) {
        const auto& t = c.title;
        j["title"] = {{"text", t.text},     {"font", t.font},       {"size", t.size},
                      {"color", t.color},   {"outline", t.outline}, {"outlineColor", t.outlineColor},
                      {"shadow", t.shadow}, {"bold", t.bold},       {"align", t.align},
                      {"x", t.x},           {"y", t.y}};
        // Animations only when used: files without them stay identical to earlier versions
        // (older builds ignore the keys and show the title static).
        if (t.animIn != TextAnimation::None) {
            j["title"]["animIn"] = textAnimationName(t.animIn);
            j["title"]["animInDuration"] = t.animInDuration;
        }
        if (t.animOut != TextAnimation::None) {
            j["title"]["animOut"] = textAnimationName(t.animOut);
            j["title"]["animOutDuration"] = t.animOutDuration;
        }
    }
    if (c.transitionOut > 0) j["transition"] = {{"duration", c.transitionOut}, {"type", c.transitionType}};
    if (c.isRetimed()) {
        j["retime"] = {{"speed", rationalJson(c.speed)}, {"anchor", c.retimeAnchor}, {"mediaAnchor", c.mediaAnchor}};
        if (!c.speedRamp.empty()) {  // format 4: [[begin, num, den], ...]
            json r = json::array();
            for (const auto& sg : c.speedRamp) r.push_back({sg.begin, sg.speed.num, sg.speed.den});
            j["retime"]["ramp"] = std::move(r);
        }
    }
    if (!c.preservePitch) j["preservePitch"] = false;  // format 5 (absent = on)
    if (!c.anchored.empty()) {
        json a = json::array();
        for (const auto& x : c.anchored) a.push_back(clipJson(x));
        j["anchored"] = std::move(a);
    }
    if (!c.spine.empty()) {
        json a = json::array();
        for (const auto& x : c.spine) a.push_back(clipJson(x));
        j["spine"] = std::move(a);
    }
    return j;
}

Clip clipFrom(const json& j) {
    Clip c;
    c.id = j.at("id").get<ObjectId>();
    c.kind = kindFromName(j.value("kind", "media"));
    c.assetId = j.value("asset", ObjectId(0));
    c.compoundId = j.value("compound", ObjectId(0));
    if (j.contains("multicam")) {
        const auto& m = j["multicam"];
        c.multicamId = m.value("id", ObjectId(0));
        c.videoAngle = m.value("video", ObjectId(0));
        c.audioAngle = m.value("audio", ObjectId(0));
    }
    c.name = j.value("name", "");
    c.lane = j.value("lane", 0);
    c.offset = j.value("offset", Ticks(0));
    c.start = j.value("start", Ticks(0));
    c.duration = j.at("duration").get<Ticks>();
    if (j.contains("settings")) {
        const auto& s = j["settings"];
        auto& o = c.settings;
        o.enabled = s.value("enabled", true);
        o.videoEnabled = s.value("video", true);
        o.audioEnabled = s.value("audio", true);
        o.volumeDb = s.value("volumeDb", 0.0);
        o.opacity = s.value("opacity", 1.0);
        o.scale = s.value("scale", 1.0);
        o.positionX = s.value("positionX", 0.0);
        o.positionY = s.value("positionY", 0.0);
        o.rotationDeg = s.value("rotation", 0.0);
        o.fadeIn = s.value("fadeIn", Ticks(0));
        o.fadeOut = s.value("fadeOut", Ticks(0));
        o.blendMode = blendModeFromName(s.value("blend", std::string("normal")));
        if (s.contains("keyframes"))
            for (const auto& [name, keys] : s["keyframes"].items()) o.keyframes[name] = keyframesFrom(keys);
    }
    if (j.contains("effects")) c.effects = effectsFrom(j["effects"]);
    if (j.contains("audioEffects")) c.audioEffects = effectsFrom(j["audioEffects"]);  // absent (older files) = none
    if (j.contains("title")) {
        const auto& jt = j["title"];
        auto& t = c.title;
        t.text = jt.value("text", t.text);
        t.font = jt.value("font", t.font);
        t.size = jt.value("size", t.size);
        t.color = jt.value("color", t.color);
        t.outline = jt.value("outline", t.outline);
        t.outlineColor = jt.value("outlineColor", t.outlineColor);
        t.shadow = jt.value("shadow", t.shadow);
        t.bold = jt.value("bold", t.bold);
        t.align = jt.value("align", t.align);
        t.x = jt.value("x", t.x);
        t.y = jt.value("y", t.y);
        t.animIn = textAnimationFromName(jt.value("animIn", std::string("none")));
        t.animOut = textAnimationFromName(jt.value("animOut", std::string("none")));
        t.animInDuration = std::max<Ticks>(0, jt.value("animInDuration", t.animInDuration));
        t.animOutDuration = std::max<Ticks>(0, jt.value("animOutDuration", t.animOutDuration));
    }
    if (j.contains("transition")) {
        c.transitionOut = j["transition"].value("duration", Ticks(0));
        c.transitionType = j["transition"].value("type", std::string("cross-dissolve"));
    }
    if (j.contains("retime")) {
        c.speed = rationalFrom(j["retime"].at("speed"));
        c.retimeAnchor = j["retime"].value("anchor", Ticks(0));
        c.mediaAnchor = j["retime"].value("mediaAnchor", Ticks(0));
        if (j["retime"].contains("ramp")) {
            for (const auto& sg : j["retime"]["ramp"]) {
                SpeedSegment seg{sg.at(0).get<Ticks>(), Rational(sg.at(1).get<int64_t>(), sg.at(2).get<int64_t>())};
                if (seg.speed.den <= 0 || seg.speed.num < 0) throw std::runtime_error("invalid speed ramp");
                c.speedRamp.push_back(seg);
            }
            std::stable_sort(c.speedRamp.begin(), c.speedRamp.end(),
                             [](const SpeedSegment& a, const SpeedSegment& b) { return a.begin < b.begin; });
        }
    }
    // Absent (every file before format 5, and clips with the option on): on. Older projects
    // played retimed audio pitch-shifted; they now get the pitch-preserving default too.
    c.preservePitch = j.value("preservePitch", true);
    if (j.contains("anchored"))
        for (const auto& x : j["anchored"]) c.anchored.push_back(clipFrom(x));
    if (j.contains("spine"))
        for (const auto& x : j["spine"]) c.spine.push_back(clipFrom(x));
    return c;
}

json mediaInfoJson(const MediaInfo& m) {
    return {{"hasVideo", m.hasVideo},
            {"hasAudio", m.hasAudio},
            {"isStill", m.isStill},
            {"duration", m.duration},
            {"width", m.width},
            {"height", m.height},
            {"frameRate", rationalJson(m.frameRate)},
            {"vfr", m.variableFrameRate},
            {"sar", rationalJson(m.sampleAspect)},
            {"rotation", m.rotation},
            {"videoCodec", m.videoCodec},
            {"pixelFormat", m.pixelFormat},
            {"videoBitrate", m.videoBitrate},
            {"sampleRate", m.sampleRate},
            {"channels", m.channels},
            {"audioCodec", m.audioCodec},
            {"container", m.container},
            {"fileSize", m.fileSize},
            {"timecode", m.timecode}};
}

MediaInfo mediaInfoFrom(const json& j) {
    MediaInfo m;
    m.hasVideo = j.value("hasVideo", false);
    m.hasAudio = j.value("hasAudio", false);
    m.isStill = j.value("isStill", false);
    m.duration = j.value("duration", Ticks(0));
    m.width = j.value("width", 0);
    m.height = j.value("height", 0);
    if (j.contains("frameRate")) m.frameRate = FrameRate(rationalFrom(j["frameRate"]));
    m.variableFrameRate = j.value("vfr", false);
    if (j.contains("sar")) m.sampleAspect = rationalFrom(j["sar"]);
    m.rotation = j.value("rotation", 0);
    m.videoCodec = j.value("videoCodec", "");
    m.pixelFormat = j.value("pixelFormat", "");
    m.videoBitrate = j.value("videoBitrate", int64_t(0));
    m.sampleRate = j.value("sampleRate", 0);
    m.channels = j.value("channels", 0);
    m.audioCodec = j.value("audioCodec", "");
    m.container = j.value("container", "");
    m.fileSize = j.value("fileSize", int64_t(0));
    m.timecode = j.value("timecode", "");
    return m;
}

json sequenceJson(const Sequence& s) {
    json js;
    js["id"] = s.id;
    js["name"] = s.name;
    js["width"] = s.format.width;
    js["height"] = s.format.height;
    js["frameRate"] = rationalJson(s.format.frameRate);
    js["audioRate"] = s.audioSampleRate;
    js["audioChannels"] = s.audioChannels;
    if (!s.masterLimiter) js["masterLimiter"] = false;  // absent = on (the default)
    json prim = json::array();
    for (const auto& c : s.primary) prim.push_back(clipJson(c));
    js["primary"] = std::move(prim);
    json markers = json::array();
    for (const auto& m : s.markers) markers.push_back({{"id", m.id}, {"time", m.time}, {"name", m.name}});
    js["markers"] = std::move(markers);
    return js;
}

Sequence sequenceFrom(const json& js) {
    Sequence s;
    s.id = js.at("id").get<ObjectId>();
    s.name = js.value("name", "Untitled");
    s.format.width = js.value("width", 1920);
    s.format.height = js.value("height", 1080);
    if (js.contains("frameRate")) s.format.frameRate = FrameRate(rationalFrom(js["frameRate"]));
    s.audioSampleRate = js.value("audioRate", 48000);
    s.audioChannels = js.value("audioChannels", 2);
    s.masterLimiter = js.value("masterLimiter", true);
    for (const auto& jc : js.at("primary")) s.primary.push_back(clipFrom(jc));
    if (js.contains("markers"))
        for (const auto& jm : js["markers"])
            s.markers.push_back({jm.at("id").get<ObjectId>(), jm.at("time").get<Ticks>(), jm.value("name", "")});
    if (!s.format.frameRate.valid()) throw std::runtime_error("invalid sequence frame rate");
    return s;
}

json multicamJson(const Multicam& m) {
    json angles = json::array();
    for (const auto& a : m.angles)
        angles.push_back({{"id", a.id},
                          {"name", a.name},
                          {"asset", a.assetId},
                          {"offset", a.offset},
                          {"video", a.hasVideo},
                          {"audio", a.hasAudio}});
    return {{"id", m.id},
            {"name", m.name},
            {"width", m.format.width},
            {"height", m.format.height},
            {"frameRate", rationalJson(m.format.frameRate)},
            {"duration", m.duration},
            {"angles", std::move(angles)}};
}

Multicam multicamFrom(const json& j) {
    Multicam m;
    m.id = j.at("id").get<ObjectId>();
    m.name = j.value("name", "Multicam");
    m.format.width = j.value("width", 1920);
    m.format.height = j.value("height", 1080);
    if (j.contains("frameRate")) m.format.frameRate = FrameRate(rationalFrom(j["frameRate"]));
    if (!m.format.frameRate.valid()) throw std::runtime_error("invalid multicam frame rate");
    m.duration = j.value("duration", Ticks(0));
    for (const auto& ja : j.at("angles")) {
        MulticamAngle a;
        a.id = ja.at("id").get<ObjectId>();
        a.name = ja.value("name", "");
        a.assetId = ja.value("asset", ObjectId(0));
        a.offset = ja.value("offset", Ticks(0));
        a.hasVideo = ja.value("video", true);
        a.hasAudio = ja.value("audio", true);
        m.angles.push_back(std::move(a));
    }
    return m;
}

bool usesRamps(const std::vector<Clip>& v) {
    for (const auto& c : v)
        if (!c.speedRamp.empty() || usesRamps(c.anchored) || usesRamps(c.spine)) return true;
    return false;
}

bool turnsPitchOff(const std::vector<Clip>& v) {
    for (const auto& c : v)
        if (!c.preservePitch || turnsPitchOff(c.anchored) || turnsPitchOff(c.spine)) return true;
    return false;
}

}  // namespace

std::string projectToJson(const Project& p, const fs::path& projectFile) {
    json j;
    j["format"] = kFormatTag;
    // Version 3 only when needed (compound clips), so other projects stay readable by builds
    // that know version 2.
    bool ramps = false;
    for (const auto& s : p.sequences) ramps = ramps || usesRamps(s.primary);
    for (const auto& [id, def] : p.compounds) ramps = ramps || usesRamps(def.primary);
    bool pitchOff = false;
    for (const auto& s : p.sequences) pitchOff = pitchOff || turnsPitchOff(s.primary);
    for (const auto& [id, def] : p.compounds) pitchOff = pitchOff || turnsPitchOff(def.primary);
    // Version 5 only with Preserve Pitch turned off somewhere (a version-4 build would lose
    // it on re-save), 4 only with multicam clips or speed ramps (older builds would play them
    // wrong), 3 only with compound clips, otherwise 2.
    j["version"] = pitchOff                             ? 5
                   : !p.multicams.empty() || ramps      ? 4
                   : !p.compounds.empty()               ? 3
                                                        : 2;
    j["name"] = p.name;
    j["nextId"] = p.nextId;
    json assets = json::array();
    fs::path baseDir = projectFile.empty() ? fs::path() : projectFile.parent_path();
    for (const auto& [id, a] : p.assets) {
        std::string rel = a.relativePath;
        if (!baseDir.empty()) {
            std::error_code ec;
            auto r = fs::relative(pathFromUtf8(a.path), baseDir, ec);
            if (!ec && !r.empty()) {
                auto g = r.generic_u8string();  // forward slashes: portable across OSes
                rel.assign(reinterpret_cast<const char*>(g.data()), g.size());
            }
        }
        json ja{{"id", a.id},
                {"name", a.name},
                {"path", a.path},
                {"relativePath", rel},
                {"marked", json::array({a.marked.start, a.marked.duration})},
                {"info", mediaInfoJson(a.info)}};
        if (!a.proxyPath.empty()) {
            // Absolute plus relative (proxies usually live in "<project>.vela-proxies" next
            // to the project file, so the relative path survives moving the folder).
            ja["proxyPath"] = a.proxyPath;
            if (!baseDir.empty()) {
                std::error_code ec;
                auto r = fs::relative(pathFromUtf8(a.proxyPath), baseDir, ec);
                if (!ec && !r.empty()) {
                    auto g = r.generic_u8string();
                    ja["proxyRelativePath"] = std::string(reinterpret_cast<const char*>(g.data()), g.size());
                }
            }
        }
        assets.push_back(std::move(ja));
    }
    j["assets"] = std::move(assets);
    json seqs = json::array();
    for (const auto& s : p.sequences) seqs.push_back(sequenceJson(s));
    j["sequences"] = std::move(seqs);
    if (!p.compounds.empty()) {
        json comps = json::array();
        for (const auto& [id, def] : p.compounds) comps.push_back(sequenceJson(def));
        j["compounds"] = std::move(comps);
    }
    if (!p.multicams.empty()) {
        json mcs = json::array();
        for (const auto& [id, m] : p.multicams) mcs.push_back(multicamJson(m));
        j["multicams"] = std::move(mcs);
    }
    return j.dump(1, '\t');
}

IOResult projectFromJson(const std::string& text, Project& out, const fs::path& projectFile) {
    try {
        json j = json::parse(text);
        if (j.value("format", "") != kFormatTag) return {false, "Not a Vela project file"};
        int version = j.value("version", 0);
        if (version < 1) return {false, "Unknown project version"};
        if (version > Project::kFormatVersion)
            return {false, "Project was saved by a newer version of Vela (format " + std::to_string(version) + ")"};
        Project p;
        p.name = j.value("name", "Untitled Project");
        p.nextId = j.value("nextId", ObjectId(1));
        fs::path baseDir = projectFile.empty() ? fs::path() : projectFile.parent_path();
        for (const auto& ja : j.at("assets")) {
            Asset a;
            a.id = ja.at("id").get<ObjectId>();
            a.name = ja.value("name", "");
            a.path = ja.value("path", "");
            a.relativePath = ja.value("relativePath", "");
            a.info = mediaInfoFrom(ja.value("info", json::object()));
            if (ja.contains("marked")) a.marked = {ja["marked"].at(0).get<Ticks>(), ja["marked"].at(1).get<Ticks>()};
            std::error_code ec;
            // A relative "path" (hand-written or older tools) means relative to the project file.
            if (!a.path.empty() && pathFromUtf8(a.path).is_relative() && !baseDir.empty()) {
                auto candidate = (baseDir / pathFromUtf8(a.path)).lexically_normal();
                if (fs::exists(candidate, ec)) a.path = pathToUtf8(candidate);
            }
            if (!fs::exists(pathFromUtf8(a.path), ec) && !a.relativePath.empty() && !baseDir.empty()) {
                auto candidate = (baseDir / pathFromUtf8(a.relativePath)).lexically_normal();
                if (fs::exists(candidate, ec)) a.path = pathToUtf8(candidate);
            }
            a.online = fs::exists(pathFromUtf8(a.path), ec);
            a.proxyPath = ja.value("proxyPath", "");
            if (!a.proxyPath.empty() && !fs::exists(pathFromUtf8(a.proxyPath), ec) && !baseDir.empty()) {
                const std::string rel = ja.value("proxyRelativePath", "");
                if (!rel.empty()) {
                    auto candidate = (baseDir / pathFromUtf8(rel)).lexically_normal();
                    if (fs::exists(candidate, ec)) a.proxyPath = pathToUtf8(candidate);
                }
            }
            // A proxy that cannot be found is kept: rendering falls back to the original,
            // and the user can recreate it.
            p.nextId = std::max(p.nextId, a.id + 1);
            p.assets[a.id] = std::move(a);
        }
        for (const auto& js : j.at("sequences")) {
            if (js.contains("frameRate") && !FrameRate(rationalFrom(js["frameRate"])).valid())
                return {false, "Invalid sequence frame rate"};
            p.sequences.push_back(sequenceFrom(js));
        }
        if (j.contains("compounds"))  // version 3
            for (const auto& js : j["compounds"]) {
                Sequence def = sequenceFrom(js);
                const ObjectId id = def.id;
                p.compounds[id] = std::move(def);
            }
        if (j.contains("multicams"))  // version 4
            for (const auto& jm : j["multicams"]) {
                Multicam m = multicamFrom(jm);
                const ObjectId id = m.id;
                p.multicams[id] = std::move(m);
            }
        // A compound may never contain itself (Vela refuses such edits; renderers would
        // stop at the nesting limit, but the file is inconsistent).
        for (const auto& [id, def] : p.compounds)
            for (const auto& c : def.primary)
                if (clipContainsCompound(p.compounds, c, id)) return {false, "Project file is damaged: a compound clip contains itself"};
        // Never trust the stored counter alone: new ids must not collide with existing ones.
        std::function<void(const Clip&)> bump = [&](const Clip& c) {
            p.nextId = std::max(p.nextId, c.id + 1);
            for (const auto& a : c.anchored) bump(a);
            for (const auto& x : c.spine) bump(x);
        };
        auto bumpSeq = [&](const Sequence& s) {
            p.nextId = std::max(p.nextId, s.id + 1);
            for (const auto& c : s.primary) bump(c);
            for (const auto& m : s.markers) p.nextId = std::max(p.nextId, m.id + 1);
        };
        for (const auto& s : p.sequences) bumpSeq(s);
        for (const auto& [id, def] : p.compounds) bumpSeq(def);
        for (const auto& [id, m] : p.multicams) {
            p.nextId = std::max(p.nextId, id + 1);
            for (const auto& a : m.angles) p.nextId = std::max(p.nextId, a.id + 1);
        }
        out = std::move(p);
        return {};
    } catch (const std::exception& e) {
        return {false, std::string("Project file is damaged: ") + e.what()};
    }
}

IOResult writeFileAtomic(const fs::path& file, const std::string& data) {
    std::error_code ec;
    if (file.has_parent_path()) fs::create_directories(file.parent_path(), ec);
    std::mt19937_64 rng{std::random_device{}()};
    fs::path tmp = file;
    tmp += ".tmp-" + std::to_string(rng() & 0xffffff);
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return {false, "Cannot write " + pathToUtf8(tmp)};
        f.write(data.data(), std::streamsize(data.size()));
        f.flush();
        if (!f) {
            f.close();
            fs::remove(tmp, ec);
            return {false, "Write failed (disk full?)"};
        }
    }
#ifdef _WIN32
    {
        HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            FlushFileBuffers(h);
            CloseHandle(h);
        }
    }
    if (!MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        fs::remove(tmp, ec);
        return {false, "Cannot replace " + pathToUtf8(file)};
    }
#else
    {
        int fd = ::open(tmp.c_str(), O_RDONLY);
        if (fd >= 0) {
            ::fsync(fd);
            ::close(fd);
        }
    }
    fs::rename(tmp, file, ec);  // atomic on POSIX
    if (ec) {
        fs::remove(tmp, ec);
        return {false, "Cannot replace " + pathToUtf8(file)};
    }
#endif
    return {};
}

std::string effectChainToJson(const std::vector<Effect>& video, const std::vector<Effect>& audio) {
    json j{{"format", "vela.effects"}, {"version", 1}, {"video", effectsJson(video)}, {"audio", effectsJson(audio)}};
    return j.dump();
}

IOResult effectChainFromJson(const std::string& text, std::vector<Effect>& video, std::vector<Effect>& audio) {
    try {
        json j = json::parse(text);
        if (j.value("format", "") != "vela.effects") return {false, "Not a Vela effect preset"};
        if (j.value("version", 0) != 1) return {false, "Unknown effect preset version"};
        video = effectsFrom(j.value("video", json::array()));
        audio = effectsFrom(j.value("audio", json::array()));
        return {};
    } catch (const std::exception& e) {
        return {false, std::string("Effect preset is damaged: ") + e.what()};
    }
}

IOResult saveProject(const Project& p, const fs::path& file) { return writeFileAtomic(file, projectToJson(p, file)); }

IOResult loadProject(const fs::path& file, Project& out) {
    std::ifstream f(file, std::ios::binary);
    if (!f) return {false, "Cannot open " + pathToUtf8(file)};
    std::stringstream ss;
    ss << f.rdbuf();
    return projectFromJson(ss.str(), out, file);
}

}  // namespace vela
