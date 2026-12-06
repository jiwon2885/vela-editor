#include "vela/ai/Audio.h"

#include "vela/core/Timeline.h"
#include "vela/media/Media.h"
#include "vela/media/Render.h"

#include <algorithm>

namespace vela::ai {

bool streamSequenceAudio(const Project& project, const Sequence& seq, TimeRange range, int rate, int channels,
                         const ChunkFn& chunk, const ProgressFn& progress) {
    if (range.duration <= 0) range = {0, sequenceDuration(seq)};
    const int64_t first = ticksToSamples(range.start, rate);
    const int64_t total = ticksToSamples(range.end(), rate) - first;
    if (total <= 0) return true;
    AudioMixer mixer(rate, channels);
    const int block = rate;  // one second per call
    std::vector<float> buf(size_t(block) * size_t(channels));
    for (int64_t done = 0; done < total;) {
        const int n = int(std::min<int64_t>(block, total - done));
        mixer.mix(project, seq, first + done, n, buf.data());
        if (!chunk(buf.data(), n)) return false;
        done += n;
        if (progress && !progress(double(done) / double(total))) return false;
    }
    return true;
}

bool streamFileAudio(const std::string& path, TimeRange range, int rate, int channels, const ChunkFn& chunk,
                     const ProgressFn& progress, std::string* error) {
    auto probe = probeMedia(path);
    if (!probe.ok) {
        if (error) *error = probe.error;
        return false;
    }
    if (!probe.info.hasAudio) {
        if (error) *error = "The file has no audio stream";
        return false;
    }
    AudioDecoder dec;
    if (!dec.open(path, rate, channels, error)) return false;
    if (range.duration <= 0) range = {0, probe.info.duration};
    const int64_t first = ticksToSamples(range.start, rate);
    const int64_t total = ticksToSamples(range.end(), rate) - first;
    const int block = rate;
    std::vector<float> buf(size_t(block) * size_t(channels));
    for (int64_t done = 0; done < total;) {
        const int n = int(std::min<int64_t>(block, total - done));
        dec.read(first + done, n, buf.data());
        if (!chunk(buf.data(), n)) return false;
        done += n;
        if (progress && !progress(double(done) / double(total))) return false;
    }
    return true;
}

bool renderSequenceAudio(const Project& project, const Sequence& seq, TimeRange range, int rate, int channels,
                         std::vector<float>& out, const ProgressFn& progress) {
    out.clear();
    return streamSequenceAudio(
        project, seq, range, rate, channels,
        [&](const float* s, int n) {
            out.insert(out.end(), s, s + size_t(n) * size_t(channels));
            return true;
        },
        progress);
}

bool decodeFileAudio(const std::string& path, TimeRange range, int rate, int channels, std::vector<float>& out,
                     const ProgressFn& progress, std::string* error) {
    out.clear();
    return streamFileAudio(
        path, range, rate, channels,
        [&](const float* s, int n) {
            out.insert(out.end(), s, s + size_t(n) * size_t(channels));
            return true;
        },
        progress, error);
}

namespace {
void muteExcept(Clip& c, const std::set<ObjectId>& keep) {
    if (!keep.count(c.id)) c.settings.audioEnabled = false;
    for (auto& a : c.anchored) muteExcept(a, keep);
    for (auto& s : c.spine) muteExcept(s, keep);
}
}  // namespace

Sequence soloAudio(const Sequence& seq, const std::set<ObjectId>& keep) {
    Sequence s = seq;
    for (auto& c : s.primary) muteExcept(c, keep);
    return s;
}

std::vector<ObjectId> audibleClipIds(const Project& project, const Sequence& seq) {
    std::vector<ObjectId> ids;
    for (const auto& pc : layoutSequence(seq)) {
        const Clip& c = *pc.clip;
        if (c.kind != ClipKind::Media || !c.settings.enabled || !c.settings.audioEnabled) continue;
        const Asset* a = project.findAsset(c.assetId);
        if (a && a->online && a->info.hasAudio) ids.push_back(c.id);
    }
    return ids;
}

}  // namespace vela::ai
