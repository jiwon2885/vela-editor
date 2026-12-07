// vela-cli bench / bench-timeline / soak. Every number printed here is a measurement on the
// machine running the command; PERFORMANCE.md records the procedures and results.
#include "Bench.h"

#include "vela/core/ProjectIO.h"
#include "vela/core/Timeline.h"
#include "vela/media/AudioEffects.h"
#include "vela/media/Bench.h"
#include "vela/media/Effects.h"
#include "vela/media/Export.h"
#include "vela/media/Media.h"
#include "vela/media/Render.h"
#include "vela/media/TransportAudio.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <random>
#include <set>
#include <sstream>
#include <thread>

namespace vela::cli {

namespace {

using nlohmann::json;
using bench::Stopwatch;
namespace fs = std::filesystem;

constexpr int kPreviewW = 960, kPreviewH = 540;

json summaryJson(const bench::Summary& s) {
    return {{"median", s.median}, {"min", s.min}, {"max", s.max}, {"mean", s.mean}, {"p90", s.p90}, {"n", s.n}};
}

double mb(int64_t bytes) { return double(bytes) / (1024.0 * 1024.0); }

json processJson() {
    const auto p = bench::processStats();
    return {{"cpuSeconds", p.cpuSeconds}, {"rssMB", mb(p.rssBytes)}, {"peakRssMB", mb(p.peakRssBytes)},
            {"privateMB", mb(p.privateBytes)}};
}

std::vector<std::string> splitList(const std::string& s) {
    std::vector<std::string> out;
    std::stringstream ss(s);
    for (std::string item; std::getline(ss, item, ',');)
        if (!item.empty()) out.push_back(item);
    return out;
}

bool isProject(const std::string& p) {
    return p.size() > 5 && (p.compare(p.size() - 5, 5, ".vela") == 0 || p.compare(p.size() - 5, 5, ".VELA") == 0);
}

void writeJson(const json& j, const std::string& path) {
    std::cout << j.dump(2) << "\n";
    if (path.empty()) return;
    std::ofstream f(pathFromUtf8(path), std::ios::binary);
    f << j.dump(2) << "\n";
}

std::string tempPath(const std::string& name) { return pathToUtf8(fs::temp_directory_path() / name); }

// ---- bench ---------------------------------------------------------------------------

struct Options {
    int frames = 150;  // frames per timed run
    int runs = 3;
    std::set<std::string> only;
    std::vector<std::string> encoders;
    std::set<std::string> sizes{"full", "preview"};
    std::string json;
    std::string saveScenarios;  // directory: write the generated scenario projects there
    bool wants(const char* what) const { return only.empty() || only.count(what) > 0; }
};

// A one-sequence project around one media file (the sequence takes the media's format).
struct MediaProject {
    Project proj;
    Asset asset;
    Sequence& seq() { return proj.sequences.front(); }
};

MediaProject makeProject(const std::string& path, const MediaInfo& info) {
    MediaProject m;
    Sequence seq;
    seq.id = m.proj.allocateId();
    seq.name = "Bench";
    if (info.hasVideo) seq.format = {info.width, info.height, info.frameRate};
    m.asset.id = m.proj.allocateId();
    m.asset.path = path;
    m.asset.name = pathToUtf8(pathFromUtf8(path).filename());
    m.asset.info = info;
    m.proj.assets[m.asset.id] = m.asset;
    m.proj.sequences.push_back(seq);
    return m;
}

struct Scenario {
    std::string name;
    Project proj;
    Ticks start = 0;  // first rendered frame
};

std::vector<Scenario> mediaScenarios(const std::string& path, const MediaInfo& info, int framesNeeded) {
    std::vector<Scenario> out;
    const FrameRate rate = info.frameRate;
    const Ticks dur = info.duration;
    {  // (a) one clip
        MediaProject m = makeProject(path, info);
        Timeline tl(m.seq(), m.proj.nextId);
        tl.append(tl.makeMediaClip(m.asset, 0, dur));
        out.push_back({"single", m.proj, 0});
    }
    {  // (b) three stacked layers with scale/opacity/position
        MediaProject m = makeProject(path, info);
        Timeline tl(m.seq(), m.proj.nextId);
        tl.append(tl.makeMediaClip(m.asset, 0, dur));
        const Ticks off1 = std::min<Ticks>(5 * kTicksPerSecond, dur / 4), off2 = std::min<Ticks>(10 * kTicksPerSecond, dur / 3);
        Clip c1 = tl.makeMediaClip(m.asset, off1, dur - off1);
        c1.settings.scale = 0.6;
        c1.settings.opacity = 0.8;
        c1.settings.positionX = -0.2;
        Clip c2 = tl.makeMediaClip(m.asset, off2, dur - off2);
        c2.settings.scale = 0.4;
        c2.settings.opacity = 0.6;
        c2.settings.positionX = 0.25;
        c2.settings.positionY = 0.2;
        tl.connect(std::move(c1), 0, 1);
        tl.connect(std::move(c2), 0, 2);
        out.push_back({"layers3", m.proj, 0});
    }
    {  // (c) colour correction + Gaussian blur on one clip
        MediaProject m = makeProject(path, info);
        Timeline tl(m.seq(), m.proj.nextId);
        Clip c = tl.makeMediaClip(m.asset, 0, dur);
        Effect color = makeEffect("color");
        color.params["exposure"].value = 0.3;
        color.params["contrast"].value = 0.15;
        color.params["saturation"].value = 1.25;
        Effect blur = makeEffect("blur");
        blur.params["radius"].value = 10;
        c.effects = {color, blur};
        tl.append(std::move(c));
        out.push_back({"color+blur", m.proj, 0});
    }
    {  // (d) cross-dissolve: the timed frames all lie inside the transition
        MediaProject m = makeProject(path, info);
        Timeline tl(m.seq(), m.proj.nextId);
        const Ticks half = rate.floorToFrame(dur / 2);
        Clip a = tl.makeMediaClip(m.asset, 0, half);
        Clip b = tl.makeMediaClip(m.asset, half, dur - half);
        const ObjectId aId = a.id;
        tl.append(std::move(a));
        tl.append(std::move(b));
        Ticks d = rate.frameToTicks(framesNeeded + 2);
        d = std::min(d, rate.floorToFrame(std::min(half, dur - half)));
        if (tl.setTransition(aId, d, "cross-dissolve")) {
            tl.finish();
            out.push_back({"dissolve", m.proj, half - d / 2});
        }
    }
    return out;
}

// Many retimed clips with Preserve Pitch (WSOLA in the mixer): 2 s primary clips from
// different source ranges cycling through 50/75/125/150/200/80 %, each with a 1 s connected
// clip below at 125 %, so two stretchers run at once and re-anchor at every clip boundary.
Project retimedScenario(const std::string& path, const MediaInfo& info) {
    MediaProject m = makeProject(path, info);
    Timeline tl(m.seq(), m.proj.nextId);
    const Rational speeds[] = {{1, 2}, {3, 4}, {5, 4}, {3, 2}, {2, 1}, {4, 5}};
    const FrameRate rate = info.frameRate;
    const Ticks len = 2 * kTicksPerSecond;
    const Ticks room = std::max<Ticks>(1, info.duration - 5 * kTicksPerSecond);
    for (int i = 0; i < 30; ++i) {
        const Rational sp = speeds[i % 6];
        const Ticks in = rate.floorToFrame((Ticks(i) * 7 * kTicksPerSecond / 3) % room);
        Clip c = tl.makeMediaClip(m.asset, in, rate.floorToFrame(mulDivRound(len, sp.num, sp.den)));
        const ObjectId id = c.id;
        tl.append(std::move(c));
        tl.setSpeed(id, sp);
    }
    Ticks pos = 0;
    std::vector<std::pair<ObjectId, Ticks>> starts;
    for (const auto& c : m.seq().primary) {
        starts.push_back({c.id, pos});
        pos += c.duration;
    }
    for (const auto& [id, at] : starts) {
        Clip c = tl.makeMediaClip(m.asset, kTicksPerSecond, rate.floorToFrame(kTicksPerSecond * 5 / 4));
        const ObjectId cid = c.id;
        if (tl.connect(std::move(c), at + kTicksPerSecond / 4, -1)) tl.setSpeed(cid, {5, 4});
    }
    tl.finish();
    return m.proj;
}

json renderBreakdown(const RenderStats& s) {
    const double n = s.frames ? double(s.frames) : 1.0;
    return {{"totalMs", s.totalMs / n},     {"setupMs", s.setupMs / n},         {"decodeMs", s.decodeMs / n},
            {"effectsMs", s.effectsMs / n}, {"compositeMs", s.compositeMs / n}, {"transitionMs", s.transitionMs / n},
            {"decoderOpens", s.decoderOpens}};
}

// Sequential render of `frames` frames per run from `start`; frames continue across runs
// (no seeks), after a short warm-up that opens the decoders.
json benchRender(const Project& proj, const Sequence& seq, Ticks start, int w, int h, const Options& o) {
    FrameRenderer r;
    const FrameRate rate = seq.format.frameRate;
    const int64_t last = rate.ticksToFrame(std::max<Ticks>(0, sequenceDuration(seq) - 1));
    int64_t next = rate.ticksToFrame(start);
    for (int i = 0; i < 3 && next <= last; ++i) r.render(proj, seq, rate.frameToTicks(next++), w, h);
    r.resetStats();
    std::vector<double> fps;
    for (int run = 0; run < o.runs; ++run) {
        Stopwatch sw;
        int n = 0;
        for (; n < o.frames && next <= last; ++n) r.render(proj, seq, rate.frameToTicks(next++), w, h);
        if (n == 0) break;
        fps.push_back(n / sw.seconds());
    }
    return {{"width", w}, {"height", h}, {"fps", summaryJson(bench::summarize(fps))}, {"perFrame", renderBreakdown(r.stats())}};
}

// FNV-1a of every rendered pixel of `frames` sequential frames (output identity checks
// between builds: the hashes must not change when only speed changes).
std::string renderChecksum(const Project& proj, const Sequence& seq, Ticks start, int w, int h, int frames) {
    FrameRenderer r;
    const FrameRate rate = seq.format.frameRate;
    int64_t f = rate.ticksToFrame(start);
    uint64_t hash = 1469598103934665603ull;
    for (int i = 0; i < frames; ++i) {
        ImagePtr img = r.render(proj, seq, rate.frameToTicks(f + i), w, h);
        if (!img) continue;
        for (uint8_t v : img->pixels) hash = (hash ^ v) * 1099511628211ull;
    }
    char buf[17];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(hash));
    return buf;
}

json benchDecode(const std::string& path, bool hw, int w, int h, const Options& o) {
    VideoDecoder d;
    std::string err;
    if (!d.open(path, &err, hw)) return {{"error", err}};
    const FrameRate rate = d.info().frameRate;
    const int64_t last = rate.ticksToFrame(std::max<Ticks>(0, d.info().duration - 1));
    int64_t next = 0;
    d.frameAt(rate.frameToTicks(next++), w, h);
    std::vector<double> fps;
    for (int run = 0; run < o.runs; ++run) {
        Stopwatch sw;
        int n = 0;
        for (; n < o.frames && next <= last; ++n) d.frameAt(rate.frameToTicks(next++), w, h);
        if (n == 0) break;
        fps.push_back(n / sw.seconds());
    }
    const auto& t = d.timing();
    const double nd = std::max(1, d.decodedCount());
    return {{"requestedHardware", hw},
            {"hardware", d.usingHardware()},
            {"width", w},
            {"height", h},
            {"fps", summaryJson(bench::summarize(fps))},
            {"perFrameMs", {{"decode", t.decodeMs / nd},
                            {"transfer", t.transfers ? t.transferMs / t.transfers : 0.0},
                            {"convert", t.conversions ? t.convertMs / t.conversions : 0.0}}}};
}

// Threaded conversion must not change pictures: compare with a single-threaded decoder.
json verifyConversionThreads(const std::string& path, bool hw) {
    VideoDecoder one, many;
    if (!one.open(path, nullptr, hw) || !many.open(path, nullptr, hw)) return {{"error", "open failed"}};
    one.setConversionThreads(1);
    const FrameRate rate = one.info().frameRate;
    int compared = 0, different = 0;
    for (auto [w, h] : {std::pair{0, 0}, {kPreviewW, kPreviewH}, {1280, 720}})
        for (int f = 0; f < 10; ++f) {
            auto a = one.frameAt(rate.frameToTicks(f), w, h), b = many.frameAt(rate.frameToTicks(f), w, h);
            ++compared;
            if (!a || !b || a->pixels != b->pixels) ++different;
        }
    return {{"hardware", hw}, {"framesCompared", compared}, {"framesDifferent", different}};
}

json benchSeek(const std::string& path, bool hw, const Options& o) {
    VideoDecoder d;
    std::string err;
    if (!d.open(path, &err, hw)) return {{"error", err}};
    const MediaInfo& info = d.info();
    const Ticks span = std::max<Ticks>(1, info.duration - kTicksPerSecond);
    std::mt19937_64 rng(42);
    std::vector<double> ms;
    d.frameAt(0, kPreviewW, kPreviewH);
    for (int i = 0; i < 20 * o.runs; ++i) {
        const Ticks t = info.frameRate.floorToFrame(Ticks(rng() % uint64_t(span)));
        Stopwatch sw;
        d.frameAt(t, kPreviewW, kPreviewH);
        ms.push_back(sw.ms());
    }
    return {{"requestedHardware", hw}, {"hardware", d.usingHardware()}, {"latencyMs", summaryJson(bench::summarize(ms))},
            {"seeks", d.seekCount()}};
}

// Realtime factor of AudioMixer::mix in playback-sized chunks (1024 frames).
json benchAudio(const Project& proj, const Sequence& seq, Ticks dur, const Options& o) {
    AudioMixer mixer(48000, 2);
    std::vector<float> buf(1024 * 2);
    const int64_t total = ticksToSamples(dur, 48000);
    const int64_t perRun = std::min<int64_t>(48000 * 20, total / std::max(1, o.runs));
    if (perRun < 1024) return {{"error", "too short"}};
    std::vector<double> rtf;
    int64_t pos = 0;
    for (int run = 0; run < o.runs; ++run) {
        Stopwatch sw;
        for (int64_t s = 0; s < perRun; s += 1024) mixer.mix(proj, seq, pos + s, 1024, buf.data());
        pos += perRun;
        rtf.push_back((double(perRun) / 48000.0) / sw.seconds());
    }
    return {{"secondsPerRun", double(perRun) / 48000.0}, {"realtimeFactor", summaryJson(bench::summarize(rtf))}};
}

// Realtime factor of the playback transport at a shuttle rate (output seconds produced per
// second of CPU time, 1024-sample chunks like the playback audio worker).
json benchTransport(const Project& proj, const Sequence& seq, double rate, const Options& o) {
    AudioMixer mixer(48000, 2);
    TransportAudio tr(48000, 2);
    std::vector<float> buf(1024 * 2);
    const int64_t total = ticksToSamples(sequenceDuration(seq), 48000);
    // Output seconds per run: the timeline covered is |rate| times as long.
    const int64_t perRun = std::min<int64_t>(48000 * 5, int64_t(double(total) / std::abs(rate) / std::max(1, o.runs)));
    if (perRun < 1024) return {{"error", "too short"}};
    std::vector<double> rtf;
    for (int run = 0; run < o.runs; ++run) {
        const int64_t start = rate > 0 ? int64_t(double(run * perRun) * rate) : total - 1 - int64_t(double(run * perRun) * -rate);
        tr.start(start, rate);
        Stopwatch sw;
        for (int64_t s = 0; s < perRun; s += 1024) tr.render(mixer, proj, seq, 1024, buf.data());
        rtf.push_back((double(perRun) / 48000.0) / sw.seconds());
    }
    return {{"outputSecondsPerRun", double(perRun) / 48000.0}, {"realtimeFactor", summaryJson(bench::summarize(rtf))}};
}

json benchExport(const Project& proj, const Sequence& seq, const std::string& encoder, VideoCodec codec, int frames,
                 const Options& o) {
    const char* ext = codec == VideoCodec::ProRes422 ? ".mov" : codec == VideoCodec::FFV1 ? ".mkv" : ".mp4";
    std::vector<double> fps;
    std::string error;
    for (int run = 0; run < o.runs; ++run) {
        ExportSettings s;
        s.path = tempPath("vela-bench-" + encoder + ext);
        s.codec = codec;
        s.forceEncoder = encoder;
        s.audioCodec = codec == VideoCodec::FFV1 ? AudioCodec::PCM16 : AudioCodec::AAC;
        s.range = {0, std::min(sequenceDuration(seq), seq.format.frameRate.frameToTicks(frames))};
        auto r = exportSequence(proj, seq, s);
        std::error_code ec;
        fs::remove(pathFromUtf8(s.path), ec);
        if (!r.ok) {
            error = r.error;
            break;
        }
        fps.push_back(double(r.frames) / r.seconds);
    }
    json j{{"encoder", encoder}, {"codec", videoCodecName(codec)}, {"fps", summaryJson(bench::summarize(fps))}};
    if (!error.empty()) j["error"] = error;
    return j;
}

json exportAll(const Project& proj, const Sequence& seq, const Options& o) {
    json out = json::array();
    const std::pair<VideoCodec, const char*> codecs[] = {{VideoCodec::H264, "h264"},     {VideoCodec::HEVC, "hevc"},
                                                         {VideoCodec::ProRes422, "prores"}, {VideoCodec::MPEG4, "mpeg4"},
                                                         {VideoCodec::FFV1, "ffv1"}};
    for (const auto& [codec, name] : codecs) {
        for (const auto& enc : availableEncoders(codec, seq.format.width, seq.format.height)) {
            if (!o.encoders.empty() && std::find(o.encoders.begin(), o.encoders.end(), enc) == o.encoders.end()) continue;
            std::cerr << "  export " << enc << " ...\n";
            out.push_back(benchExport(proj, seq, enc, codec, o.frames, o));
        }
    }
    return out;
}

std::pair<int, int> previewFit(const VideoFormat& f) {
    const double s = std::min({double(kPreviewW) / f.width, double(kPreviewH) / f.height, 1.0});
    return {std::max(16, int(f.width * s) & ~1), std::max(16, int(f.height * s) & ~1)};
}

json machineJson() {
    return {{"hardwareThreads", std::thread::hardware_concurrency()}, {"ffmpeg", ffmpegVersionString()},
#if defined(_WIN32)
            {"os", "windows"}
#elif defined(__APPLE__)
            {"os", "macos"}
#else
            {"os", "other"}
#endif
    };
}

}  // namespace

