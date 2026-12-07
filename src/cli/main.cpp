// vela-cli: headless access to the engine for scripting, CI smoke tests and debugging.
#include "vela/core/ProjectIO.h"
#include "vela/core/Timeline.h"
#include "vela/interchange/Fcpxml.h"
#include "vela/media/Export.h"
#include "vela/media/Media.h"
#include "vela/media/Plugins.h"
#include "vela/media/Render.h"
#include "vela/media/TestMedia.h"

#include "vela/ai/Loudness.h"
#include "vela/ai/Scenes.h"
#include "vela/ai/Silence.h"
#include "vela/ai/Transcribe.h"
#include "vela/interchange/Srt.h"

#include "Bench.h"
#include "TitleRenderer.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

using namespace vela;
using nlohmann::json;

namespace {

int usage() {
    std::cerr << "vela-cli <command> [args]\n"
                 "  version\n"
                 "  probe <media>                       print media info as JSON\n"
                 "  encoders                            list usable video encoders\n"
                 "  gen-test <out> [--frames N] [--fps N|N/D] [--size WxH] [--seed K]\n"
                 "                 [--codec mpeg4|ffv1|h264|hevc] [--no-audio] [--sync N] [--detail]\n"
                 "  new-project <out.vela> [--fps N|N/D] [--size WxH] <media>...   append media to a new project\n"
                 "  new-multicam <out.vela> [--cut-every S] <angle media>...    one multicam clip (angles synced\n"
                 "                 at their starts), cut to the next angle every S seconds\n"
                 "  export <project.vela> <out> [--codec h264|hevc|prores|proreshq|mpeg4|ffv1]\n"
                 "                 [--encoder NAME] [--size WxH] [--bitrate BPS]\n"
                 "  verify <media>                      decode every frame and report embedded frame codes\n"
                 "  render-frame <project.vela> <frame> <out.ppm> [--size WxH]\n"
                 "  export-fcpxml <project.vela> <out.fcpxml>   (FCPXML 1.10; FCP compatibility unverified)\n"
                 "  import-fcpxml <in.fcpxml|.fcpxmld> <out.vela>\n"
                 "  silence <project.vela|media> [--threshold -40] [--min 0.6] [--padding 0.1]\n"
                 "                 silent ranges (timeline time, frame-aligned) as JSON\n"
                 "  scenes <media> [--min-diff 0.12]    scene cuts as JSON\n"
                 "  loudness <project.vela|media>       EBU R128 integrated loudness as JSON\n"
                 "  transcribe <media> --model <ggml-*.bin> [--lang auto|ko|en|...] [--srt out.srt]\n"
                 "                 [--threads N]       on-device speech recognition (whisper.cpp)\n"
                 "  bench <media|project.vela> [--frames N] [--runs R] [--only decode,seek,render,audio,export]\n"
                 "                 [--encoders a,b] [--sizes full,preview,native] [--json out.json]\n"
                 "                 decode/seek/render/mixer/export throughput (PERFORMANCE.md)\n"
                 "  bench-timeline [--clips 1000] [--runs 15] [--save out.vela --media file] [--json out.json]\n"
                 "                 edit operation timings on a large timeline\n"
                 "  soak <project.vela> [--minutes 10] [--sample 10] [--no-export] [--json out.json]\n"
                 "                 render/seek/mix/export loop sampling memory (leak check)\n";
    return 2;
}

bool parseRate(const std::string& s, FrameRate& r) {
    auto slash = s.find('/');
    try {
        if (slash == std::string::npos) {
            double v = std::stod(s);
            if (std::abs(v - 29.97) < 0.01) r = FrameRate(30000, 1001);
            else if (std::abs(v - 23.976) < 0.01) r = FrameRate(24000, 1001);
            else if (std::abs(v - 59.94) < 0.01) r = FrameRate(60000, 1001);
            else r = FrameRate(int64_t(std::lround(v)), 1);
        } else {
            r = FrameRate(std::stoll(s.substr(0, slash)), std::stoll(s.substr(slash + 1)));
        }
        return r.valid();
    } catch (...) {
        return false;
    }
}

bool parseSize(const std::string& s, int& w, int& h) {
    return std::sscanf(s.c_str(), "%dx%d", &w, &h) == 2 && w > 0 && h > 0;
}

VideoCodec parseCodec(const std::string& s) {
    if (s == "hevc" || s == "h265") return VideoCodec::HEVC;
    if (s == "prores") return VideoCodec::ProRes422;
    if (s == "proreshq") return VideoCodec::ProRes422HQ;
    if (s == "mpeg4") return VideoCodec::MPEG4;
    if (s == "ffv1") return VideoCodec::FFV1;
    return VideoCodec::H264;
}

json infoJson(const MediaInfo& m) {
    return {{"hasVideo", m.hasVideo},       {"hasAudio", m.hasAudio},       {"isStill", m.isStill},
            {"durationSeconds", ticksToSeconds(m.duration)},
            {"width", m.width},             {"height", m.height},
            {"frameRate", {m.frameRate.num, m.frameRate.den}},
            {"vfr", m.variableFrameRate},   {"rotation", m.rotation},       {"videoCodec", m.videoCodec},
            {"pixelFormat", m.pixelFormat}, {"sampleRate", m.sampleRate},   {"channels", m.channels},
            {"audioCodec", m.audioCodec},   {"container", m.container},     {"fileSize", m.fileSize}};
}

int cmdProbe(const std::string& path) {
    auto r = probeMedia(path);
    if (!r.ok) {
        std::cerr << "error: " << r.error << "\n";
        return 1;
    }
    std::cout << infoJson(r.info).dump(2) << "\n";
    return 0;
}

int cmdEncoders() {
    json j;
    for (auto c : {VideoCodec::H264, VideoCodec::HEVC, VideoCodec::ProRes422, VideoCodec::MPEG4, VideoCodec::FFV1})
        j[videoCodecName(c)] = availableEncoders(c);
    std::cout << j.dump(2) << "\n";
    return 0;
}

int cmdGenTest(std::vector<std::string> a) {
    TestPattern p;
    std::string out = a.at(0);
    for (size_t i = 1; i < a.size(); ++i) {
        auto next = [&]() -> std::string { return i + 1 < a.size() ? a[++i] : ""; };
        if (a[i] == "--frames") p.frames = std::stoll(next());
        else if (a[i] == "--fps") { if (!parseRate(next(), p.frameRate)) return usage(); }
        else if (a[i] == "--size") { if (!parseSize(next(), p.width, p.height)) return usage(); }
        else if (a[i] == "--seed") p.colorSeed = std::stoi(next());
        else if (a[i] == "--codec") p.codec = parseCodec(next());
        else if (a[i] == "--no-audio") p.audio = false;
        else if (a[i] == "--sync") p.syncEvery = std::stoi(next());
        else if (a[i] == "--detail") p.detail = true;
        else return usage();
    }
    if (p.codec == VideoCodec::FFV1 && p.audio) p.audioCodec = AudioCodec::PCM16;
    std::string err;
    if (!generateTestMedia(out, p, &err)) {
        std::cerr << "error: " << err << "\n";
        return 1;
    }
    std::cout << "wrote " << out << " (" << p.frames << " frames)\n";
    return 0;
}

int cmdNewProject(std::vector<std::string> a) {
    Project proj;
    Sequence seq;
    seq.id = proj.allocateId();
    seq.name = "Sequence 1";
    std::string out = a.at(0);
    std::vector<std::string> media;
    bool sizeSet = false, rateSet = false;
    for (size_t i = 1; i < a.size(); ++i) {
        if (a[i] == "--fps" && i + 1 < a.size()) { if (!parseRate(a[++i], seq.format.frameRate)) return usage(); rateSet = true; }
        else if (a[i] == "--size" && i + 1 < a.size()) { if (!parseSize(a[++i], seq.format.width, seq.format.height)) return usage(); sizeSet = true; }
        else media.push_back(a[i]);
    }
    Timeline tl(seq, proj.nextId);
    for (const auto& m : media) {
        auto r = probeMedia(m);
        if (!r.ok) {
            std::cerr << "error: " << m << ": " << r.error << "\n";
            return 1;
        }
        Asset asset;
        asset.id = proj.allocateId();
        asset.path = pathToUtf8(std::filesystem::absolute(pathFromUtf8(m)).lexically_normal());  // never store cwd-relative paths
        asset.name = pathToUtf8(pathFromUtf8(m).filename());
        asset.info = r.info;
        if (proj.assets.empty() && r.info.hasVideo) {  // first clip defines the format unless overridden
            if (!sizeSet) { seq.format.width = r.info.width; seq.format.height = r.info.height; }
            if (!rateSet) seq.format.frameRate = r.info.frameRate;
        }
        proj.assets[asset.id] = asset;
        Ticks dur = r.info.isStill ? 5 * kTicksPerSecond : r.info.duration;
        tl.append(tl.makeMediaClip(asset, 0, dur));
    }
    proj.sequences.push_back(seq);
    auto io = saveProject(proj, pathFromUtf8(out));
    if (!io) {
        std::cerr << "error: " << io.error << "\n";
        return 1;
    }
    std::cout << "wrote " << out << " (" << media.size() << " clips, " << ticksToSeconds(sequenceDuration(seq))
              << " s)\n";
    return 0;
}

// A project with one multicam clip of the given angle files (synchronised at their starts),
// cut to the next angle every --cut-every seconds (benchmarks: multicam playback and the
// Angle Viewer, PERFORMANCE.md).
int cmdNewMulticam(std::vector<std::string> a) {
    Project proj;
    Sequence seq;
    seq.id = proj.allocateId();
    seq.name = "Multicam";
    const std::string out = a.at(0);
    double cutEvery = 0;
    std::vector<std::string> media;
    for (size_t i = 1; i < a.size(); ++i) {
        if (a[i] == "--cut-every" && i + 1 < a.size()) cutEvery = std::stod(a[++i]);
        else media.push_back(a[i]);
    }
    if (media.size() < 2) return usage();
    std::vector<ObjectId> ids;
    for (const auto& m : media) {
        auto r = probeMedia(m);
        if (!r.ok) {
            std::cerr << "error: " << m << ": " << r.error << "\n";
            return 1;
        }
        Asset asset;
        asset.id = proj.allocateId();
        asset.path = pathToUtf8(std::filesystem::absolute(pathFromUtf8(m)).lexically_normal());
        asset.name = pathToUtf8(pathFromUtf8(m).filename());
        asset.info = r.info;
        if (proj.assets.empty() && r.info.hasVideo) seq.format = {r.info.width, r.info.height, r.info.frameRate};
        proj.assets[asset.id] = asset;
        ids.push_back(asset.id);
    }
    Timeline tl(seq, proj.nextId, {}, &proj.compounds, &proj.multicams);
    Multicam def = buildMulticam(proj, ids, std::vector<Ticks>(ids.size(), 0), "Multicam", proj.nextId);
    const std::vector<MulticamAngle> angles = def.angles;
    ObjectId clip = 0;
    if (auto r = tl.createMulticam(std::move(def), 0, &clip); !r) {
        std::cerr << "error: " << r.error << "\n";
        return 1;
    }
    int cuts = 0;
    if (cutEvery > 0) {
        const FrameRate rate = seq.format.frameRate;
        const Ticks step = std::max(rate.frameDuration(), rate.floorToFrame(Ticks(cutEvery * double(kTicksPerSecond))));
        for (Ticks t = step; t < sequenceDuration(seq); t += step) {
            ObjectId under = 0;
            for (const auto& pc : tl.layout())
                if (pc.clip->isMulticam() && pc.range.contains(t)) under = pc.clip->id;
            if (under && tl.cutAndSwitchAngle(under, t, angles[size_t(++cuts) % angles.size()].id)) continue;
            --cuts;
        }
    }
    proj.sequences.push_back(seq);
    auto io = saveProject(proj, pathFromUtf8(out));
    if (!io) {
        std::cerr << "error: " << io.error << "\n";
        return 1;
    }
    std::cout << "wrote " << out << " (" << angles.size() << " angles, " << cuts << " cuts, "
              << ticksToSeconds(sequenceDuration(seq)) << " s)\n";
    return 0;
}

int cmdExport(std::vector<std::string> a) {
    Project proj;
    auto io = loadProject(pathFromUtf8(a.at(0)), proj);
    if (!io || proj.sequences.empty()) {
        std::cerr << "error: " << (io ? "project has no sequence" : io.error) << "\n";
        return 1;
    }
    ExportSettings s;
    s.path = a.at(1);
    for (size_t i = 2; i < a.size(); ++i) {
        auto next = [&]() -> std::string { return i + 1 < a.size() ? a[++i] : ""; };
        if (a[i] == "--codec") s.codec = parseCodec(next());
        else if (a[i] == "--encoder") s.forceEncoder = next();
        else if (a[i] == "--size") { if (!parseSize(next(), s.width, s.height)) return usage(); }
        else if (a[i] == "--bitrate") s.videoBitrate = std::stoll(next());
        else return usage();
    }
    int lastPct = -1;
    auto r = exportSequence(proj, proj.sequences.front(), s, [&](double f) {
        int pct = int(f * 100);
        if (pct != lastPct && pct % 10 == 0) {
            std::cerr << pct << "% ";
            lastPct = pct;
        }
        return true;
    });
    std::cerr << "\n";
    if (!r.ok) {
        std::cerr << "error: " << r.error << "\n";
        return 1;
    }
    std::cout << json{{"output", s.path}, {"encoder", r.encoder}, {"frames", r.frames}, {"seconds", r.seconds},
                      {"fps", r.seconds > 0 ? r.frames / r.seconds : 0}}
                     .dump(2)
              << "\n";
    return 0;
}

int cmdVerify(const std::string& path) {
    VideoDecoder dec;
    std::string err;
    if (!dec.open(path, &err)) {
        std::cerr << "error: " << err << "\n";
        return 1;
    }
    const auto& info = dec.info();
    int64_t n = info.frameRate.ticksToNearestFrame(info.duration);
    std::vector<int> codes;
    int unreadable = 0, flashes = 0;
    for (int64_t i = 0; i < n; ++i) {
        auto img = dec.frameAt(info.frameRate.frameToTicks(i));
        int c = img ? readFrameCode(*img) : -1;
        if (c < 0) ++unreadable;
        if (img && readSyncFlash(*img)) ++flashes;
        codes.push_back(c);
    }
    // Compress the code list into runs of consecutive frames, e.g. [[0,29],[60,89]].
    json runs = json::array();
    for (size_t i = 0; i < codes.size();) {
        size_t j = i;
        while (j + 1 < codes.size() && codes[j] >= 0 && codes[j + 1] == codes[j] + 1) ++j;
        runs.push_back({codes[i], codes[j]});
        i = j + 1;
    }
    std::cout << json{{"frames", n}, {"unreadable", unreadable}, {"syncFlashes", flashes}, {"runs", runs},
                      {"info", infoJson(info)}}
                     .dump(2)
              << "\n";
    return 0;
}

void printWarnings(const FcpxmlResult& r) {
    for (const auto& w : r.warnings) std::cerr << "warning: " << w << "\n";
}

int cmdExportFcpxml(const std::vector<std::string>& a) {
    Project proj;
    auto io = loadProject(pathFromUtf8(a.at(0)), proj);
    if (!io || proj.sequences.empty()) {
        std::cerr << "error: " << (io ? "project has no sequence" : io.error) << "\n";
        return 1;
    }
    auto r = exportFcpxmlFile(proj, proj.sequences.front(), a.at(1));
    printWarnings(r);
    if (!r.ok) {
        std::cerr << "error: " << r.error << "\n";
        return 1;
    }
    std::cout << "wrote " << a.at(1) << "\n";
    return 0;
}

int cmdImportFcpxml(const std::vector<std::string>& a) {
    Project proj;
    auto r = importFcpxmlFile(a.at(0), proj);
    printWarnings(r);
    if (!r.ok) {
        std::cerr << "error: " << r.error << "\n";
        return 1;
    }
    // Refresh media info from the files themselves where they exist.
    for (auto& [id, asset] : proj.assets)
        if (asset.online)
            if (auto pr = probeMedia(asset.path); pr.ok) asset.info = pr.info;
    auto io = saveProject(proj, pathFromUtf8(a.at(1)));
    if (!io) {
        std::cerr << "error: " << io.error << "\n";
        return 1;
    }
    std::cout << "wrote " << a.at(1) << " (" << proj.assets.size() << " assets)\n";
    return 0;
}

int cmdRenderFrame(std::vector<std::string> a) {
    Project proj;
    auto io = loadProject(pathFromUtf8(a.at(0)), proj);
    if (!io || proj.sequences.empty()) {
        std::cerr << "error: " << io.error << "\n";
        return 1;
    }
    const auto& seq = proj.sequences.front();
    int w = seq.format.width, h = seq.format.height;
    for (size_t i = 3; i + 1 < a.size(); ++i)
        if (a[i] == "--size") parseSize(a[++i], w, h);
    FrameRenderer r;
    auto img = r.render(proj, seq, seq.format.frameRate.frameToTicks(std::stoll(a.at(1))), w, h);
    std::ofstream f(pathFromUtf8(a.at(2)), std::ios::binary);
    f << "P6\n" << img->width << " " << img->height << "\n255\n";
    for (int y = 0; y < img->height; ++y)
        for (int x = 0; x < img->width; ++x) f.write(reinterpret_cast<const char*>(img->row(y) + x * 4), 3);
    std::cout << "wrote " << a.at(2) << " (frame code " << readFrameCode(*img) << ")\n";
    return 0;
}

// ---- AI analysis (vela_ai) --------------------------------------------------------

bool isProjectFile(const std::string& p) {
    return p.size() > 5 && (p.compare(p.size() - 5, 5, ".vela") == 0 || p.compare(p.size() - 5, 5, ".VELA") == 0);
}

json finiteOrNull(double v) { return std::isfinite(v) ? json(v) : json(nullptr); }

json rangesJson(const std::vector<TimeRange>& ranges, const FrameRate& rate) {
    json arr = json::array();
    for (const auto& r : ranges)
        arr.push_back({{"start", ticksToSeconds(r.start)},
                       {"end", ticksToSeconds(r.end())},
                       {"duration", ticksToSeconds(r.duration)},
                       {"startFrame", rate.ticksToNearestFrame(r.start)},
                       {"endFrame", rate.ticksToNearestFrame(r.end())},
                       {"startTimecode", formatTimecode(r.start, rate)}});
    return arr;
}

int cmdSilence(std::vector<std::string> a) {
    ai::SilenceOptions opt;
    for (size_t i = 1; i < a.size(); ++i) {
        auto next = [&]() -> std::string { return i + 1 < a.size() ? a[++i] : "0"; };
        if (a[i] == "--threshold") opt.thresholdDb = std::stod(next());
        else if (a[i] == "--min") opt.minDuration = std::stod(next());
        else if (a[i] == "--padding") opt.padding = std::stod(next());
        else return usage();
    }
    std::vector<TimeRange> ranges;
    FrameRate rate;
    json out;
    if (isProjectFile(a.at(0))) {
        Project proj;
        auto io = loadProject(pathFromUtf8(a[0]), proj);
        if (!io) {
            std::cerr << "error: " << io.error << "\n";
            return 1;
        }
        if (proj.sequences.empty()) {
            std::cerr << "error: the project has no sequence\n";
            return 1;
        }
        const Sequence& seq = proj.sequences.front();
        rate = seq.format.frameRate;
        ranges = ai::detectSilence(proj, seq, opt);
        out["sequence"] = seq.name;
        out["durationSeconds"] = ticksToSeconds(sequenceDuration(seq));
    } else {
        std::string err;
        auto probe = probeMedia(a[0]);
        if (!probe.ok) {
            std::cerr << "error: " << probe.error << "\n";
            return 1;
        }
        rate = probe.info.frameRate.valid() ? probe.info.frameRate : FrameRate(30, 1);
        ranges = ai::detectSilenceInFile(a[0], opt, &err);
        if (!err.empty()) {
            std::cerr << "error: " << err << "\n";
            return 1;
        }
        out["durationSeconds"] = ticksToSeconds(probe.info.duration);
    }
    const auto sum = ai::summarizeRanges(ranges);
    out["thresholdDb"] = opt.thresholdDb;
    out["minSeconds"] = opt.minDuration;
    out["paddingSeconds"] = opt.padding;
    out["frameRate"] = {rate.num, rate.den};
    out["count"] = sum.count;
    out["totalSeconds"] = ticksToSeconds(sum.total);
    out["ranges"] = rangesJson(ranges, rate);
    std::cout << out.dump(2) << "\n";
    return 0;
}

int cmdScenes(std::vector<std::string> a) {
    ai::SceneOptions opt;
    for (size_t i = 1; i < a.size(); ++i) {
        if (a[i] == "--min-diff" && i + 1 < a.size()) opt.minDifference = std::stod(a[++i]);
        else return usage();
    }
    auto res = ai::detectSceneCuts(a.at(0), opt);
    if (!res.ok) {
        std::cerr << "error: " << res.error << "\n";
        return 1;
    }
    auto probe = probeMedia(a[0]);
    const FrameRate rate = probe.ok && probe.info.frameRate.valid() ? probe.info.frameRate : FrameRate(30, 1);
    json cuts = json::array();
    for (Ticks t : res.cuts)
        cuts.push_back({{"seconds", ticksToSeconds(t)}, {"frame", rate.ticksToNearestFrame(t)},
                        {"timecode", formatTimecode(t, rate)}});
    std::cout << json{{"framesAnalysed", res.framesAnalysed}, {"frameRate", {rate.num, rate.den}},
                      {"count", res.cuts.size()}, {"cuts", cuts}}
                     .dump(2)
              << "\n";
    return 0;
}

int cmdLoudness(const std::string& path) {
    ai::LoudnessResult r;
    if (isProjectFile(path)) {
        Project proj;
        auto io = loadProject(pathFromUtf8(path), proj);
        if (!io || proj.sequences.empty()) {
            std::cerr << "error: " << (io ? std::string("the project has no sequence") : io.error) << "\n";
            return 1;
        }
        r = ai::measureSequenceLoudness(proj, proj.sequences.front());
    } else {
        r = ai::measureFileLoudness(path);
    }
    if (!r.ok) {
        std::cerr << "error: " << r.error << "\n";
        return 1;
    }
    std::cout << json{{"integratedLufs", finiteOrNull(r.integratedLufs)},
                      {"loudnessRangeLu", r.loudnessRangeLu},
                      {"samplePeakDbfs", finiteOrNull(r.samplePeakDb)},
                      {"seconds", r.seconds},
                      {"standard", "EBU R128 / ITU-R BS.1770 (libebur128); peak is sample peak, not true peak"}}
                     .dump(2)
              << "\n";
    return 0;
}

int cmdTranscribe(std::vector<std::string> a) {
    ai::TranscribeOptions opt;
    std::string srt;
    for (size_t i = 1; i < a.size(); ++i) {
        auto next = [&]() -> std::string { return i + 1 < a.size() ? a[++i] : ""; };
        if (a[i] == "--model") opt.modelPath = next();
        else if (a[i] == "--lang") opt.language = next();
        else if (a[i] == "--srt") srt = next();
        else if (a[i] == "--threads") opt.threads = std::stoi(next());
        else return usage();
    }
    if (opt.modelPath.empty()) {
        std::cerr << "error: --model <ggml model file> is required (models are never downloaded by the CLI)\n";
        return 2;
    }
    std::cerr << "whisper: " << ai::whisperSystemInfo() << "\n";
    int lastPct = -1;
    auto res = ai::transcribeFile(a.at(0), opt, [&](double f) {
        int pct = int(f * 100);
        if (pct / 10 != lastPct / 10) std::cerr << "progress " << pct << "%\n";
        lastPct = pct;
        return true;
    });
    if (!res.ok) {
        std::cerr << "error: " << res.error << "\n";
        return 1;
    }
    for (const auto& s : res.transcript.segments) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "[%8.2f --> %8.2f] ", ticksToSeconds(s.start), ticksToSeconds(s.end));
        std::cout << buf << s.text << "\n";
    }
    std::cerr << "language " << res.transcript.language << ", " << res.transcript.segments.size() << " segment(s), "
              << res.seconds << " s\n";
    if (!srt.empty()) {
        auto probe = probeMedia(a[0]);
        const FrameRate rate = probe.ok && probe.info.hasVideo && probe.info.frameRate.valid() ? probe.info.frameRate
                                                                                              : FrameRate(100, 1);
        std::string err;
        if (!writeSrtFile(srt, ai::transcriptToCues(res.transcript, rate), &err)) {
            std::cerr << "error: " << err << "\n";
            return 1;
        }
        std::cerr << "wrote " << srt << "\n";
    }
    return 0;
}

}  // namespace

