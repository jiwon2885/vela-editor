#include "vela/ai/Commands.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <vector>

namespace vela::ai {

namespace {

struct Number {
    double value = 0;
    std::string unit;  // lower-case text right after the number (may be empty)
};

std::string lower(const std::string& s) {
    std::string r = s;
    for (auto& c : r)
        if (static_cast<unsigned char>(c) < 0x80) c = char(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

bool has(const std::string& s, std::initializer_list<const char*> keys) {
    for (const char* k : keys)
        if (s.find(k) != std::string::npos) return true;
    return false;
}

bool startsWith(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

bool isDigit(char c) { return c >= '0' && c <= '9'; }

// Numbers in reading order with the unit word that follows them ("30초", "-16 lufs",
// "150%", "1.5배속", "500ms"). A minus directly before the number (ASCII or U+2212) counts.
std::vector<Number> numbers(const std::string& s) {
    std::vector<Number> out;
    size_t i = 0;
    while (i < s.size()) {
        if (!isDigit(s[i])) {
            ++i;
            continue;
        }
        size_t b = i;
        while (i < s.size() && (isDigit(s[i]) || (s[i] == '.' && i + 1 < s.size() && isDigit(s[i + 1])))) ++i;
        Number n;
        n.value = std::atof(s.substr(b, i - b).c_str());
        if (b >= 1 && s[b - 1] == '-') n.value = -n.value;
        else if (b >= 3 && s.compare(b - 3, 3, "\xE2\x88\x92") == 0) n.value = -n.value;
        size_t u = i;
        while (u < s.size() && s[u] == ' ') ++u;
        size_t e = u;
        while (e < s.size() && s[e] != ' ' && !isDigit(s[e]) &&
               (static_cast<unsigned char>(s[e]) >= 0x80 || std::isalpha(static_cast<unsigned char>(s[e])) || s[e] == '%'))
            ++e;
        n.unit = s.substr(u, e - u);
        out.push_back(n);
    }
    return out;
}

bool unitIsSeconds(const std::string& u) {
    return u.empty() || startsWith(u, "\xEC\xB4\x88") /* 초 */ || u == "s" || startsWith(u, "sec");
}
bool unitIsMinutes(const std::string& u) { return startsWith(u, "\xEB\xB6\x84") /* 분 */ || startsWith(u, "min"); }

std::optional<double> seconds(const std::vector<Number>& ns) {
    for (const auto& n : ns) {
        if (unitIsMinutes(n.unit)) return n.value * 60.0;
        if (n.unit == "ms") return n.value / 1000.0;
        if (unitIsSeconds(n.unit)) return n.value;
    }
    return std::nullopt;
}

std::string language(const std::string& s) {
    struct L {
        const char* code;
        std::initializer_list<const char*> keys;
    };
    static const L langs[] = {
        {"ko", {"\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4" /* 한국어 */, "\xED\x95\x9C\xEA\xB8\x80" /* 한글 */, "korean"}},
        {"en", {"\xEC\x98\x81\xEC\x96\xB4" /* 영어 */, "english"}},
        {"ja", {"\xEC\x9D\xBC\xEB\xB3\xB8\xEC\x96\xB4" /* 일본어 */, "japanese"}},
        {"zh", {"\xEC\xA4\x91\xEA\xB5\xAD\xEC\x96\xB4" /* 중국어 */, "chinese"}},
        {"es", {"\xEC\x8A\xA4\xED\x8E\x98\xEC\x9D\xB8\xEC\x96\xB4" /* 스페인어 */, "spanish"}},
        {"fr", {"\xED\x94\x84\xEB\x9E\x91\xEC\x8A\xA4\xEC\x96\xB4" /* 프랑스어 */, "french"}},
        {"de", {"\xEB\x8F\x85\xEC\x9D\xBC\xEC\x96\xB4" /* 독일어 */, "german"}},
    };
    for (const auto& l : langs)
        for (const char* k : l.keys)
            if (s.find(k) != std::string::npos) return l.code;
    return "auto";
}

std::string fmt(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%g", v);
    return b;
}

}  // namespace

Command parseCommand(const std::string& text) {
    const std::string s = lower(text);
    const auto ns = numbers(s);
    Command c;

    // Order matters: more specific phrases first.
    if (has(s, {"\xED\x95\x84\xEB\x9F\xAC" /* 필러 */, "filler", "\xEA\xB5\xB0\xEB\xA7\x90" /* 군말 */,
                "\xEC\xB6\x94\xEC\x9E\x84\xEC\x83\x88" /* 추임새 */, "um and uh"})) {
        c.kind = CommandKind::RemoveFillers;
        c.language = language(s);
        return c;
    }
    if (has(s, {"\xEC\x9E\x90\xEB\xA7\x89" /* 자막 */, "caption", "subtitle", "transcri",
                "\xEB\xB0\x9B\xEC\x95\x84\xEC\x93\xB0" /* 받아쓰 */})) {
        c.kind = CommandKind::AddCaptions;
        c.language = language(s);
        return c;
    }
    if (has(s, {"\xEB\xAC\xB4\xEC\x9D\x8C" /* 무음 */, "\xEC\xB9\xA8\xEB\xAC\xB5" /* 침묵 */, "silence", "silent"})) {
        c.kind = CommandKind::RemoveSilence;
        for (const auto& n : ns)
            if (startsWith(n.unit, "db") || n.value < 0) {
                c.value = n.value > 0 ? -n.value : n.value;
                break;
            }
        return c;
    }
    if (has(s, {"\xEC\x9E\xA5\xEB\xA9\xB4" /* 장면 */, "\xEC\x94\xAC" /* 씬 */, "scene", "shot detection",
                "\xEC\x83\xB7 \xEB\xB6\x84\xED\x95\xA0" /* 샷 분할 */})) {
        c.kind = CommandKind::SplitScenes;
        return c;
    }
    if (has(s, {"\xEC\x9D\x8C\xEB\x9F\x89" /* 음량 */, "\xEB\xB3\xBC\xEB\xA5\xA8" /* 볼륨 */,
                "\xEB\x9D\xBC\xEC\x9A\xB0\xEB\x93\x9C\xEB\x8B\x88\xEC\x8A\xA4" /* 라우드니스 */, "loudness", "lufs",
                "normalize", "normalise"})) {
        const bool measure = has(s, {"\xEC\xB8\xA1\xEC\xA0\x95" /* 측정 */, "measure", "analy", "check",
                                     "\xEC\x96\xBC\xEB\xA7\x88" /* 얼마 */, "\xED\x99\x95\xEC\x9D\xB8" /* 확인 */});
        for (const auto& n : ns)
            if (n.unit.empty() || startsWith(n.unit, "lu") || startsWith(n.unit, "db")) {
                c.value = n.value > 0 ? -n.value : n.value;  // loudness targets are negative
                break;
            }
        if (measure && !c.value) {
            c.kind = CommandKind::MeasureLoudness;
            return c;
        }
        c.kind = CommandKind::NormalizeLoudness;
        if (!c.value) c.value = -14.0;
        if (*c.value < -40 || *c.value > -5) {
            c.kind = CommandKind::None;
            c.message = "Loudness targets must be between -40 and -5 LUFS (for example -14, -16 or -23).";
        }
        return c;
    }
    if (has(s, {"\xEC\x87\xBC\xEC\xB8\xA0" /* 쇼츠 */, "\xEC\x88\x8F\xEC\xB8\xA0" /* 숏츠 */,
                "\xEC\x88\x8F\xED\x8F\xBC" /* 숏폼 */, "\xED\x95\x98\xEC\x9D\xB4\xEB\x9D\xBC\xEC\x9D\xB4\xED\x8A\xB8" /* 하이라이트 */,
                "\xEB\xA6\xB4\xEC\x8A\xA4" /* 릴스 */, "short", "highlight", "reel"})) {
        c.kind = CommandKind::CreateShort;
        c.value = seconds(ns).value_or(30.0);
        if (*c.value < 5 || *c.value > 180) {
            c.kind = CommandKind::None;
            c.message = "A short can be 5 to 180 seconds long.";
        }
        return c;
    }
    if (has(s, {"\xED\x8E\x98\xEC\x9D\xB4\xEB\x93\x9C" /* 페이드 */, "fade"})) {
        const bool out = has(s, {"out", "\xEC\x95\x84\xEC\x9B\x83" /* 아웃 */});
        c.kind = out ? CommandKind::FadeOut : CommandKind::FadeIn;
        c.value = seconds(ns).value_or(1.0);
        if (*c.value <= 0 || *c.value > 60) {
            c.kind = CommandKind::None;
            c.message = "Fade durations must be between 0 and 60 seconds.";
        }
        return c;
    }
    if (has(s, {"\xEB\xB0\xB0\xEC\x86\x8D" /* 배속 */, "\xEC\x86\x8D\xEB\x8F\x84" /* 속도 */, "speed",
                "\xEB\xB9\xA0\xEB\xA5\xB4\xEA\xB2\x8C" /* 빠르게 */, "\xEB\x8A\x90\xEB\xA6\xAC\xEA\xB2\x8C" /* 느리게 */,
                "slow motion", "slower", "faster"}) ||
        (!ns.empty() && (startsWith(ns.front().unit, "\xEB\xB0\xB0") /* 배 */ || ns.front().unit == "x"))) {
        c.kind = CommandKind::SetSpeed;
        for (const auto& n : ns) {
            if (n.unit == "%" || startsWith(n.unit, "percent") || startsWith(n.unit, "\xED\x8D\xBC") /* 퍼 */) {
                c.value = n.value / 100.0;
                break;
            }
            if (startsWith(n.unit, "\xEB\xB0\xB0") || n.unit == "x" || n.unit.empty()) {
                c.value = n.value > 10 ? n.value / 100.0 : n.value;  // "speed 150" means 150 %
                break;
            }
        }
        if (!c.value) {
            if (has(s, {"\xEB\x8A\x90\xEB\xA6\xAC" /* 느리 */, "slow"})) c.value = 0.5;
            else if (has(s, {"\xEB\xB9\xA0\xEB\xA5\xB4" /* 빠르 */, "fast"})) c.value = 2.0;
        }
        if (!c.value || *c.value <= 0 || *c.value > 20) {
            c.kind = CommandKind::None;
            c.message = "Give a speed such as \"1.5x\", \"150%\" or \"2\xEB\xB0\xB0\xEC\x86\x8D\".";
        }
        return c;
    }
    c.message = "Not understood. " + commandHelp();
    return c;
}

std::string describeCommand(const Command& c) {
    switch (c.kind) {
        case CommandKind::RemoveSilence:
            return "Remove silence" + (c.value ? " (threshold " + fmt(*c.value) + " dBFS)" : std::string());
        case CommandKind::AddCaptions:
            return "Add captions (language: " + c.language + ")";
        case CommandKind::SplitScenes: return "Split the selected clip at scene changes";
        case CommandKind::MeasureLoudness: return "Measure loudness";
        case CommandKind::NormalizeLoudness: return "Normalize loudness to " + fmt(c.value.value_or(-14)) + " LUFS";
        case CommandKind::CreateShort: return "Create a " + fmt(c.value.value_or(30)) + " second vertical short";
        case CommandKind::RemoveFillers: return "Remove filler words (language: " + c.language + ")";
        case CommandKind::SetSpeed: return "Set speed to " + fmt(c.value.value_or(1) * 100) + "%";
        case CommandKind::FadeIn: return "Fade in over " + fmt(c.value.value_or(1)) + " s";
        case CommandKind::FadeOut: return "Fade out over " + fmt(c.value.value_or(1)) + " s";
        case CommandKind::None: break;
    }
    return "Not understood";
}

std::string commandHelp() {
    return "Try: \"remove silence\" / \"\xEB\xAC\xB4\xEC\x9D\x8C \xEC\xA0\x9C\xEA\xB1\xB0\", "
           "\"add captions (korean)\" / \"\xEC\x9E\x90\xEB\xA7\x89 \xEB\xA7\x8C\xEB\x93\xA4\xEC\x96\xB4\xEC\xA4\x98\", "
           "\"split scenes\" / \"\xEC\x9E\xA5\xEB\xA9\xB4 \xEB\x82\x98\xEB\x88\x84\xEA\xB8\xB0\", "
           "\"normalize loudness to -16\" / \"\xEC\x9D\x8C\xEB\x9F\x89 \xEB\xA7\x9E\xEC\xB6\xB0\xEC\xA4\x98 -16\", "
           "\"make a 30 second short\" / \"\xEC\x87\xBC\xEC\xB8\xA0 30\xEC\xB4\x88\", "
           "\"remove fillers\" / \"\xED\x95\x84\xEB\x9F\xAC \xEC\xA0\x9C\xEA\xB1\xB0\", "
           "\"speed 150%\" / \"1.5\xEB\xB0\xB0\xEC\x86\x8D\", \"fade in 1s\" / \"\xED\x8E\x98\xEC\x9D\xB4\xEB\x93\x9C \xEC\x9D\xB8 1\xEC\xB4\x88\".";
}

}  // namespace vela::ai
