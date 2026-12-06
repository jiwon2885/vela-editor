#include "vela/ai/Transcribe.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace vela::ai {

namespace {

// Punctuation that may surround a word (ASCII plus a few common Unicode marks, UTF-8).
const std::vector<std::string>& punctuation() {
    static const std::vector<std::string> p = {",", ".", "!", "?", ";", ":", "\"", "'", "(", ")", "-",
                                               "\xE2\x80\xA6" /* … */, "\xE3\x80\x81" /* 、 */, "\xE3\x80\x82" /* 。 */,
                                               "\xEF\xBC\x8C" /* ， */};
    return p;
}

bool stripOne(std::string& s, bool front) {
    for (const auto& p : punctuation()) {
        if (s.size() < p.size()) continue;
        if (front ? s.compare(0, p.size(), p) == 0 : s.compare(s.size() - p.size(), p.size(), p) == 0) {
            s = front ? s.substr(p.size()) : s.substr(0, s.size() - p.size());
            return true;
        }
    }
    return false;
}

std::string normalise(const std::string& w) {
    std::string s = w;
    for (bool front : {true, false}) {
        for (bool changed = true; changed && !s.empty();) {
            changed = true;
            if (front && s.front() == ' ') s.erase(0, 1);
            else if (!front && s.back() == ' ') s.pop_back();
            else changed = stripOne(s, front);
        }
    }
    for (auto& c : s)
        if (static_cast<unsigned char>(c) < 0x80) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// The word is followed by a pause mark: comma, ellipsis or dash.
bool setOffAfter(const std::string& w) {
    for (const char* m : {",", "...", "\xE2\x80\xA6", "-", "\xEF\xBC\x8C", "\xE3\x80\x81"}) {
        const std::string mm(m);
        if (w.size() >= mm.size() && w.compare(w.size() - mm.size(), mm.size(), mm) == 0) return true;
    }
    return false;
}


}  // namespace

std::vector<FillerHit> findFillers(const Transcript& t, const std::string& language) {
    static const std::set<std::string> enAlways = {"um", "umm", "uhm", "uh", "uhh", "er", "erm", "ah", "hmm", "mm"};
    static const std::set<std::string> koAlways = {"\xEC\x9D\x8C" /* 음 */, "\xEC\x9C\xBC\xEC\x9D\x8C" /* 으음 */,
                                                   "\xEC\x96\xB4" /* 어 */, "\xEC\x96\xB4\xEC\x96\xB4" /* 어어 */};
    static const std::set<std::string> koSetOff = {"\xEA\xB7\xB8" /* 그 */, "\xEC\xA0\x80\xEA\xB8\xB0" /* 저기 */,
                                                   "\xEB\xAD\x90" /* 뭐 */, "\xEC\x95\x84" /* 아 */};
    const bool en = language != "ko";
    const bool ko = language != "en";
    std::vector<FillerHit> hits;
    for (const auto& seg : t.segments) {
        const auto& ws = seg.words;
        for (size_t i = 0; i < ws.size(); ++i) {
            const std::string n = normalise(ws[i].text);
            if (n.empty()) continue;
            const bool afterComma = i == 0 || setOffAfter(ws[i - 1].text);
            const std::string next = i + 1 < ws.size() ? normalise(ws[i + 1].text) : std::string();
            FillerHit h;
            h.range = {ws[i].start, std::max<Ticks>(0, ws[i].end - ws[i].start)};
            h.text = ws[i].text;
            if (en && enAlways.count(n)) {
                h.reason = "hesitation sound";
            } else if (en && n == "like" && afterComma && setOffAfter(ws[i].text)) {
                h.reason = "\"like\" set off by commas";
            } else if (en && n == "you" && next == "know" && afterComma && setOffAfter(ws[i + 1].text)) {
                h.range = {ws[i].start, std::max<Ticks>(0, ws[i + 1].end - ws[i].start)};
                h.text = ws[i].text + " " + ws[i + 1].text;
                h.reason = "\"you know\" set off by commas";
                hits.push_back(h);
                ++i;
                continue;
            } else if (ko && koAlways.count(n)) {
                h.reason = "hesitation sound";
            } else if (ko && koSetOff.count(n) && setOffAfter(ws[i].text)) {
                h.reason = "standalone word followed by a pause mark";
            } else if (ko && koSetOff.count(n) && next == n) {
                h.reason = "repeated standalone word";
            } else {
                continue;
            }
            hits.push_back(h);
        }
    }
    return hits;
}

std::vector<TimeRange> fillerRanges(const Transcript& t, const std::vector<FillerHit>& hits, const FrameRate& rate,
                                    double padding) {
    std::vector<TimeRange> words;
    for (const auto& seg : t.segments)
        for (const auto& w : seg.words) words.push_back({w.start, w.end - w.start});
    std::sort(words.begin(), words.end());
    const Ticks pad = secondsToTicks(std::max(0.0, padding));
    std::vector<TimeRange> out;
    for (const auto& h : hits) {
        Ticks lo = INT64_MIN / 4, hi = INT64_MAX / 4;  // neighbouring words bound the padding
        for (const auto& w : words) {
            if (w.end() <= h.range.start && !(w == h.range)) lo = std::max(lo, w.end());
            if (w.start >= h.range.end() && !(w == h.range)) hi = std::min(hi, w.start);
        }
        Ticks s = std::max(h.range.start - pad, std::min(lo, h.range.start));
        Ticks e = std::min(h.range.end() + pad, std::max(hi, h.range.end()));
        s = std::max<Ticks>(0, rate.roundToFrame(s));
        e = rate.roundToFrame(e);
        if (e <= s) e = s + rate.frameDuration();
        out.push_back({s, e - s});
    }
    std::sort(out.begin(), out.end());
    std::vector<TimeRange> merged;
    for (const auto& r : out) {
        if (!merged.empty() && r.start <= merged.back().end())
            merged.back().duration = std::max(merged.back().end(), r.end()) - merged.back().start;
        else
            merged.push_back(r);
    }
    return merged;
}

}  // namespace vela::ai
