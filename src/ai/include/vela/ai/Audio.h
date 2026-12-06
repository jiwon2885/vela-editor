// Shared helpers for the analysis modules: progress/cancel callbacks and streaming
// access to timeline or file audio (through the same AudioMixer/AudioDecoder that
// playback and export use).
#pragma once

#include "vela/core/Model.h"

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace vela::ai {

// Called with a fraction 0..1; return false to cancel the job.
using ProgressFn = std::function<bool(double)>;

// Receives consecutive interleaved chunks; return false to stop early.
using ChunkFn = std::function<bool(const float* samples, int frames)>;

// Streams the mixed audio of `seq` over `range` (timeline time; duration 0 = whole
// sequence) at `rate` Hz with `channels` channels, in chunks of about one second.
// Returns false if cancelled (by `progress` or `chunk`).
bool streamSequenceAudio(const Project& project, const Sequence& seq, TimeRange range, int rate, int channels,
                         const ChunkFn& chunk, const ProgressFn& progress = {});

// Same for one media file (source-local time; duration 0 = whole file).
// Returns false with `error` set when the file has no decodable audio, or when cancelled.
bool streamFileAudio(const std::string& utf8Path, TimeRange range, int rate, int channels, const ChunkFn& chunk,
                     const ProgressFn& progress = {}, std::string* error = nullptr);

// Convenience: collects everything into one buffer.
bool renderSequenceAudio(const Project& project, const Sequence& seq, TimeRange range, int rate, int channels,
                         std::vector<float>& out, const ProgressFn& progress = {});
bool decodeFileAudio(const std::string& utf8Path, TimeRange range, int rate, int channels, std::vector<float>& out,
                     const ProgressFn& progress = {}, std::string* error = nullptr);

// A copy of `seq` in which only the clips in `keep` produce sound (every other clip has
// its audio disabled). Used to analyse or transcribe selected clips in timeline time.
Sequence soloAudio(const Sequence& seq, const std::set<ObjectId>& keep);

// Ids of media clips that produce sound (audio stream, audio enabled, not muted by -inf).
std::vector<ObjectId> audibleClipIds(const Project& project, const Sequence& seq);

}  // namespace vela::ai