int cmdBench(const std::vector<std::string>& a) {
    Options o;
    const std::string input = a.at(0);
    for (size_t i = 1; i < a.size(); ++i) {
        auto next = [&]() -> std::string { return i + 1 < a.size() ? a[++i] : ""; };
        if (a[i] == "--frames") o.frames = std::max(1, std::stoi(next()));
        else if (a[i] == "--runs") o.runs = std::max(1, std::stoi(next()));
        else if (a[i] == "--only") for (auto& s : splitList(next())) o.only.insert(s);
        else if (a[i] == "--encoders") o.encoders = splitList(next());
        else if (a[i] == "--sizes") { o.sizes.clear(); for (auto& s : splitList(next())) o.sizes.insert(s); }
        else if (a[i] == "--json") o.json = next();
        else if (a[i] == "--save-scenarios") o.saveScenarios = next();
        else {
            std::cerr << "bench: unknown option " << a[i] << "\n";
            return 2;
        }
    }
    json out{{"tool", "vela-cli bench"}, {"input", input}, {"framesPerRun", o.frames}, {"runs", o.runs},
             {"machine", machineJson()}};
    std::vector<std::pair<int, int>> sizes;
    auto addSizes = [&](const VideoFormat& f) {
        if (o.sizes.count("full")) sizes.push_back({1920, 1080});
        if (o.sizes.count("preview")) sizes.push_back(previewFit(f));
        if (o.sizes.count("native")) sizes.push_back({f.width, f.height});
    };

    if (isProject(input)) {
        Project proj;
        auto io = loadProject(pathFromUtf8(input), proj);
        if (!io || proj.sequences.empty()) {
            std::cerr << "error: " << (io ? "project has no sequence" : io.error) << "\n";
            return 1;
        }
        const Sequence& seq = proj.sequences.front();
        addSizes(seq.format);
        if (o.wants("render")) {
            json r = json::array();
            for (auto [w, h] : sizes) {
                std::cerr << "render project " << w << "x" << h << " ...\n";
                r.push_back(benchRender(proj, seq, 0, w, h, o));
            }
            out["render"] = {{"project", r}};
        }
        if (o.wants("checksum")) {
            json c;
            // 10 sequential frames at 0, 1/3 and 2/3 of the sequence (e.g. several multicam angles).
            const Ticks dur = sequenceDuration(seq);
            for (auto [w, h] : sizes)
                for (int k = 0; k < 3; ++k) {
                    const Ticks at = seq.format.frameRate.floorToFrame(dur * k / 3);
                    c["project@" + std::to_string(k) + "/3 " + std::to_string(w) + "x" + std::to_string(h)] =
                        renderChecksum(proj, seq, at, w, h, 10);
                }
            out["checksums"] = c;
        }
        if (o.wants("audio")) {
            std::cerr << "audio project ...\n";
            json au{{"project", benchAudio(proj, seq, sequenceDuration(seq), o)}};
            json tp;
            for (double rate : {2.0, 8.0}) {
                std::cerr << "transport " << rate << "x ...\n";
                tp[std::to_string(rate).substr(0, std::to_string(rate).find('.') + 2) + "x"] = benchTransport(proj, seq, rate, o);
            }
            au["transport"] = tp;
            out["audio"] = au;
        }
        if (o.wants("export")) out["export"] = exportAll(proj, seq, o);
        out["process"] = processJson();
        writeJson(out, o.json);
        return 0;
    }

    auto pr = probeMedia(input);
    if (!pr.ok) {
        std::cerr << "error: " << pr.error << "\n";
        return 1;
    }
    const MediaInfo& info = pr.info;
    out["media"] = {{"width", info.width},           {"height", info.height},  {"codec", info.videoCodec},
                    {"pixelFormat", info.pixelFormat}, {"fps", info.frameRate.toDouble()},
                    {"seconds", ticksToSeconds(info.duration)}, {"bitrate", info.videoBitrate},
                    {"audio", info.hasAudio}};
    if (info.hasVideo && !o.saveScenarios.empty()) {
        // Scenario projects for the app's --bench-playback (whole media length, start at 0).
        for (auto& sc : mediaScenarios(input, info, int(info.frameRate.ticksToFrame(info.duration) / 4))) {
            const fs::path f = pathFromUtf8(o.saveScenarios) / pathFromUtf8(pathToUtf8(pathFromUtf8(input).stem()) + "_" +
                                                                              (sc.name == "color+blur" ? std::string("colorblur") : sc.name) + ".vela");
            auto io = saveProject(sc.proj, f);
            std::cerr << (io ? "wrote " : "error: ") << pathToUtf8(f) << "\n";
        }
        if (info.hasAudio && info.duration > 20 * kTicksPerSecond) {
            const fs::path f = pathFromUtf8(o.saveScenarios) / pathFromUtf8(pathToUtf8(pathFromUtf8(input).stem()) + "_retimed.vela");
            auto io = saveProject(retimedScenario(input, info), f);
            std::cerr << (io ? "wrote " : "error: ") << pathToUtf8(f) << "\n";
        }
    }
    if (info.hasVideo) {
        addSizes({info.width, info.height, info.frameRate});
        if (o.wants("decode")) {
            json d = json::array();
            for (bool hw : {false, true}) {
                std::cerr << "decode " << (hw ? "hardware" : "software") << " ...\n";
                d.push_back(benchDecode(input, hw, 0, 0, o));
                d.push_back(benchDecode(input, hw, kPreviewW, kPreviewH, o));
            }
            out["decode"] = d;
            out["conversionThreadsBitExact"] = {verifyConversionThreads(input, false), verifyConversionThreads(input, true)};
        }
        if (o.wants("seek")) {
            json s = json::array();
            for (bool hw : {false, true}) {
                std::cerr << "seek " << (hw ? "hardware" : "software") << " ...\n";
                s.push_back(benchSeek(input, hw, o));
            }
            out["seek"] = s;
        }
        if (o.wants("render")) {
            json r;
            for (auto& sc : mediaScenarios(input, info, 3 + o.frames * o.runs)) {
                json per = json::array();
                for (auto [w, h] : sizes) {
                    std::cerr << "render " << sc.name << " " << w << "x" << h << " ...\n";
                    per.push_back(benchRender(sc.proj, sc.proj.sequences.front(), sc.start, w, h, o));
                }
                r[sc.name] = per;
            }
            out["render"] = r;
        }
        if (o.wants("checksum")) {
            json c;
            for (auto& sc : mediaScenarios(input, info, 30))
                for (auto [w, h] : sizes)
                    c[sc.name + " " + std::to_string(w) + "x" + std::to_string(h)] =
                        renderChecksum(sc.proj, sc.proj.sequences.front(), sc.start, w, h, 30);
            out["checksums"] = c;
        }
    }
    if (info.hasAudio && o.wants("audio")) {
        std::cerr << "audio ...\n";
        MediaProject m = makeProject(input, info);
        Timeline tl(m.seq(), m.proj.nextId);
        Clip c = tl.makeMediaClip(m.asset, 0, info.duration);
        tl.append(c);
        json au{{"plain", benchAudio(m.proj, m.seq(), info.duration, o)}};
        // The same clip with EQ, compressor and noise reduction (the heaviest effect).
        m.seq().primary.front().audioEffects = {makeAudioEffect("eq"), makeAudioEffect("compressor"),
                                               makeAudioEffect("noise-reduction")};
        au["eq+compressor+noiseReduction"] = benchAudio(m.proj, m.seq(), info.duration, o);
        // Retimed audio: Preserve Pitch (WSOLA time stretching) vs resampling.
        m.seq().primary.front().audioEffects.clear();
        auto retimed = [&](Rational speed, bool preserve, int tracks) {
            MediaProject r = makeProject(input, info);
            Timeline t(r.seq(), r.proj.nextId);
            Clip base = t.makeMediaClip(r.asset, 0, info.duration);
            base.preservePitch = preserve;
            t.append(base);
            t.setSpeed(r.seq().primary.front().id, speed);
            for (int k = 1; k < tracks; ++k) {  // connected audio clips below, same retime
                Clip c = t.makeMediaClip(r.asset, 0, info.duration);
                c.preservePitch = preserve;
                const ObjectId id = c.id;
                t.connect(c, 0, -k);
                t.setSpeed(id, speed);
            }
            return benchAudio(r.proj, r.seq(), sequenceDuration(r.seq()), o);
        };
        au["retime200%+preservePitch"] = retimed({2, 1}, true, 1);
        au["retime200%+resampled"] = retimed({2, 1}, false, 1);
        au["retime50%+preservePitch"] = retimed({1, 2}, true, 1);
        au["retime150%+preservePitch x4 tracks"] = retimed({3, 2}, true, 4);
        json tp;
        for (double rate : {2.0, 4.0, 8.0, 32.0, -1.0, -4.0}) {
            std::cerr << "transport " << rate << "x ...\n";
            tp[std::to_string(rate).substr(0, std::to_string(rate).find('.') + 2) + "x"] = benchTransport(m.proj, m.seq(), rate, o);
        }
        au["transport"] = tp;
        out["audio"] = au;
    }
    if (info.hasVideo && o.wants("export")) {
        std::cerr << "export ...\n";
        MediaProject m = makeProject(input, info);
        Timeline tl(m.seq(), m.proj.nextId);
        tl.append(tl.makeMediaClip(m.asset, 0, info.duration));
        out["export"] = exportAll(m.proj, m.seq(), o);
    }
    out["process"] = processJson();
    writeJson(out, o.json);
    return 0;
}