int run(std::vector<std::string> args) {
    if (args.empty()) return usage();
    initMediaLibrary();
    std::string cmd = args[0];
    if (cmd == "export" || cmd == "render-frame" || cmd == "bench" || cmd == "soak") {  // titles need a rasterizer
        ensureGuiApplication();
        installTitleRasterizer();
        // Plug-in effects render here exactly as in the app: "<exe dir>/plugins", then any
        // folders in VELA_PLUGIN_PATH (';' on Windows, ':' elsewhere).
        PluginLoadReport plugins;
        if (const std::string exe = executableDirectory(); !exe.empty()) loadPluginsFrom(exe + "/plugins", plugins);
        if (const char* env = std::getenv("VELA_PLUGIN_PATH")) {
#ifdef _WIN32
            const char sep = ';';
#else
            const char sep = ':';
#endif
            std::string list = env;
            for (size_t a = 0; a <= list.size();) {
                const size_t b = std::min(list.find(sep, a), list.size());
                if (b > a) loadPluginsFrom(list.substr(a, b - a), plugins);
                a = b + 1;
            }
        }
        for (const auto& e : plugins.errors) std::cerr << "warning: plug-in " << e << '\n';
    }
    std::vector<std::string> rest(args.begin() + 1, args.end());
    try {
        if (cmd == "version") {
            std::cout << "Vela " VELA_VERSION " - " << ffmpegVersionString() << "\n";
            return 0;
        }
        if (cmd == "probe" && rest.size() == 1) return cmdProbe(rest[0]);
        if (cmd == "encoders") return cmdEncoders();
        if (cmd == "gen-test" && !rest.empty()) return cmdGenTest(rest);
        if (cmd == "new-project" && !rest.empty()) return cmdNewProject(rest);
        if (cmd == "new-multicam" && rest.size() >= 3) return cmdNewMulticam(rest);
        if (cmd == "export" && rest.size() >= 2) return cmdExport(rest);
        if (cmd == "verify" && rest.size() == 1) return cmdVerify(rest[0]);
        if (cmd == "render-frame" && rest.size() >= 3) return cmdRenderFrame(rest);
        if (cmd == "export-fcpxml" && rest.size() == 2) return cmdExportFcpxml(rest);
        if (cmd == "import-fcpxml" && rest.size() == 2) return cmdImportFcpxml(rest);
        if (cmd == "silence" && !rest.empty()) return cmdSilence(rest);
        if (cmd == "scenes" && !rest.empty()) return cmdScenes(rest);
        if (cmd == "loudness" && rest.size() == 1) return cmdLoudness(rest[0]);
        if (cmd == "transcribe" && !rest.empty()) return cmdTranscribe(rest);
        if (cmd == "bench" && !rest.empty()) return cli::cmdBench(rest);
        if (cmd == "bench-timeline") return cli::cmdBenchTimeline(rest);
        if (cmd == "soak" && !rest.empty()) return cli::cmdSoak(rest);
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    return usage();
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        int n = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s(size_t(n > 0 ? n - 1 : 0), '\0');
        WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, s.data(), n, nullptr, nullptr);
        args.push_back(std::move(s));
    }
    return run(std::move(args));
}
#else
int main(int argc, char** argv) { return run(std::vector<std::string>(argv + 1, argv + argc)); }
#endif
