// SubRip (.srt) subtitles: parse/write, and conversion to/from caption title clips.
#pragma once

#include "vela/core/Model.h"
#include "vela/core/Timeline.h"

#include <string>
#include <vector>

namespace vela {

struct Cue {
    Ticks start = 0;
    Ticks end = 0;
    std::string text;  // may contain '\n'
    bool operator==(const Cue&) const = default;
};

// Lenient parser: accepts CRLF/LF, a UTF-8 BOM, missing index lines, "," or "." as
// the millisecond separator. Returns false (with a message) only for unusable input.
bool parseSrt(const std::string& text, std::vector<Cue>& out, std::string* error = nullptr);
std::string writeSrt(const std::vector<Cue>& cues);
bool readSrtFile(const std::string& utf8Path, std::vector<Cue>& out, std::string* error = nullptr);
bool writeSrtFile(const std::string& utf8Path, const std::vector<Cue>& cues, std::string* error = nullptr);

// Caption clips are title clips on one connected lane, named with this prefix so they
// can be found again (export to SRT, re-styling, removal). Captions with a language tag
// (e.g. translated captions) are named "Caption [en]: ..." so several languages can live
// on the timeline and be exported to one SRT file each.
inline constexpr const char* kCaptionPrefix = "Caption: ";
TitleSettings defaultCaptionStyle();
// Connects one caption title per cue (frame-snapped) on `lane`. Returns ids created.
// `language` (a code such as "en"; empty = untagged) goes into the clip names.
EditResult addCaptions(Timeline& tl, const std::vector<Cue>& cues, int lane, const TitleSettings& style,
                       std::vector<ObjectId>* created = nullptr, const std::string& language = {});
// True for a caption clip; `language` receives its tag ("" = untagged).
bool isCaptionClip(const Clip& c, std::string* language = nullptr);
// Collects caption clips (by name prefix) in timeline order: all of them (language null),
// or only those with that tag ("" = untagged).
std::vector<Cue> captionsFromSequence(const Sequence& seq, const std::string* language = nullptr);
// Distinct caption tags in the sequence, in timeline order ("" = untagged captions).
std::vector<std::string> captionLanguages(const Sequence& seq);

}  // namespace vela