// ---- bench-timeline -----------------------------------------------------------------

namespace {

struct TimelineFixture {
    Project proj;
    Asset asset;
    Sequence& seq() { return proj.sequences.front(); }
};

// N primary clips of 2 s each (different source ranges of one 60 s asset); every tenth
// clip carries a 1 s connected clip on lane 1.
TimelineFixture makeTimeline(int clips, const std::string& media) {
    TimelineFixture f;
    Sequence seq;
    seq.id = f.proj.allocateId();
    seq.name = "Bench 1000";
    f.asset.id = f.proj.allocateId();
    f.asset.name = "bench media";
    f.asset.path = media.empty() ? "bench-media.mp4" : media;
    if (!media.empty()) {
        if (auto pr = probeMedia(media); pr.ok) f.asset.info = pr.info;
    }
    if (f.asset.info.duration <= 0) {
        f.asset.info.hasVideo = f.asset.info.hasAudio = true;
        f.asset.info.width = 1920;
        f.asset.info.height = 1080;
        f.asset.info.frameRate = {30, 1};
        f.asset.info.duration = 60 * kTicksPerSecond;
        f.asset.online = false;
    }
    f.proj.assets[f.asset.id] = f.asset;
    f.proj.sequences.push_back(seq);
    Timeline tl(f.seq(), f.proj.nextId);
    const Ticks clipLen = 2 * kTicksPerSecond;
    const Ticks room = std::max<Ticks>(1, f.asset.info.duration - clipLen);
    for (int i = 0; i < clips; ++i) {
        const Ticks in = f.asset.info.frameRate.floorToFrame((Ticks(i) * 3 * kTicksPerSecond) % room);
        tl.append(tl.makeMediaClip(f.asset, in, clipLen));
    }
    Ticks pos = 0;
    for (int i = 0; i < clips; ++i, pos += clipLen)
        if (i % 10 == 0) tl.connect(tl.makeMediaClip(f.asset, kTicksPerSecond, kTicksPerSecond), pos + kTicksPerSecond / 2, 1);
    return f;
}

}  // namespace

