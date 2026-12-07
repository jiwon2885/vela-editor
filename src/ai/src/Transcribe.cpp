#include "vela/ai/Transcribe.h"

#include "vela/core/ProjectIO.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <thread>

#ifdef VELA_HAVE_WHISPER
#include <whisper.h>
#endif

namespace vela::ai {

// ---- catalog ----------------------------------------------------------------------------
// Sizes and SHA-256 values are the Git LFS metadata published by Hugging Face for
// https://huggingface.co/ggerganov/whisper.cpp (checked 2026-12-07). Weights: MIT (OpenAI).
const std::vector<WhisperModel>& whisperModels() {
    static const std::vector<WhisperModel> models = {
        {"tiny", "ggml-tiny.bin", "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-tiny.bin", 77691713,
         "be07e048e1e599ad46341c8d2a135645097a538221678b7acdd1b1919c6e1b21",
         "Tiny, multilingual (75 MB). Fastest, lowest accuracy."},
        {"base", "ggml-base.bin", "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-base.bin", 147951465,
         "60ed5bc3dd14eea856493d334349b405782ddcaf0028d4b5df4088345fba2efe",
         "Base, multilingual (142 MB). Good balance."},
        {"small", "ggml-small.bin", "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-small.bin",
         487601967, "1be3a9b2063867b937e64e2ec7483364a79917e157fa98c5d94b5c1fffea987b",
         "Small, multilingual (466 MB). Best accuracy here, slowest."},
    };
    return models;
}

const WhisperModel* findWhisperModel(const std::string& id) {
    for (const auto& m : whisperModels())
        if (m.id == id || m.fileName == id) return &m;
    return nullptr;
}

ModelFileState checkModelFile(const std::string& path, const WhisperModel& m) {
    std::error_code ec;
    const auto p = pathFromUtf8(path);
    if (!std::filesystem::is_regular_file(p, ec)) return ModelFileState::Missing;
    const auto size = std::filesystem::file_size(p, ec);
    if (ec) return ModelFileState::Missing;
    return int64_t(size) == m.size ? ModelFileState::Ready : ModelFileState::WrongSize;
}

// ---- whisper --------------------------------------------------------------------------

#ifdef VELA_HAVE_WHISPER
namespace {

void quietLog(enum ggml_log_level, const char*, void*) {}

struct CtxDeleter {
    void operator()(whisper_context* c) const { whisper_free(c); }
};

struct JobState {
    const ProgressFn* progress = nullptr;
    double base = 0, span = 1;
    std::atomic<bool> cancel{false};
    double last = 0;
    bool report(double f) {
        last = f;
        if (cancel) return false;
        if (*progress && !(*progress)(base + span * f)) cancel = true;
        return !cancel;
    }
};

Ticks centis(int64_t t) { return Ticks(t) * (kTicksPerSecond / 100); }

std::string trim(std::string s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    size_t b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

}  // namespace
#endif

std::string outputLanguage(const TranscribeOptions& opt, const std::string& detected) {
    if (opt.translate) return "en";
    if (opt.language.empty() || opt.language == "auto") return detected.empty() ? std::string("auto") : detected;
    return opt.language;
}

bool whisperAvailable() {
#ifdef VELA_HAVE_WHISPER
    return true;
#else
    return false;
#endif
}

std::string whisperSystemInfo() {
#ifdef VELA_HAVE_WHISPER
    return whisper_print_system_info();
#else
    return "whisper.cpp not compiled in";
#endif
}

namespace {
TranscribeResult transcribeImpl(const std::vector<float>& pcm, Ticks origin, const TranscribeOptions& opt,
                                const ProgressFn& progress, double base, double span) {
    TranscribeResult res;
#ifndef VELA_HAVE_WHISPER
    (void)pcm; (void)origin; (void)opt; (void)progress; (void)base; (void)span;
    res.error = "This build has no speech recognition (whisper.cpp)";
    return res;
#else
    const auto t0 = std::chrono::steady_clock::now();
    if (opt.modelPath.empty()) {
        res.error = "No speech model selected";
        return res;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(pathFromUtf8(opt.modelPath), ec)) {
        res.error = "Model file not found: " + opt.modelPath;
        return res;
    }
    if (pcm.size() < 1600) {  // < 0.1 s
        res.ok = true;
        return res;
    }
    whisper_log_set(quietLog, nullptr);
    whisper_context_params cp = whisper_context_default_params();
    cp.use_gpu = opt.useGpu;
    // Loaded for this job only; freed when `ctx` goes out of scope (no idle memory).
    std::unique_ptr<whisper_context, CtxDeleter> ctx(whisper_init_from_file_with_params(opt.modelPath.c_str(), cp));
    if (!ctx && cp.use_gpu) {
        cp.use_gpu = false;  // GPU backend unavailable: retry on the CPU
        ctx.reset(whisper_init_from_file_with_params(opt.modelPath.c_str(), cp));
    }
    if (!ctx) {
        res.error = "The speech model could not be loaded (damaged or not a whisper.cpp ggml model)";
        return res;
    }
    JobState job;
    job.progress = &progress;
    job.base = base;
    job.span = span;
    if (!job.report(0)) {
        res.cancelled = true;
        res.error = "Cancelled";
        return res;
    }

    whisper_full_params wp = whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
    unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    wp.n_threads = opt.threads > 0 ? opt.threads : int(std::min(8u, hw));
    wp.print_progress = false;
    wp.print_realtime = false;
    wp.print_timestamps = false;
    wp.print_special = false;
    wp.translate = opt.translate;
    const std::string lang = opt.language.empty() ? "auto" : opt.language;
    wp.language = lang.c_str();
    wp.detect_language = false;
    wp.token_timestamps = opt.wordTimestamps;
    wp.progress_callback = [](whisper_context*, whisper_state*, int p, void* user) {
        static_cast<JobState*>(user)->report(std::clamp(p, 0, 100) / 100.0);
    };
    wp.progress_callback_user_data = &job;
    // Polled before every encoder pass on this thread: lets the UI cancel promptly.
    wp.encoder_begin_callback = [](whisper_context*, whisper_state*, void* user) {
        auto* j = static_cast<JobState*>(user);
        return j->report(j->last);
    };
    wp.encoder_begin_callback_user_data = &job;
    // Checked inside ggml computations (possibly on worker threads): atomic read only.
    wp.abort_callback = [](void* user) { return static_cast<JobState*>(user)->cancel.load(); };
    wp.abort_callback_user_data = &job;

    const int rc = whisper_full(ctx.get(), wp, pcm.data(), int(pcm.size()));
    if (job.cancel) {
        res.cancelled = true;
        res.error = "Cancelled";
        return res;
    }
    if (rc != 0) {
        res.error = "Speech recognition failed (whisper error " + std::to_string(rc) + ")";
        return res;
    }
    whisper_context* c = ctx.get();
    const int langId = whisper_full_lang_id(c);
    if (const char* l = langId >= 0 ? whisper_lang_str(langId) : nullptr) res.transcript.spokenLanguage = l;
    else res.transcript.spokenLanguage = lang;
    res.transcript.translated = opt.translate;
    res.transcript.language = outputLanguage(opt, res.transcript.spokenLanguage);
    const whisper_token eot = whisper_token_eot(c);
    const int nseg = whisper_full_n_segments(c);
    for (int i = 0; i < nseg; ++i) {
        Segment seg;
        seg.start = origin + centis(whisper_full_get_segment_t0(c, i));
        seg.end = origin + centis(whisper_full_get_segment_t1(c, i));
        seg.text = trim(whisper_full_get_segment_text(c, i));
        if (opt.wordTimestamps) {
            Word cur;
            int tokens = 0;
            float psum = 0;
            auto finish = [&] {
                cur.text = trim(cur.text);
                if (!cur.text.empty()) {
                    cur.probability = tokens ? psum / float(tokens) : 0.f;
                    seg.words.push_back(cur);
                }
                cur = Word{};
                tokens = 0;
                psum = 0;
            };
            const int ntok = whisper_full_n_tokens(c, i);
            for (int j = 0; j < ntok; ++j) {
                const whisper_token_data d = whisper_full_get_token_data(c, i, j);
                if (d.id >= eot) continue;  // special and timestamp tokens
                const char* tt = whisper_full_get_token_text(c, i, j);
                std::string text = tt ? tt : "";
                if (text.empty()) continue;
                if (text[0] == ' ' && tokens > 0) finish();
                if (tokens == 0) cur.start = origin + centis(d.t0);
                cur.end = origin + centis(d.t1);
                cur.text += text;
                psum += d.p;
                ++tokens;
            }
            if (tokens > 0) finish();
            for (auto& w : seg.words) {  // keep words inside their segment, in order
                w.start = std::clamp(w.start, seg.start, seg.end);
                w.end = std::clamp(w.end, w.start, seg.end);
            }
        }
        if (!seg.text.empty()) res.transcript.segments.push_back(std::move(seg));
    }
    res.ok = true;
    res.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (progress) progress(base + span);
    return res;
#endif
}
}  // namespace

TranscribeResult transcribeSamples(const std::vector<float>& mono16k, Ticks origin, const TranscribeOptions& opt,
                                   const ProgressFn& progress) {
    return transcribeImpl(mono16k, origin, opt, progress, 0.0, 1.0);
}

TranscribeResult transcribeFile(const std::string& path, const TranscribeOptions& opt, const ProgressFn& progress) {
    TranscribeResult res;
    if (!whisperAvailable()) {
        res.error = "This build has no speech recognition (whisper.cpp)";
        return res;
    }
    std::vector<float> pcm;
    std::string err;
    if (!decodeFileAudio(path, {0, 0}, 16000, 1, pcm, [&](double f) { return !progress || progress(0.1 * f); }, &err)) {
        res.cancelled = err.empty();
        res.error = err.empty() ? "Cancelled" : err;
        return res;
    }
    return transcribeImpl(pcm, 0, opt, progress, 0.1, 0.9);
}

TranscribeResult transcribeSequence(const Project& project, const Sequence& seq, TimeRange range,
                                    const TranscribeOptions& opt, const std::set<ObjectId>* only,
                                    const ProgressFn& progress) {
    TranscribeResult res;
    if (!whisperAvailable()) {
        res.error = "This build has no speech recognition (whisper.cpp)";
        return res;
    }
    if (range.duration <= 0) range = {0, sequenceDuration(seq)};
    const Sequence solo = only ? soloAudio(seq, *only) : Sequence{};
    std::vector<float> pcm;
    if (!renderSequenceAudio(project, only ? solo : seq, range, 16000, 1, pcm,
                             [&](double f) { return !progress || progress(0.1 * f); })) {
        res.cancelled = true;
        res.error = "Cancelled";
        return res;
    }
    // Sample 0 of the render is at ticksToSamples(range.start) exactly.
    return transcribeImpl(pcm, samplesToTicks(ticksToSamples(range.start, 16000), 16000), opt, progress, 0.1, 0.9);
}

// ---- cues -------------------------------------------------------------------------------

std::vector<Cue> transcriptToCues(const Transcript& t, const FrameRate& rate, size_t maxChars) {
    struct Piece {
        Ticks s, e;
        std::string text;
    };
    std::vector<Piece> pieces;
    for (const auto& seg : t.segments) {
        if (seg.text.empty()) continue;
        if (seg.text.size() <= maxChars || seg.words.size() < 2) {
            pieces.push_back({seg.start, seg.end, seg.text});
            continue;
        }
        Piece cur{seg.words.front().start, seg.words.front().end, {}};
        for (size_t i = 0; i < seg.words.size(); ++i) {
            const Word& w = seg.words[i];
            if (!cur.text.empty() && cur.text.size() + 1 + w.text.size() > maxChars) {
                pieces.push_back(cur);
                cur = {w.start, w.end, {}};
            }
            if (!cur.text.empty()) cur.text += ' ';
            cur.text += w.text;
            cur.e = std::max(cur.e, w.end);
        }
        if (!cur.text.empty()) pieces.push_back(cur);
        pieces.back().e = std::max(pieces.back().e, seg.end);
    }
    std::vector<Cue> cues;
    const Ticks frame = rate.frameDuration();
    for (const auto& p : pieces) {
        Ticks s = rate.roundToFrame(p.s), e = rate.roundToFrame(p.e);
        if (!cues.empty() && s < cues.back().end) s = cues.back().end;
        if (e - s < frame) e = s + frame;
        cues.push_back({s, e, p.text});
    }
    return cues;
}

}  // namespace vela::ai
