#include "vela/interchange/Srt.h"

#include "vela/core/ProjectIO.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace vela {

namespace {

// "00:01:02,345" -> ticks. Hours may exceed 2 digits.
bool parseStamp(const std::string& s, Ticks& out) {
    long long h = 0, m = 0, sec = 0;
    char sep = 0;
    int used = 0;
    if (std::sscanf(s.c_str(), "%lld:%lld:%lld%c%n", &h, &m, &sec, &sep, &used) != 4) return false;
    if ((sep != ',' && sep != '.') || h < 0 || h > 999999 || m < 0 || m > 59 || sec < 0 || sec > 59) return false;
    // Fraction: scale by digit count ("5" = 500 ms, "05" = 50 ms, "005" = 5 ms).
    std::string frac = s.substr(size_t(used));
    if (frac.empty() || frac.size() > 3 || frac.find_first_not_of("0123456789") != std::string::npos) return false;
    long long ms = std::stoll(frac);
    for (size_t i = frac.size(); i < 3; ++i) ms *= 10;
    out = (((h * 60 + m) * 60 + sec) * 1000 + ms) * (kTicksPerSecond / 1000);
    return true;
}

std::string stamp(Ticks t) {
    if (t < 0) t = 0;
    long long ms = (t + kTicksPerSecond / 2000) / (kTicksPerSecond / 1000);  // round to ms
    char buf[32];
    std::snprintf(buf, sizeof buf, "%02lld:%02lld:%02lld,%03lld", ms / 3600000, (ms / 60000) % 60, (ms / 1000) % 60,
                  ms % 1000);
    return buf;
}

std::string trim(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

}  // namespace

bool parseSrt(const std::string& input, std::vector<Cue>& out, std::string* error) {
    std::string text = input;
    if (text.rfind("\xEF\xBB\xBF", 0) == 0) text = text.substr(3);  // BOM
    std::istringstream in(text);
    std::string line;
    std::vector<Cue> cues;
    Cue cur;
    bool inCue = false;
    int lineNo = 0;
    auto flush = [&] {
        if (inCue) {
            while (!cur.text.empty() && cur.text.back() == '\n') cur.text.pop_back();
            cues.push_back(cur);
        }
        inCue = false;
        cur = {};
    };
    while (std::getline(in, line)) {
        ++lineNo;
        line = trim(line);
        if (line.empty()) {
            flush();
            continue;
        }
        auto arrow = line.find("-->");
        if (arrow != std::string::npos) {
            flush();
            Ticks a = 0, b = 0;
            // End stamp = first token after the arrow (players may append "X1:... Y1:..." coordinates).
            std::string endTok = trim(line.substr(arrow + 3));
            endTok = endTok.substr(0, endTok.find_first_of(" \t"));
            if (!parseStamp(trim(line.substr(0, arrow)), a) || !parseStamp(endTok, b)) {
                if (error) *error = "line " + std::to_string(lineNo) + ": invalid time range";
                return false;
            }
            cur.start = a;
            cur.end = std::max(a, b);
            inCue = true;
            continue;
        }
        if (!inCue) continue;  // index number (or stray text before the first timing line)
        if (!cur.text.empty()) cur.text += '\n';
        cur.text += line;
    }
    flush();
    if (cues.empty() && !trim(text).empty()) {
        if (error) *error = "no subtitles found";
        return false;
    }
    std::stable_sort(cues.begin(), cues.end(), [](const Cue& x, const Cue& y) { return x.start < y.start; });
    out = std::move(cues);
    return true;
}

std::string writeSrt(const std::vector<Cue>& cues) {
    std::string s;
    int n = 1;
    for (const auto& c : cues) {
        s += std::to_string(n++) + "\n" + stamp(c.start) + " --> " + stamp(c.end) + "\n" + c.text + "\n\n";
    }
    return s;
}

bool readSrtFile(const std::string& path, std::vector<Cue>& out, std::string* error) {
    std::ifstream f(pathFromUtf8(path), std::ios::binary);
    if (!f) {
        if (error) *error = "cannot open " + path;
        return false;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    return parseSrt(ss.str(), out, error);
}

bool writeSrtFile(const std::string& path, const std::vector<Cue>& cues, std::string* error) {
    auto r = writeFileAtomic(pathFromUtf8(path), writeSrt(cues));
    if (!r && error) *error = r.error;
    return r.ok;
}

TitleSettings defaultCaptionStyle() {
    TitleSettings t;
    t.size = 0.055;
    t.bold = true;
    t.outline = 0.08;
    t.shadow = true;
    t.y = -0.38;  // lower third
    return t;
}

EditResult addCaptions(Timeline& tl, const std::vector<Cue>& cues, int lane, const TitleSettings& style,
                       std::vector<ObjectId>* created, const std::string& language) {
    const Ticks frame = tl.frameDuration();
    const std::string prefix = language.empty() ? std::string(kCaptionPrefix) : "Caption [" + language + "]: ";
    for (const auto& c : cues) {
        Ticks dur = std::max(frame, c.end - c.start);
        Clip title = tl.makeTitle(c.text, dur);
        title.title = style;
        title.title.text = c.text;
        size_t cut = std::min<size_t>(c.text.size(), 40);
        while (cut > 0 && cut < c.text.size() && (uint8_t(c.text[cut]) & 0xC0) == 0x80) --cut;  // UTF-8 boundary
        title.name = prefix + c.text.substr(0, cut);
        ObjectId id = title.id;
        // Captions share one lane: collision avoidance would scatter them, so connect
        // without moving lanes by placing them sequentially on the requested lane.
        if (auto r = tl.connect(std::move(title), c.start, lane); !r) return r;
        if (created) created->push_back(id);
    }
    return {};
}

bool isCaptionClip(const Clip& c, std::string* language) {
    if (!c.isTitle()) return false;
    const std::string& n = c.name;
    if (n.rfind(kCaptionPrefix, 0) == 0) {
        if (language) language->clear();
        return true;
    }
    // "Caption [xx]: "
    static const std::string open = "Caption [";
    if (n.rfind(open, 0) != 0) return false;
    const size_t close = n.find("]: ", open.size());
    if (close == std::string::npos || close == open.size() || close - open.size() > 16) return false;
    if (language) *language = n.substr(open.size(), close - open.size());
    return true;
}

std::vector<Cue> captionsFromSequence(const Sequence& seq, const std::string* language) {
    std::vector<Cue> cues;
    std::string lang;
    for (const auto& pc : layoutSequence(seq))
        if (isCaptionClip(*pc.clip, &lang) && (!language || lang == *language))
            cues.push_back({pc.range.start, pc.range.end(), pc.clip->title.text});
    std::stable_sort(cues.begin(), cues.end(), [](const Cue& a, const Cue& b) { return a.start < b.start; });
    return cues;
}

std::vector<std::string> captionLanguages(const Sequence& seq) {
    std::vector<std::pair<Ticks, std::string>> found;
    std::string lang;
    for (const auto& pc : layoutSequence(seq))
        if (isCaptionClip(*pc.clip, &lang)) found.emplace_back(pc.range.start, lang);
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::string> out;
    for (const auto& [t, l] : found)
        if (std::find(out.begin(), out.end(), l) == out.end()) out.push_back(l);
    return out;
}

}  // namespace vela