int cmdBenchTimeline(const std::vector<std::string>& a) {
    int clips = 1000, runs = 15;
    std::string save, media, jsonPath;
    for (size_t i = 0; i < a.size(); ++i) {
        auto next = [&]() -> std::string { return i + 1 < a.size() ? a[++i] : ""; };
        if (a[i] == "--clips") clips = std::max(2, std::stoi(next()));
        else if (a[i] == "--runs") runs = std::max(1, std::stoi(next()));
        else if (a[i] == "--save") save = next();
        else if (a[i] == "--media") media = next();
        else if (a[i] == "--json") jsonPath = next();
        else {
            std::cerr << "bench-timeline: unknown option " << a[i] << "\n";
            return 2;
        }
    }
    TimelineFixture base = makeTimeline(clips, media);
    const Asset asset = base.asset;
    const FrameRate rate = base.seq().format.frameRate;
    const Ticks mid = rate.floorToFrame(sequenceDuration(base.seq()) / 2);
    const ObjectId midId = base.seq().primary[base.seq().primary.size() / 2].id;
    const LimitsFn limits = [asset](const Clip& c) {
        return c.kind == ClipKind::Media ? MediaLimits{0, asset.info.duration} : MediaLimits{};
    };

    json results = json::object();
    // `op` runs on a fresh copy of the base project; only the operation is timed. The
    // "document" variant adds what Document::edit does around it: copy of the sequence
    // before, Timeline::finish, the equality test, the undo push and the snapshot copy of
    // the whole project (UI repaint is measured by the app's --bench-edits).
    auto measure = [&](const char* name, const std::function<EditResult(Timeline&)>& op) {
        std::vector<double> core, doc;
        for (int r = 0; r < runs; ++r) {
            {
                TimelineFixture f = base;
                Timeline tl(f.seq(), f.proj.nextId, limits);
                Stopwatch sw;
                EditResult res = op(tl);
                core.push_back(sw.ms());
                if (!res) {
                    results[name] = {{"error", res.error}};
                    return;
                }
            }
            {
                TimelineFixture f = base;
                EditHistory history;
                Stopwatch sw;
                Sequence before = f.seq();
                Timeline tl(f.seq(), f.proj.nextId, limits);
                EditResult res = op(tl);
                if (res) tl.finish();
                if (!(before == f.seq())) history.push(before, name);
                auto placed = layoutSequence(f.seq());  // Document: selection still valid?
                Project snapshot = f.proj;              // Document::touch: snapshot for playback
                doc.push_back(sw.ms());
                (void)placed;
                (void)snapshot;
            }
        }
        results[name] = {{"coreMs", summaryJson(bench::summarize(core))},
                         {"documentMs", summaryJson(bench::summarize(doc))}};
    };
    measure("insert", [&](Timeline& tl) { return tl.insert(tl.makeMediaClip(asset, 0, kTicksPerSecond), mid + kTicksPerSecond / 2); });
    measure("append", [&](Timeline& tl) { return tl.append(tl.makeMediaClip(asset, 0, kTicksPerSecond)); });
    measure("blade", [&](Timeline& tl) { return tl.blade(mid + kTicksPerSecond / 2 + rate.frameDuration() * 3); });
    measure("rippleTrimEnd", [&](Timeline& tl) { return tl.rippleTrimEnd(midId, -rate.frameToTicks(10)); });
    measure("rippleTrimStart", [&](Timeline& tl) { return tl.rippleTrimStart(midId, rate.frameToTicks(5)); });
    measure("rippleDelete", [&](Timeline& tl) { return tl.remove({midId}); });
    measure("movePrimary", [&](Timeline& tl) { return tl.movePrimary(midId, rate.frameToTicks(0)); });

    auto timeIt = [&](const char* name, const std::function<void()>& fn) {
        std::vector<double> ms;
        for (int r = 0; r < runs; ++r) {
            Stopwatch sw;
            fn();
            ms.push_back(sw.ms());
        }
        results[name] = {{"ms", summaryJson(bench::summarize(ms))}};
    };
    timeIt("layout", [&] { auto l = layoutSequence(base.seq()); (void)l; });
    timeIt("sequenceDuration", [&] { volatile Ticks d = sequenceDuration(base.seq()); (void)d; });
    timeIt("copySequence", [&] { Sequence s = base.seq(); (void)s; });
    timeIt("copyProject", [&] { Project p = base.proj; (void)p; });
    {
        std::vector<double> ms;
        for (int r = 0; r < runs; ++r) {
            TimelineFixture f = base;
            EditHistory history;
            history.push(f.seq(), "blade");
            Timeline tl(f.seq(), f.proj.nextId, limits);
            tl.blade(mid + kTicksPerSecond / 2);
            Stopwatch sw;
            history.undo(f.seq());
            ms.push_back(sw.ms());
        }
        results["undo"] = {{"ms", summaryJson(bench::summarize(ms))}};
    }
    const std::string tmp = tempPath("vela-bench-timeline.vela");
    timeIt("saveProject", [&] { saveProject(base.proj, pathFromUtf8(tmp)); });
    timeIt("loadProject", [&] { Project p; loadProject(pathFromUtf8(tmp), p); });
    std::error_code ec;
    fs::remove(pathFromUtf8(tmp), ec);

    size_t total = layoutSequence(base.seq()).size();
    json out{{"tool", "vela-cli bench-timeline"}, {"primaryClips", clips}, {"totalClips", total}, {"runs", runs},
             {"results", results}, {"machine", machineJson()}};
    if (!save.empty()) {
        auto io = saveProject(base.proj, pathFromUtf8(save));
        out["saved"] = io ? save : io.error;
    }
    writeJson(out, jsonPath);
    return 0;
}

