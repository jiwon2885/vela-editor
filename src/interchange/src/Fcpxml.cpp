#include "vela/interchange/Fcpxml.h"

#include "vela/core/ProjectIO.h"
#include "vela/core/Timeline.h"

#include <pugixml.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <tuple>

namespace fs = std::filesystem;

namespace vela {

namespace {

// Final Cut Pro's built-in Basic Title template identifier as it appears in public
// FCPXML documents. Needed for FCP to map titles; unverified against a real import.
constexpr const char* kBasicTitleUid =
    ".../Titles.localized/Bumper:Opener.localized/Basic Title.localized/Basic Title.moti";

// ---- File URLs ------------------------------------------------------------------------

std::string fileUrl(const std::string& utf8Path) {
    std::string p = utf8Path;
    for (char& c : p)
        if (c == '\\') c = '/';
    std::string out = "file://";
    if (p.empty() || p[0] != '/') out += '/';  // Windows "C:/..." -> "file:///C:/..."
    static const char* hex = "0123456789ABCDEF";
    for (unsigned char c : p) {
        if (std::isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~' || c == ':')
            out += char(c);
        else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

std::string pathFromUrl(const std::string& url) {
    std::string s = url;
    if (s.rfind("file://", 0) == 0) s = s.substr(7);
    if (s.rfind("localhost", 0) == 0) s = s.substr(9);
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(uint8_t(s[i + 1])) && std::isxdigit(uint8_t(s[i + 2]))) {
            out += char(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            out += s[i];
        }
    }
    // "/C:/..." -> "C:/..." on Windows-style paths.
    if (out.size() > 3 && out[0] == '/' && std::isalpha(uint8_t(out[1])) && out[2] == ':') out = out.substr(1);
    return out;
}

std::string num(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.6g", v);
    return buf;
}

// ---- Export -----------------------------------------------------------------------------

class Exporter {
public:
    Exporter(const Project& p, const Sequence& s, FcpxmlResult& r) : proj_(p), seq_(s), res_(r) {}

    std::string run() {
        auto decl = doc_.append_child(pugi::node_declaration);
        decl.append_attribute("version") = "1.0";
        decl.append_attribute("encoding") = "UTF-8";
        doc_.append_child(pugi::node_doctype).set_value("fcpxml");
        auto root = doc_.append_child("fcpxml");
        root.append_attribute("version") = "1.10";
        resources_ = root.append_child("resources");
        seqFormat_ = formatId(seq_.format.width, seq_.format.height, seq_.format.frameRate);

        auto library = root.append_child("library");
        auto event = library.append_child("event");
        event.append_attribute("name") = "Vela Export";
        auto project = event.append_child("project");
        project.append_attribute("name") = seq_.name.c_str();
        auto sequence = project.append_child("sequence");
        sequence.append_attribute("format") = seqFormat_.c_str();
        sequence.append_attribute("duration") = fcpTime(sequenceDuration(seq_)).c_str();
        sequence.append_attribute("tcStart") = "0s";
        sequence.append_attribute("tcFormat") = "NDF";
        sequence.append_attribute("audioLayout") = seq_.audioChannels == 1 ? "mono" : "stereo";
        sequence.append_attribute("audioRate") = seq_.audioSampleRate == 44100 ? "44.1k" : "48k";
        auto spine = sequence.append_child("spine");
        writeSpine(spine, seq_.primary, /*origin=*/0, /*primary=*/true);
        writeMarkers();

        std::ostringstream out;
        doc_.save(out, "  ", pugi::format_default, pugi::encoding_utf8);
        return out.str();
    }

private:
    std::string formatId(int w, int h, const FrameRate& r) {
        std::string key = std::to_string(w) + "x" + std::to_string(h) + "@" + std::to_string(r.num) + "/" + std::to_string(r.den);
        if (auto it = formats_.find(key); it != formats_.end()) return it->second;
        std::string id = "r" + std::to_string(nextId_++);
        auto f = resources_.prepend_child("format");  // formats first, as FCP writes them
        f.append_attribute("id") = id.c_str();
        f.append_attribute("frameDuration") = fcpTime(r.frameDuration()).c_str();
        f.append_attribute("width") = w;
        f.append_attribute("height") = h;
        formats_[key] = id;
        return id;
    }

    std::string assetId(ObjectId id) {
        if (auto it = assets_.find(id); it != assets_.end()) return it->second;
        const Asset* a = proj_.findAsset(id);
        std::string rid = "r" + std::to_string(nextId_++);
        auto n = resources_.append_child("asset");
        n.append_attribute("id") = rid.c_str();
        n.append_attribute("name") = a ? a->name.c_str() : "missing";
        n.append_attribute("start") = "0s";
        n.append_attribute("duration") = fcpTime(a && !a->info.isStill ? a->info.duration : 0).c_str();
        n.append_attribute("hasVideo") = a && a->info.hasVideo ? "1" : "0";
        n.append_attribute("hasAudio") = a && a->info.hasAudio ? "1" : "0";
        if (a && a->info.hasVideo)
            n.append_attribute("format") = formatId(a->info.width, a->info.height, a->info.frameRate).c_str();
        if (a && a->info.hasAudio) {
            n.append_attribute("audioSources") = "1";
            n.append_attribute("audioChannels") = a->info.channels;
            n.append_attribute("audioRate") = a->info.sampleRate;
        }
        auto rep = n.append_child("media-rep");
        rep.append_attribute("kind") = "original-media";
        rep.append_attribute("src") = fileUrl(a ? a->path : "").c_str();
        assets_[id] = rid;
        return rid;
    }

    // A compound clip definition as <media><sequence><spine>, written once per definition
    // (nested compounds are written on demand; the model has no cycles).
    std::string mediaId(ObjectId compoundId) {
        if (auto it = media_.find(compoundId); it != media_.end()) return it->second;
        const Sequence* def = proj_.findCompound(compoundId);
        std::string rid = "r" + std::to_string(nextId_++);
        media_[compoundId] = rid;
        auto m = resources_.append_child("media");
        m.append_attribute("id") = rid.c_str();
        m.append_attribute("name") = def ? def->name.c_str() : "missing";
        const VideoFormat f = def ? def->format : seq_.format;
        auto sq = m.append_child("sequence");
        sq.append_attribute("format") = formatId(f.width, f.height, f.frameRate).c_str();
        sq.append_attribute("duration") = fcpTime(def ? compoundDuration(*def) : 0).c_str();
        sq.append_attribute("tcStart") = "0s";
        sq.append_attribute("tcFormat") = "NDF";
        const int ch = def ? def->audioChannels : seq_.audioChannels;
        const int rate = def ? def->audioSampleRate : seq_.audioSampleRate;
        sq.append_attribute("audioLayout") = ch == 1 ? "mono" : "stereo";
        sq.append_attribute("audioRate") = rate == 44100 ? "44.1k" : "48k";
        auto spine = sq.append_child("spine");
        if (def) {
            writeSpine(spine, def->primary, 0, /*primary=*/false);
            if (!def->markers.empty()) warnOnce("Markers inside compound clips are not exported.");
        }
        return rid;
    }

    static std::string angleKey(ObjectId angleId) { return "vela-angle-" + std::to_string(angleId); }

    // A multicam definition as <media><multicam><mc-angle>..., written once. Each angle is
    // a storyline in multicam time: a gap up to its sync offset, then its asset-clip.
    std::string multicamMediaId(ObjectId multicamId) {
        if (auto it = mcMedia_.find(multicamId); it != mcMedia_.end()) return it->second;
        const Multicam* def = proj_.findMulticam(multicamId);
        // Asset resources first (they are referenced inside).
        if (def)
            for (const auto& a : def->angles) assetId(a.assetId);
        std::string rid = "r" + std::to_string(nextId_++);
        mcMedia_[multicamId] = rid;
        auto m = resources_.append_child("media");
        m.append_attribute("id") = rid.c_str();
        m.append_attribute("name") = def ? def->name.c_str() : "missing";
        const VideoFormat f = def ? def->format : seq_.format;
        auto mc = m.append_child("multicam");
        mc.append_attribute("format") = formatId(f.width, f.height, f.frameRate).c_str();
        mc.append_attribute("tcStart") = "0s";
        mc.append_attribute("tcFormat") = "NDF";
        if (!def) return rid;
        for (const auto& a : def->angles) {
            const Asset* as = proj_.findAsset(a.assetId);
            auto ang = mc.append_child("mc-angle");
            ang.append_attribute("name") = a.name.c_str();
            ang.append_attribute("angleID") = angleKey(a.id).c_str();
            if (a.offset > 0) {
                auto gap = ang.append_child("gap");
                gap.append_attribute("name") = "Gap";
                gap.append_attribute("offset") = "0s";
                gap.append_attribute("start") = "0s";
                gap.append_attribute("duration") = fcpTime(a.offset).c_str();
            }
            auto clip = ang.append_child("asset-clip");
            clip.append_attribute("ref") = assetId(a.assetId).c_str();
            clip.append_attribute("name") = (as ? as->name : a.name).c_str();
            clip.append_attribute("offset") = fcpTime(a.offset).c_str();
            clip.append_attribute("start") = "0s";
            clip.append_attribute("duration") = fcpTime(as && !as->info.isStill ? as->info.duration : def->duration - a.offset).c_str();
        }
        warnOnce("Multicam clips are written as <mc-clip> with a <multicam> resource (one asset per angle); "
                 "compatibility with Final Cut Pro is unverified.");
        return rid;
    }

    std::string titleEffect() {
        if (!titleEffect_.empty()) return titleEffect_;
        titleEffect_ = "r" + std::to_string(nextId_++);
        auto e = resources_.append_child("effect");
        e.append_attribute("id") = titleEffect_.c_str();
        e.append_attribute("name") = "Basic Title";
        e.append_attribute("uid") = kBasicTitleUid;
        return titleEffect_;
    }

    void warnOnce(const std::string& w) {
        if (warned_.insert(w).second) res_.warnings.push_back(w);
    }

    // Writes storyline items. For the primary storyline, offsets are sequence time; for a
    // connected storyline they start at 0 (convention chosen in fcp-behavior.md §11.4).
    void writeSpine(pugi::xml_node spine, const std::vector<Clip>& items, Ticks origin, bool primary) {
        // Transitions overlap the clips around a cut: each side extends by half (§11.6).
        std::vector<Ticks> offs(items.size()), starts(items.size()), durs(items.size());
        Ticks pos = origin;
        for (size_t i = 0; i < items.size(); ++i) {
            offs[i] = pos;
            starts[i] = items[i].start;
            durs[i] = items[i].duration;
            pos += items[i].duration;
        }
        for (size_t i = 0; i + 1 < items.size(); ++i) {
            Ticks d = items[i].transitionOut;
            if (d <= 0) continue;
            Ticks half = d / 2, rest = d - half;
            durs[i] += half;
            offs[i + 1] -= rest;
            starts[i + 1] -= rest;
            durs[i + 1] += rest;
        }
        for (size_t i = 0; i < items.size(); ++i) {
            auto node = writeClip(spine, items[i], offs[i], starts[i], durs[i], /*lane=*/0);
            if (primary) primaryNodes_.push_back({&items[i], node, offs[i] - origin, starts[i]});
            if (i + 1 < items.size() && items[i].transitionOut > 0) {
                Ticks d = items[i].transitionOut;
                auto t = spine.append_child("transition");
                t.append_attribute("name") = items[i].transitionType == "dip-to-black" ? "Fade to Black"
                                             : items[i].transitionType == "wipe"        ? "Wipe"
                                                                                        : "Cross Dissolve";
                t.append_attribute("offset") = fcpTime(offs[i + 1]).c_str();
                t.append_attribute("duration") = fcpTime(d).c_str();
                warnOnce("Transitions are written without an FCP effect reference; FCP may substitute its default.");
            }
        }
    }

    pugi::xml_node writeClip(pugi::xml_node parent, const Clip& c, Ticks offset, Ticks start, Ticks dur, int lane) {
        pugi::xml_node n;
        if (c.isStoryline()) {
            n = parent.append_child("spine");
            n.append_attribute("name") = c.name.c_str();
            n.append_attribute("lane") = lane;
            n.append_attribute("offset") = fcpTime(offset).c_str();
            writeSpine(n, c.spine, 0, false);
            return n;
        }
        if (c.isGap()) {
            n = parent.append_child("gap");
            n.append_attribute("name") = "Gap";
        } else if (c.isTitle()) {
            n = parent.append_child("title");
            n.append_attribute("ref") = titleEffect().c_str();
            n.append_attribute("name") = c.name.c_str();
        } else if (c.isCompound()) {
            const std::string ref = mediaId(c.compoundId);  // resources first: may recurse
            n = parent.append_child("ref-clip");
            n.append_attribute("ref") = ref.c_str();
            n.append_attribute("name") = c.name.c_str();
        } else if (c.isMulticam()) {
            const std::string ref = multicamMediaId(c.multicamId);
            n = parent.append_child("mc-clip");
            n.append_attribute("ref") = ref.c_str();
            n.append_attribute("name") = c.name.c_str();
        } else {
            n = parent.append_child("asset-clip");
            n.append_attribute("ref") = assetId(c.assetId).c_str();
            n.append_attribute("name") = c.name.c_str();
        }
        if (lane != 0) n.append_attribute("lane") = lane;
        n.append_attribute("offset") = fcpTime(offset).c_str();
        // FCPXML local time == asset time. A clip whose local time is offset from media time
        // (imported asset origins, retiming) is written in media time; its connected
        // children's offsets move by the same amount so their positions are unchanged.
        Ticks childShift = 0;
        if (c.isRetimed()) {
            if (c.speed.num != c.speed.den || !c.speedRamp.empty())
                warnOnce("Speed changes and speed ramps are not exported (clips are written at 100 %).");
            Ticks mediaStart = c.speed.num < 0 ? c.mediaSpan().start : c.mediaTime(c.start);
            childShift = mediaStart - start;
            start = mediaStart;
        }
        n.append_attribute("start") = fcpTime(start).c_str();
        n.append_attribute("duration") = fcpTime(dur).c_str();
        if (c.isMulticam()) {
            // Active angles: one mc-source for both, or one per component.
            auto src = [&](ObjectId angle, const char* en) {
                auto ms = n.append_child("mc-source");
                ms.append_attribute("angleID") = angleKey(angle).c_str();
                ms.append_attribute("srcEnable") = en;
            };
            if (c.videoAngle && c.videoAngle == c.audioAngle) {
                src(c.videoAngle, "all");
            } else {
                if (c.videoAngle) src(c.videoAngle, "video");
                if (c.audioAngle) src(c.audioAngle, "audio");
            }
        }
        const auto& s = c.settings;
        if (!s.enabled) n.append_attribute("enabled") = "0";
        if (c.kind == ClipKind::Media || c.isCompound() || c.isMulticam()) {
            if (!s.videoEnabled && s.audioEnabled) n.append_attribute("srcEnable") = "audio";
            if (s.videoEnabled && !s.audioEnabled) n.append_attribute("srcEnable") = "video";
        }
        if (c.isTitle()) {
            writeTitleText(n, c.title);
            if (c.title.animIn != TextAnimation::None || c.title.animOut != TextAnimation::None)
                warnOnce("Title animations (in/out presets) are not exported; titles are written static.");
        }
        // Intrinsic adjustments.
        if (s.scale != 1.0 || s.positionX != 0 || s.positionY != 0 || s.rotationDeg != 0) {
            auto t = n.append_child("adjust-transform");
            // FCP positions are in percent of frame height (unverified, §13 item 6).
            double px = s.positionX * seq_.format.width / seq_.format.height * 100.0, py = s.positionY * 100.0;
            t.append_attribute("position") = (num(px) + " " + num(py)).c_str();
            t.append_attribute("scale") = (num(s.scale) + " " + num(s.scale)).c_str();
            t.append_attribute("rotation") = num(s.rotationDeg).c_str();
        }
        if (s.opacity != 1.0) n.append_child("adjust-blend").append_attribute("amount") = num(s.opacity).c_str();
        if (s.blendMode != BlendMode::Normal)
            warnOnce("Blend modes are not exported (the FCPXML DTD does not define adjust-blend mode values); clips use Normal.");
        if (s.volumeDb != 0.0) n.append_child("adjust-volume").append_attribute("amount") = (num(s.volumeDb) + "dB").c_str();
        if (!s.keyframes.empty()) warnOnce("Keyframe animation is not exported yet (static values only).");
        if (!c.effects.empty()) warnOnce("Vela effects have no FCP equivalent and are not exported.");
        if (!c.audioEffects.empty()) warnOnce("Vela audio effects have no FCP equivalent and are not exported.");
        if (s.fadeIn > 0 || s.fadeOut > 0) warnOnce("Audio fades are not exported yet.");
        for (const auto& a : c.anchored) writeClip(n, a, a.offset + childShift, a.start, a.duration, a.lane);
        return n;
    }

    void writeTitleText(pugi::xml_node n, const TitleSettings& t) {
        std::string styleId = "ts" + std::to_string(nextStyle_++);
        auto text = n.append_child("text");
        auto ts = text.append_child("text-style");
        ts.append_attribute("ref") = styleId.c_str();
        ts.text().set(t.text.c_str());
        auto def = n.append_child("text-style-def");
        def.append_attribute("id") = styleId.c_str();
        auto st = def.append_child("text-style");
        st.append_attribute("font") = t.font.empty() ? "Helvetica" : t.font.c_str();
        st.append_attribute("fontSize") = num(t.size * 1080.0).c_str();  // points at 1080 lines
        double r = ((t.color >> 16) & 255) / 255.0, g = ((t.color >> 8) & 255) / 255.0, b = (t.color & 255) / 255.0,
               a = ((t.color >> 24) & 255) / 255.0;
        st.append_attribute("fontColor") = (num(r) + " " + num(g) + " " + num(b) + " " + num(a)).c_str();
        if (t.bold) st.append_attribute("bold") = "1";
        st.append_attribute("alignment") = t.align == 0 ? "left" : t.align == 2 ? "right" : "center";
    }

    void writeMarkers() {
        for (const auto& m : seq_.markers) {
            // Markers live in the primary clip covering them, in that clip's local time.
            // Choose the clip covering the marker in *Vela* positions (no transition overlap).
            const PrimaryNode* host = nullptr;
            Ticks vpos = 0;
            for (const auto& pn : primaryNodes_) {
                if (vpos <= m.time) host = &pn;
                vpos += pn.clip->duration;
            }
            if (!host) continue;
            pugi::xml_node hostNode = host->node;  // handle copy (xml_node is a cheap reference type)
            auto mk = hostNode.append_child("marker");
            // Written element coordinates: local start at the written offset (a transition may
            // have moved both the offset and the start earlier by the same amount).
            mk.append_attribute("start") = fcpTime(host->writtenStart + (m.time - host->pos)).c_str();
            mk.append_attribute("duration") = fcpTime(seq_.format.frameRate.frameDuration()).c_str();
            mk.append_attribute("value") = m.name.c_str();
        }
    }

    struct PrimaryNode {
        const Clip* clip;
        pugi::xml_node node;
        Ticks pos;           // written offset (sequence time)
        Ticks writtenStart;  // written local start
    };
    const Project& proj_;
    const Sequence& seq_;
    FcpxmlResult& res_;
    pugi::xml_document doc_;
    pugi::xml_node resources_;
    std::string seqFormat_, titleEffect_;
    std::map<std::string, std::string> formats_;
    std::map<ObjectId, std::string> assets_;
    std::map<ObjectId, std::string> media_;  // compound definition -> <media> id
    std::map<ObjectId, std::string> mcMedia_;  // multicam definition -> <media> id
    std::vector<PrimaryNode> primaryNodes_;
    std::set<std::string> warned_;
    int nextId_ = 1;
    int nextStyle_ = 1;
};

// ---- Import -------------------------------------------------------------------------------

class Importer {
public:
    Importer(Project& p, FcpxmlResult& r) : proj_(p), res_(r) {}

    bool run(const pugi::xml_document& doc) {
        auto root = doc.child("fcpxml");
        if (!root) return fail("Not an FCPXML document");
        std::string ver = root.attribute("version").as_string();
        int major = 0, minor = 0;
        std::sscanf(ver.c_str(), "%d.%d", &major, &minor);
        if (major != 1 || minor < 8 || minor > 15)
            warn("FCPXML version " + ver + " is outside the tested range 1.8-1.15; importing anyway");
        for (auto n : root.child("resources").children()) {
            std::string name = n.name();
            if (name == "format") readFormat(n);
            else if (name == "asset") readAsset(n);
            else if (name == "effect") effects_[n.attribute("id").as_string()] = n.attribute("name").as_string();
            else if (name == "media" && n.child("sequence")) mediaNodes_[n.attribute("id").as_string()] = n;  // compound clips
            else if (name == "media" && n.child("multicam")) multicamNodes_[n.attribute("id").as_string()] = n;
            else if (name == "media") warn("A <media> resource without <sequence> or <multicam> was skipped");
            else warn("Resource <" + name + "> is not supported");
        }
        pugi::xml_node project = root.find_node([](pugi::xml_node n) { return std::string(n.name()) == "project"; });
        if (!project) return fail("The document contains no project");
        auto sequence = project.child("sequence");
        if (!sequence) return fail("The project has no sequence");

        Sequence seq;
        seq.id = proj_.allocateId();
        seq.name = project.attribute("name").as_string("Imported");
        if (auto it = formats_.find(sequence.attribute("format").as_string()); it != formats_.end()) seq.format = it->second;
        std::string ar = sequence.attribute("audioRate").as_string("48k");
        seq.audioSampleRate = ar == "44.1k" ? 44100 : ar == "96k" ? 96000 : 48000;
        Ticks tcStart = 0;
        parseFcpTime(sequence.attribute("tcStart").as_string("0s"), tcStart);
        seq_ = &seq;
        readSpine(sequence.child("spine"), seq.primary, tcStart);
        // Markers (clip-local time) -> sequence time, now that the layout is known.
        for (const auto& pc : layoutSequence(seq))
            for (const auto& [clipId, local, name] : markers_)
                if (pc.clip->id == clipId)
                    seq.markers.push_back({proj_.allocateId(), pc.range.start + (local - pc.clip->start), name});
        std::sort(seq.markers.begin(), seq.markers.end(), [](const Marker& a, const Marker& b) { return a.time < b.time; });
        proj_.sequences.push_back(std::move(seq));
        proj_.name = proj_.sequences.back().name;
        seq_ = &proj_.sequences.back();
        return true;
    }

private:
    bool fail(const std::string& e) {
        res_.error = e;
        return false;
    }
    void warn(const std::string& w) {
        if (warned_.insert(w).second) res_.warnings.push_back(w);
    }
    Ticks time(pugi::xml_node n, const char* attr, Ticks def = 0) {
        Ticks t = def;
        if (auto a = n.attribute(attr)) {
            if (!parseFcpTime(a.as_string(), t)) {
                warn(std::string("Unreadable time value '") + a.as_string() + "'");
                t = def;
            }
        }
        return t;
    }

    void readFormat(pugi::xml_node n) {
        VideoFormat f;
        Ticks fd = 0;
        std::string s = n.attribute("frameDuration").as_string();
        // frameDuration "1001/30000s" -> 30000/1001 fps (exact rational, not via ticks).
        auto slash = s.find('/');
        try {
            if (!s.empty() && s.back() == 's') s.pop_back();
            if (slash != std::string::npos)
                f.frameRate = FrameRate(Rational(std::stoll(s.substr(slash + 1)), std::stoll(s.substr(0, slash))).reduced());
            else if (!s.empty())
                f.frameRate = FrameRate(Rational(1, std::stoll(s)).reduced());
        } catch (...) {
            (void)fd;
        }
        f.width = n.attribute("width").as_int(1920);
        f.height = n.attribute("height").as_int(1080);
        formats_[n.attribute("id").as_string()] = f;
    }

    void readAsset(pugi::xml_node n) {
        Asset a;
        a.id = proj_.allocateId();
        a.name = n.attribute("name").as_string();
        std::string src = n.child("media-rep").attribute("src").as_string();
        if (src.empty()) src = n.attribute("src").as_string();  // FCPXML < 1.9
        a.path = pathFromUrl(src);
        a.info.hasVideo = n.attribute("hasVideo").as_int() != 0;
        a.info.hasAudio = n.attribute("hasAudio").as_int() != 0;
        a.info.duration = time(n, "duration");
        assetStart_[n.attribute("id").as_string()] = time(n, "start");  // e.g. camera timecode origin
        a.info.isStill = a.info.hasVideo && a.info.duration == 0;
        if (auto it = formats_.find(n.attribute("format").as_string()); it != formats_.end()) {
            a.info.width = it->second.width;
            a.info.height = it->second.height;
            a.info.frameRate = it->second.frameRate;
        }
        a.info.channels = n.attribute("audioChannels").as_int(a.info.hasAudio ? 2 : 0);
        a.info.sampleRate = n.attribute("audioRate").as_int(a.info.hasAudio ? 48000 : 0);
        std::error_code ec;
        a.online = !a.path.empty() && fs::exists(pathFromUtf8(a.path), ec);
        assets_[n.attribute("id").as_string()] = a.id;
        proj_.assets[a.id] = std::move(a);
    }

    // Reads a storyline. `origin` is the time of the storyline's first instant in the
    // children's offset coordinate (tcStart for the primary storyline; the first child's
    // offset for connected storylines, robust to either convention, §11.4).
    void readSpine(pugi::xml_node spine, std::vector<Clip>& out, Ticks origin) {
        Ticks cursor = 0;  // storyline-relative end of the last item
        Ticks pendingShift = 0;
        for (auto n : spine.children()) {
            std::string name = n.name();
            if (name == "transition") {
                if (out.empty()) continue;
                Ticks off = time(n, "offset") - origin, d = time(n, "duration");
                Clip& prev = out.back();
                Ticks prevPos = cursor - prev.duration;
                Ticks cut = off + d / 2;  // Vela transitions are centred on the cut
                prev.duration = std::max<Ticks>(1, cut - prevPos);
                prev.transitionOut = d;
                if (std::string tn = n.attribute("name").as_string(); tn.find("Black") != std::string::npos)
                    prev.transitionType = "dip-to-black";
                else if (tn.find("Wipe") != std::string::npos)
                    prev.transitionType = "wipe";
                cursor = cut;
                // B-031: never past the multicam's end, also not through a transition (the next
                // item still starts at the cut; a gap fills the difference).
                if (prev.isMulticam())
                    if (auto it = proj_.multicams.find(prev.multicamId);
                        it != proj_.multicams.end() && prev.start + prev.duration > it->second.duration) {
                        prev.duration = std::max<Ticks>(1, it->second.duration - prev.start);
                        if (seq_) prev.duration = std::max<Ticks>(1, seq_->format.frameRate.floorToFrame(prev.duration));
                        prev.transitionOut = 0;
                        prev.transitionType.clear();
                        cursor = prevPos + prev.duration;
                        warn("Multicam clip '" + prev.name + "' uses time outside its multicam's angles and was shortened");
                    }
                pendingShift = cut;  // absolute cut; the next item starts there
                continue;
            }
            Clip c;
            if (!readItem(n, c)) continue;
            Ticks itemOffset = time(n, "offset") - origin;
            if (pendingShift != 0) {
                Ticks shift = pendingShift - itemOffset;  // the next clip's head inside the overlap
                c.start += shift;
                c.duration -= shift;
                itemOffset = pendingShift;
                pendingShift = 0;
                if (itemOffset > cursor) {  // the previous clip was shortened (B-031)
                    Clip gap;
                    gap.id = proj_.allocateId();
                    gap.kind = ClipKind::Gap;
                    gap.name = "Gap";
                    gap.duration = itemOffset - cursor;
                    out.push_back(std::move(gap));
                }
            } else if (itemOffset > cursor) {
                Clip gap;
                gap.id = proj_.allocateId();
                gap.kind = ClipKind::Gap;
                gap.name = "Gap";
                gap.duration = itemOffset - cursor;
                out.push_back(std::move(gap));
            }
            if (c.duration <= 0) continue;
            cursor = std::max(cursor, itemOffset) + c.duration;
            out.push_back(std::move(c));
        }
    }

    // Parses one story element into `c` (lane/offset for anchored ones). False if skipped.
    bool readItem(pugi::xml_node n, Clip& c) {
        std::string name = n.name();
        Ticks childShift = 0;  // local-time origin of a ref-clip's compound (tcStart)
        c.id = proj_.allocateId();
        c.name = n.attribute("name").as_string();
        c.lane = n.attribute("lane").as_int(0);
        c.offset = time(n, "offset");
        c.start = time(n, "start");
        c.duration = time(n, "duration");
        if (n.attribute("enabled").as_string("1") == std::string("0")) c.settings.enabled = false;
        if (name == "asset-clip" || name == "video" || name == "audio") {
            c.kind = ClipKind::Media;
            if (!bindAsset(c, n.attribute("ref").as_string())) return false;
            const Ticks origin = assetStart_[n.attribute("ref").as_string()];
            if (origin != 0) {  // asset time -> media-relative time; anchors stay in the same local frame
                c.retimeAnchor = c.start;
                c.mediaAnchor = c.start - origin;
            }
            std::string en = n.attribute("srcEnable").as_string("all");
            if (en == "audio" || name == "audio") c.settings.videoEnabled = false;
            if (en == "video" || name == "video") c.settings.audioEnabled = false;
        } else if (name == "clip" || name == "sync-clip") {
            // Generic container: one primary media element maps clip-local time to media
            // time (media = inner.start + (local - inner.offset)) -> Vela's retime anchors.
            pugi::xml_node inner;
            for (auto k : n.children()) {
                std::string kn = k.name();
                if ((kn == "video" || kn == "asset-clip" || kn == "audio") && k.attribute("lane").as_int(0) == 0) {
                    inner = k;
                    break;
                }
            }
            if (!inner || !bindAsset(c, inner.attribute("ref").as_string())) {
                warn("A <" + name + "> without a readable media element was imported as a gap");
                c.kind = ClipKind::Gap;
            } else {
                c.kind = ClipKind::Media;
                c.retimeAnchor = time(inner, "offset");
                c.mediaAnchor = time(inner, "start") - assetStart_[inner.attribute("ref").as_string()];
                if (std::string(inner.name()) == "video") c.settings.audioEnabled = hasAudioChild(n);
            }
            if (name == "sync-clip") warn("Synchronized clips are imported from their first media element only");
        } else if (name == "gap") {
            c.kind = ClipKind::Gap;
            c.name = "Gap";
        } else if (name == "title") {
            c.kind = ClipKind::Title;
            readTitle(n, c);
        } else if (name == "spine") {
            c.kind = ClipKind::Storyline;
            Ticks origin = 0;
            for (auto k : n.children())
                if (k.attribute("offset")) {
                    origin = time(k, "offset");
                    break;
                }
            readSpine(n, c.spine, origin);
            c.duration = 0;
            for (const auto& s : c.spine) c.duration += s.duration;
            return c.duration > 0;
        } else if (name == "audition") {
            for (auto k : n.children())  // the active pick comes first
                if (readItem(k, c)) {
                    c.lane = n.attribute("lane").as_int(c.lane);
                    c.offset = time(n, "offset", c.offset);
                    warn("Auditions are imported as their active pick");
                    return true;
                }
            return false;
        } else if (name == "ref-clip") {
            const std::string ref = n.attribute("ref").as_string();
            const ObjectId cid = compoundFor(ref);
            if (!cid) {
                warn("Compound clip '" + c.name + "' refers to an unknown or unreadable <media>; imported as a gap");
                c.kind = ClipKind::Gap;
                c.name = "Gap";
            } else {
                c.kind = ClipKind::Compound;
                c.compoundId = cid;
                if (c.name.empty()) c.name = proj_.compounds[cid].name;
                // ref-clip local time is the compound sequence's time (from its tcStart);
                // Vela's compound time starts at 0.
                childShift = mediaTcStart_[ref];
                c.start -= childShift;
                std::string en = n.attribute("srcEnable").as_string("all");
                if (en == "audio") c.settings.videoEnabled = false;
                if (en == "video") c.settings.audioEnabled = false;
            }
        } else if (name == "mc-clip") {
            const std::string ref = n.attribute("ref").as_string();
            const ObjectId mid = multicamFor(ref);
            if (!mid) {
                warn("Multicam clip '" + c.name + "' refers to an unknown or unreadable <multicam>; imported as a gap");
                c.kind = ClipKind::Gap;
                c.name = "Gap";
            } else {
                const Multicam& def = proj_.multicams[mid];
                c.kind = ClipKind::Multicam;
                c.multicamId = mid;
                if (c.name.empty()) c.name = def.name;
                childShift = mcShift_[ref];  // mc-clip local time is multicam time from tcStart
                c.start -= childShift;
                // B-031: never past the multicam (a clip exceeding its media fails validation,
                // trims and transitions). The spine reader fills the shortened end with a gap,
                // so later clips keep their positions.
                if (c.start < 0 || c.start + c.duration > def.duration) {
                    const Ticks lead = std::max<Ticks>(0, -c.start);
                    c.start += lead;
                    c.duration = std::min(c.duration - lead, def.duration - c.start);
                    if (seq_) c.duration = seq_->format.frameRate.floorToFrame(c.duration);
                    warn("Multicam clip '" + c.name + "' uses time outside its multicam's angles and was shortened");
                    if (c.duration <= 0) {  // nothing of it lies inside: keep its place as a gap
                        c.kind = ClipKind::Gap;
                        c.name = "Gap";
                        c.multicamId = 0;
                        c.start -= lead;  // connected clips and markers stay where they were
                        c.duration = time(n, "duration");
                    }
                }
            }
            if (c.isMulticam()) {
                const Multicam& def = proj_.multicams[c.multicamId];
                bool any = false;
                for (auto ms : n.children("mc-source")) {
                    auto it = angleIds_.find(ref + "\n" + ms.attribute("angleID").as_string());
                    if (it == angleIds_.end()) continue;
                    const std::string en = ms.attribute("srcEnable").as_string("all");
                    if (en == "all" || en == "video") c.videoAngle = it->second;
                    if (en == "all" || en == "audio") c.audioAngle = it->second;
                    any = true;
                }
                if (!any && !def.angles.empty()) {
                    Timeline tmp(*seq_, proj_.nextId);
                    const Clip d = tmp.makeMulticamClip(def);
                    c.videoAngle = d.videoAngle;
                    c.audioAngle = d.audioAngle;
                }
                std::string en = n.attribute("srcEnable").as_string("all");
                if (en == "audio") c.settings.videoEnabled = false;
                if (en == "video") c.settings.audioEnabled = false;
            }
        } else if (name == "marker" || name == "chapter-marker" || name == "keyword" || name == "rating" ||
                   name == "note" || name == "metadata" || name.rfind("adjust-", 0) == 0 || name.rfind("filter-", 0) == 0 ||
                   name == "conform-rate" || name == "timeMap" || name == "text" || name == "text-style-def" ||
                   name == "param") {
            return false;  // handled by the parent element
        } else {
            warn("Element <" + name + "> is not supported and was skipped");
            return false;
        }
        readAdjustments(n, c);
        for (auto k : n.children()) {
            std::string kn = k.name();
            if (kn == "marker" || kn == "chapter-marker") {
                Ticks t = time(k, "start") - childShift;
                markers_.push_back({c.id, t, k.attribute("value").as_string()});
            } else if (k.attribute("lane").as_int(0) != 0) {
                Clip child;
                if (readItem(k, child)) {
                    child.offset -= childShift;
                    c.anchored.push_back(std::move(child));
                }
            } else if (kn == "timeMap") {
                warn("Speed changes (timeMap) are not imported yet; clips play at 100 %");
            } else if (kn.rfind("filter-", 0) == 0) {
                warn("FCP effects (filter-video/filter-audio) are not imported");
            }
        }
        return true;
    }

    // Builds (once) the compound definition of a <media><sequence> resource.
    ObjectId compoundFor(const std::string& ref) {
        if (auto it = compoundIds_.find(ref); it != compoundIds_.end()) return it->second;
        auto mn = mediaNodes_.find(ref);
        if (mn == mediaNodes_.end()) return 0;
        if (inProgress_.count(ref)) {
            warn("A compound clip contains itself; the inner reference was imported as a gap");
            return 0;
        }
        inProgress_.insert(ref);
        auto sq = mn->second.child("sequence");
        Sequence def;
        def.id = proj_.allocateId();
        def.name = mn->second.attribute("name").as_string("Compound Clip");
        def.format = seq_ ? seq_->format : VideoFormat{};
        if (auto it = formats_.find(sq.attribute("format").as_string()); it != formats_.end()) def.format = it->second;
        std::string ar = sq.attribute("audioRate").as_string("48k");
        def.audioSampleRate = ar == "44.1k" ? 44100 : ar == "96k" ? 96000 : 48000;
        def.audioChannels = std::string(sq.attribute("audioLayout").as_string("stereo")) == "mono" ? 1 : 2;
        Ticks tc = 0;
        parseFcpTime(sq.attribute("tcStart").as_string("0s"), tc);
        readSpine(sq.child("spine"), def.primary, tc);
        inProgress_.erase(ref);
        const ObjectId id = def.id;
        mediaTcStart_[ref] = tc;
        proj_.compounds[id] = std::move(def);
        compoundIds_[ref] = id;
        return id;
    }

    // Builds (once) the multicam definition of a <media><multicam> resource. Each angle uses
    // its first media element; its sync offset is that element's offset minus its start
    // (multicam time of the asset's local 0).
    ObjectId multicamFor(const std::string& ref) {
        if (auto it = multicamIds_.find(ref); it != multicamIds_.end()) return it->second;
        auto mn = multicamNodes_.find(ref);
        if (mn == multicamNodes_.end()) return 0;
        auto mc = mn->second.child("multicam");
        Multicam def;
        def.id = proj_.allocateId();
        def.name = mn->second.attribute("name").as_string("Multicam");
        def.format = seq_ ? seq_->format : VideoFormat{};
        if (auto it = formats_.find(mc.attribute("format").as_string()); it != formats_.end()) def.format = it->second;
        Ticks tc = 0;
        parseFcpTime(mc.attribute("tcStart").as_string("0s"), tc);
        std::vector<std::string> keys;
        Ticks extent = 0;          // end of the last element of any angle (multicam time from tcStart)
        Ticks first = INT64_MAX;   // start of the first element of any angle (gaps included)
        for (auto ang : mc.children("mc-angle")) {
            pugi::xml_node media;
            int count = 0;
            for (auto k : ang.children()) {
                const std::string kn = k.name();
                if (k.attribute("lane").as_int(0) != 0) continue;
                const bool isMedia = kn == "asset-clip" || kn == "video" || kn == "audio" || kn == "clip";
                if (isMedia) {
                    if (!media) media = kn == "clip" ? k.find_child([](pugi::xml_node x) {
                        const std::string xn = x.name();
                        return xn == "video" || xn == "asset-clip" || xn == "audio";
                    }) : k;
                    ++count;
                }
                // The angle's storyline extent (gaps included): mc-clips may use all of it.
                if ((isMedia || kn == "gap") && k.attribute("duration")) {
                    extent = std::max(extent, time(k, "offset") - tc + time(k, "duration"));
                    first = std::min(first, time(k, "offset") - tc);
                }
            }
            // Vela's angles hold one recording (MulticamAngle::assetId). The multicam keeps the
            // whole extent (below), so mc-clips stay in place; later recordings show black/silence.
            if (count > 1)
                warn("Multicam angle '" + std::string(ang.attribute("name").as_string()) + "' has " + std::to_string(count) +
                     " clips; only its first clip is imported (the others play as black/silence)");
            const std::string refId = media ? media.attribute("ref").as_string() : "";
            auto as = assets_.find(refId);
            if (!media || as == assets_.end()) {
                warn("A multicam angle without readable media was skipped");
                continue;
            }
            // For a <clip> wrapper the inner element's offset is in the clip's local time;
            // the common case (asset-clip directly in the angle) maps exactly.
            const Ticks off = time(media.parent().name() == std::string("clip") ? media.parent() : media, "offset") - tc;
            const Ticks st = time(media, "start") - assetStart_[refId];
            MulticamAngle a;
            a.id = proj_.allocateId();
            a.name = ang.attribute("name").as_string(proj_.assets[as->second].name.c_str());
            a.assetId = as->second;
            a.offset = off - st;
            const Asset& asset = proj_.assets[as->second];
            a.hasVideo = asset.info.hasVideo;
            a.hasAudio = asset.info.hasAudio;
            angleIds_[ref + "\n" + ang.attribute("angleID").as_string()] = a.id;
            def.angles.push_back(std::move(a));
        }
        if (def.angles.empty()) return 0;
        Ticks lo = INT64_MAX;
        for (const auto& a : def.angles) lo = std::min(lo, a.offset);
        // Multicam time 0 is also never after the angles' storylines begin (every angle may
        // start with a gap): mc-clips that start there keep their place and timing (B-031).
        if (first != INT64_MAX) lo = std::min(lo, first);
        for (auto& a : def.angles) {
            a.offset -= lo;  // multicam time 0 = the earliest angle start
            const Asset& asset = proj_.assets[a.assetId];
            def.duration = std::max(def.duration, a.offset + (asset.info.isStill ? 0 : asset.info.duration));
        }
        // B-031: an angle with several recordings (gap, clip A, gap, clip B) is longer than its
        // first recording; the multicam covers every angle's full storyline.
        def.duration = std::max(def.duration, extent - lo);
        mcShift_[ref] = tc + lo;
        const ObjectId id = def.id;
        proj_.multicams[id] = std::move(def);
        multicamIds_[ref] = id;
        return id;
    }

    bool hasAudioChild(pugi::xml_node n) {
        for (auto k : n.children())
            if (std::string(k.name()) == "audio") return true;
        return false;
    }

    bool bindAsset(Clip& c, const std::string& ref) {
        auto it = assets_.find(ref);
        if (it == assets_.end()) {
            warn("Clip '" + c.name + "' refers to unknown resource '" + ref + "' and was skipped");
            return false;
        }
        c.assetId = it->second;
        if (c.name.empty()) c.name = proj_.assets[c.assetId].name;
        return true;
    }

    void readTitle(pugi::xml_node n, Clip& c) {
        auto& t = c.title;
        std::string text;
        for (auto ts : n.child("text").children("text-style")) text += ts.text().as_string();
        t.text = text.empty() ? c.name : text;
        if (auto st = n.child("text-style-def").child("text-style")) {
            t.font = st.attribute("font").as_string("");
            t.size = st.attribute("fontSize").as_double(63) / 1080.0;
            t.bold = st.attribute("bold").as_int(0) != 0;
            std::string al = st.attribute("alignment").as_string("center");
            t.align = al == "left" ? 0 : al == "right" ? 2 : 1;
            double r = 1, g = 1, b = 1, a = 1;
            if (std::sscanf(st.attribute("fontColor").as_string("1 1 1 1"), "%lf %lf %lf %lf", &r, &g, &b, &a) >= 3)
                t.color = (uint32_t(std::lround(a * 255)) << 24) | (uint32_t(std::lround(r * 255)) << 16) |
                          (uint32_t(std::lround(g * 255)) << 8) | uint32_t(std::lround(b * 255));
        }
        if (c.name.empty()) c.name = t.text.substr(0, 40);
    }

    void readAdjustments(pugi::xml_node n, Clip& c) {
        auto& s = c.settings;
        if (auto t = n.child("adjust-transform")) {
            double px = 0, py = 0, sx = 1, sy = 1;
            std::sscanf(t.attribute("position").as_string("0 0"), "%lf %lf", &px, &py);
            std::sscanf(t.attribute("scale").as_string("1 1"), "%lf %lf", &sx, &sy);
            const auto& f = seq_->format;
            s.positionX = px / 100.0 * f.height / f.width;
            s.positionY = py / 100.0;
            s.scale = sx;
            s.rotationDeg = t.attribute("rotation").as_double(0);
            if (t.child("param")) warn("Animated transforms are imported as their static values");
        }
        if (auto b = n.child("adjust-blend")) {
            s.opacity = b.attribute("amount").as_double(1.0);
            if (b.attribute("mode")) warn("Blend modes (adjust-blend mode) are not imported; clips use Normal");
        }
        if (auto v = n.child("adjust-volume")) {
            std::string amount = v.attribute("amount").as_string("0dB");
            double db = std::atof(amount.c_str());
            s.volumeDb = std::isfinite(db) ? std::clamp(db, -96.0, 24.0) : -96.0;  // "-inf dB" etc.
        }
    }

    Project& proj_;
    FcpxmlResult& res_;
    Sequence* seq_ = nullptr;
    std::map<std::string, VideoFormat> formats_;
    std::map<std::string, ObjectId> assets_;
    std::map<std::string, Ticks> assetStart_;
    std::map<std::string, std::string> effects_;
    std::map<std::string, pugi::xml_node> mediaNodes_;  // <media> with a <sequence> (compound clips)
    std::map<std::string, ObjectId> compoundIds_;
    std::map<std::string, Ticks> mediaTcStart_;
    std::map<std::string, pugi::xml_node> multicamNodes_;  // <media> with a <multicam>
    std::map<std::string, ObjectId> multicamIds_;
    std::map<std::string, Ticks> mcShift_;          // mc-clip local time -> Vela multicam time
    std::map<std::string, ObjectId> angleIds_;      // "<media id>\n<angleID>" -> angle id
    std::set<std::string> inProgress_;
    std::vector<std::tuple<ObjectId, Ticks, std::string>> markers_;
    std::set<std::string> warned_;
};

}  // namespace

std::string fcpTime(Ticks t) { return ticksToRationalSeconds(t); }

bool parseFcpTime(const std::string& in, Ticks& out) {
    std::string s = in;
    while (!s.empty() && std::isspace(uint8_t(s.back()))) s.pop_back();
    if (s.empty() || s.back() != 's') return false;
    s.pop_back();
    try {
        auto slash = s.find('/');
        size_t used = 0;
        if (slash == std::string::npos) {
            long long n = std::stoll(s, &used);
            if (used != s.size()) return false;
            out = mulDivRound(n, kTicksPerSecond, 1);
            return true;
        }
        long long n = std::stoll(s.substr(0, slash), &used);
        if (used != slash) return false;
        std::string ds = s.substr(slash + 1);
        long long d = std::stoll(ds, &used);
        if (used != ds.size() || d <= 0) return false;
        out = mulDivRound(n, kTicksPerSecond, d);
        return true;
    } catch (...) {
        return false;
    }
}

FcpxmlResult exportFcpxml(const Project& project, const Sequence& seq, std::string& xmlOut) {
    FcpxmlResult r;
    Exporter e(project, seq, r);
    xmlOut = e.run();
    r.ok = true;
    return r;
}

FcpxmlResult exportFcpxmlFile(const Project& project, const Sequence& seq, const std::string& path) {
    std::string xml;
    FcpxmlResult r = exportFcpxml(project, seq, xml);
    auto io = writeFileAtomic(pathFromUtf8(path), xml);
    if (!io) {
        r.ok = false;
        r.error = io.error;
    }
    return r;
}

FcpxmlResult importFcpxml(const std::string& xml, Project& out) {
    FcpxmlResult r;
    pugi::xml_document doc;
    auto pr = doc.load_string(xml.c_str());
    if (!pr) {
        r.error = std::string("XML error: ") + pr.description() + " at offset " + std::to_string(pr.offset);
        return r;
    }
    Project p;
    Importer im(p, r);
    if (!im.run(doc)) return r;
    out = std::move(p);
    r.ok = true;
    return r;
}

FcpxmlResult importFcpxmlFile(const std::string& path, Project& out) {
    fs::path p = pathFromUtf8(path);
    if (fs::is_directory(p)) p /= "Info.fcpxml";  // .fcpxmld bundle
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        FcpxmlResult r;
        r.error = "Cannot open " + path;
        return r;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    return importFcpxml(ss.str(), out);
}

}  // namespace vela
