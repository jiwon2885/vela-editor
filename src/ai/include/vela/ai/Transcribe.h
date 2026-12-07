// Speech recognition with whisper.cpp (MIT), fully on-device.
//
// The model is loaded only for the duration of one job and freed afterwards, so no
// memory is held while idle. Audio is converted to 16 kHz mono (AudioDecoder for files,
// AudioMixer for the timeline) and never leaves the machine.
// Models are not bundled: the catalog below lists the official ggml files; the app
// downloads one only when the user asks (see ModelManager in src/app).
#pragma once

#include "vela/ai/Audio.h"
#include "vela/interchange/Srt.h"

#include <cstdint>
#include <string>
#include <vector>

namespace vela::ai {

// ---- model catalog ------------------------------------------------------------------
struct WhisperModel {
    std::string id;        // "tiny", "base", "small"
    std::string fileName;  // "ggml-tiny.bin"
    std::string url;       // official download (Hugging Face, ggerganov/whisper.cpp)
    int64_t size = 0;      // exact byte size published by the host
    std::string sha256;    // published SHA-256 (Hugging Face LFS object id)
    std::string description;
};
const std::vector<WhisperModel>& whisperModels();
const WhisperModel* findWhisperModel(const std::string& id);

enum class ModelFileState { Missing, Ready, WrongSize };
// Cheap check (existence and exact size); the full SHA-256 is verified at download time.
ModelFileState checkModelFile(const std::string& utf8Path, const WhisperModel& m);

// ---- transcription --------------------------------------------------------------------
struct Word {
    Ticks start = 0;
    Ticks end = 0;
    std::string text;      // as recognised, may carry punctuation, no leading space
    float probability = 0;
};
struct Segment {
    Ticks start = 0;
    Ticks end = 0;
    std::string text;      // trimmed
    std::vector<Word> words;
};
struct Transcript {
    std::string language;        // language of the text: "en" when translated, else the spoken one
    std::string spokenLanguage;  // detected or requested language of the speech ("en", "ko", ...)
    bool translated = false;     // whisper's translate task produced English text
    std::vector<Segment> segments;
};

struct TranscribeOptions {
    std::string modelPath;
    std::string language = "auto";  // whisper language code of the speech, or "auto"
    // Whisper's built-in translate task: the speech (any supported language, detected or
    // given by `language`) is transcribed directly as English text. Timestamps stay those of
    // the speech. Quality depends on the model (tiny/base translate poorly; small is better).
    bool translate = false;
    int threads = 0;                 // 0 = hardware threads (max 8)
    bool useGpu = true;              // Metal on macOS when compiled in; ignored otherwise
    bool wordTimestamps = true;
};

struct TranscribeResult {
    bool ok = false;
    bool cancelled = false;
    std::string error;
    Transcript transcript;
    double seconds = 0;  // wall-clock time spent
};

// Language code of the text a transcription with `opt` produces: "en" when translating,
// otherwise the requested language, or `detected` when the request is "auto".
std::string outputLanguage(const TranscribeOptions& opt, const std::string& detected);

// True when the library was built with whisper.cpp.
bool whisperAvailable();
// Whisper's system info string (SIMD flags and backends), for diagnostics.
std::string whisperSystemInfo();

// `mono16k` are 16 kHz mono samples; `origin` is the time of sample 0, added to every
// timestamp (e.g. the timeline position of the analysed range).
TranscribeResult transcribeSamples(const std::vector<float>& mono16k, Ticks origin, const TranscribeOptions& opt,
                                   const ProgressFn& progress = {});
// A media file (source-local times).
TranscribeResult transcribeFile(const std::string& utf8Path, const TranscribeOptions& opt,
                                const ProgressFn& progress = {});
// The timeline mix over `range` (duration 0 = whole sequence), timestamps in timeline
// time. With `only`, just those clips are heard.
TranscribeResult transcribeSequence(const Project& project, const Sequence& seq, TimeRange range,
                                    const TranscribeOptions& opt, const std::set<ObjectId>* only = nullptr,
                                    const ProgressFn& progress = {});

// Caption cues from a transcript: one cue per segment, long segments split at word
// boundaries (maxChars per cue), frame-aligned and non-overlapping.
std::vector<Cue> transcriptToCues(const Transcript& t, const FrameRate& rate, size_t maxChars = 84);

// ---- filler words ---------------------------------------------------------------------
struct FillerHit {
    TimeRange range;       // word time range (before padding)
    std::string text;      // the words as recognised
    std::string reason;    // human-readable rule that matched
};
// Conservative rules:
//   en: um, umm, uh, uhh, er, erm, ah, hmm, mm (always); "like" and "you know" only when
//       set off by commas (", like," / ", you know,") or at a segment edge with a comma.
//   ko: 음, 으음, 어, 어어, 아 (always as a standalone word); 그, 저기, 뭐 only when set off by
//       punctuation (그..., 뭐,) or repeated (그 그).
// `language` is the transcript language ("en", "ko", other = both rule sets).
std::vector<FillerHit> findFillers(const Transcript& t, const std::string& language);
// Ranges to delete for the given hits: padded by `padding` seconds on each side, clamped
// to the neighbouring words, rounded to the nearest frame, merged.
std::vector<TimeRange> fillerRanges(const Transcript& t, const std::vector<FillerHit>& hits, const FrameRate& rate,
                                    double padding = 0.05);

}  // namespace vela::ai