// ---- soak --------------------------------------------------------------------------------

int cmdSoak(const std::vector<std::string>& a) {
    double minutes = 10, sampleSeconds = 10;
    bool doExport = true;
    std::string jsonPath;
    const std::string input = a.at(0);
    for (size_t i = 1; i < a.size(); ++i) {
        auto next = [&]() -> std::string { return i + 1 < a.size() ? a[++i] : ""; };
        if (a[i] == "--minutes") minutes = std::stod(next());
        else if (a[i] == "--sample") sampleSeconds = std::max(1.0, std::stod(next()));
        else if (a[i] == "--no-export") doExport = false;
        else if (a[i] == "--json") jsonPath = next();
        else {
            std::cerr << "soak: unknown option " << a[i] << "\n";
            return 2;
        }
    }
    Project proj;
    auto io = loadProject(pathFromUtf8(input), proj);
    if (!io || proj.sequences.empty()) {
        std::cerr << "error: " << (io ? "project has no sequence" : io.error) << "\n";
        return 1;
    }
    const Sequence& seq = proj.sequences.front();
    const FrameRate rate = seq.format.frameRate;
    const Ticks dur = sequenceDuration(seq);
    const int64_t lastFrame = std::max<int64_t>(0, rate.ticksToFrame(std::max<Ticks>(0, dur - 1)));
    const auto [pw, ph] = previewFit(seq.format);
    std::mt19937_64 rng(7);
    auto randomFrame = [&](int64_t room) { return int64_t(rng() % uint64_t(std::max<int64_t>(1, lastFrame - room))); };

    auto renderer = std::make_unique<FrameRenderer>();
    AudioMixer mixer(seq.audioSampleRate, seq.audioChannels);
    std::vector<float> abuf;
    json samples = json::array();
    std::vector<double> sx, sy;
    Stopwatch total;
    double nextSample = 0;
    int64_t iterations = 0, framesRendered = 0, exports = 0, exportFailures = 0;
    auto sample = [&] {
        auto p = bench::processStats();
        const double t = total.seconds();
        samples.push_back({{"t", t}, {"rssMB", mb(p.rssBytes)}, {"privateMB", mb(p.privateBytes)}, {"iterations", iterations}});
        sx.push_back(t / 60.0);
        sy.push_back(mb(p.privateBytes > 0 ? p.privateBytes : p.rssBytes));
        std::cerr << "t=" << int(t) << "s rss=" << int(mb(p.rssBytes)) << "MB private=" << int(mb(p.privateBytes))
                  << "MB iterations=" << iterations << "\n";
    };
    while (total.seconds() < minutes * 60.0) {
        if (total.seconds() >= nextSample) {
            sample();
            nextSample += sampleSeconds;
        }
        // Playback-like: 60 sequential preview frames from a random point, then its audio.
        int64_t f = randomFrame(60);
        for (int i = 0; i < 60; ++i, ++framesRendered) renderer->render(proj, seq, rate.frameToTicks(f + i), pw, ph);
        const int64_t s0 = ticksToSamples(rate.frameToTicks(f), seq.audioSampleRate);
        abuf.resize(size_t(1024) * size_t(seq.audioChannels));
        for (int i = 0; i < 94; ++i) mixer.mix(proj, seq, s0 + i * 1024, 1024, abuf.data());  // ~2 s
        // Scrubbing: random full-size frames.
        for (int i = 0; i < 10; ++i, ++framesRendered)
            renderer->render(proj, seq, rate.frameToTicks(randomFrame(0)), seq.format.width, seq.format.height);
        // Export a 2 s range every fifth iteration.
        if (doExport && iterations % 5 == 0) {
            ExportSettings es;
            es.path = tempPath("vela-soak.mp4");
            const int64_t ef = randomFrame(60);
            es.range = {rate.frameToTicks(ef), rate.frameToTicks(60)};
            auto r = exportSequence(proj, seq, es);
            ++exports;
            if (!r.ok) ++exportFailures;
            std::error_code ec;
            fs::remove(pathFromUtf8(es.path), ec);
        }
        // Recreate the renderer now and then (closing a project / new playback session).
        if (iterations % 10 == 9) renderer = std::make_unique<FrameRenderer>();
        ++iterations;
    }
    sample();
    // Growth: slope over the samples after the first 20 % (allocator and caches warm up).
    const size_t skip = sx.size() / 5;
    std::vector<double> x2(sx.begin() + std::ptrdiff_t(skip), sx.end()), y2(sy.begin() + std::ptrdiff_t(skip), sy.end());
    const double slope = bench::linearSlope(x2, y2);
    const double firstHalfMax = y2.empty() ? 0 : *std::max_element(y2.begin(), y2.begin() + std::ptrdiff_t(y2.size() / 2 + 1));
    const double last = y2.empty() ? 0 : y2.back();
    json out{{"tool", "vela-cli soak"},
             {"project", input},
             {"minutes", minutes},
             {"iterations", iterations},
             {"framesRendered", framesRendered},
             {"exports", exports},
             {"exportFailures", exportFailures},
             {"memoryMetric", "private bytes (Windows) / RSS"},
             {"slopeMBPerMinuteAfterWarmup", slope},
             {"firstHalfMaxMB", firstHalfMax},
             {"lastMB", last},
             {"samples", samples},
             {"machine", machineJson()}};
    writeJson(out, jsonPath);
    return 0;
}

}  // namespace vela::cli
