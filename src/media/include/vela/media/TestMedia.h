// Synthetic media with machine-readable content, for exact automated verification.
//
// Video: every frame carries its frame index as a 16-block binary code in the top
// band (15 data bits + even parity), robust to lossy compression and scaling.
// A white square appears in the centre on frames where index % syncEvery == 0.
// Audio: a quiet 440 Hz tone plus a loud 10 ms burst starting exactly at each
// sync frame's timestamp, so A/V sync can be measured sample-accurately.
#pragma once

#include "vela/media/Export.h"
#include "vela/media/Media.h"

#include <string>

namespace vela {

struct TestPattern {
    int width = 640;
    int height = 360;
    FrameRate frameRate{30, 1};
    int64_t frames = 90;
    int syncEvery = 30;  // frames between sync flashes/bursts (0 = none)
    bool audio = true;
    int sampleRate = 48000;
    int channels = 2;
    VideoCodec codec = VideoCodec::MPEG4;
    AudioCodec audioCodec = AudioCodec::AAC;
    int colorSeed = 0;   // distinguishes several generated clips visually
    int rotation = 0;    // display rotation metadata (clockwise degrees)
    // Camera-like detail (benchmarks): a moving fine texture plus slight per-frame noise on
    // the background, so encoded files have realistic bitrates and decode cost. The frame
    // code band and the sync square are unaffected.
    bool detail = false;
    // Audio content. 0: the 440 Hz tone with sync bursts (above). Otherwise deterministic
    // band-limited noise with a syllable-like envelope from this seed (for audio sync
    // tests), delayed by `audioDelaySamples`: sample s carries the noise of source sample
    // s - delay (before that, unrelated noise from another seed). Two files with the same
    // seed and different delays have the same sound shifted in time.
    uint32_t audioNoiseSeed = 0;
    int64_t audioDelaySamples = 0;
    std::string timecode;  // start timecode metadata (needs a .mov path), e.g. "01:00:00:00"
};

// Sample `s` (>= or < 0) of the noise used by TestPattern::audioNoiseSeed, in -1..1.
float testNoiseSample(uint32_t seed, int64_t s);

Image makePatternFrame(const TestPattern& p, int64_t index);
bool generateTestMedia(const std::string& utf8Path, const TestPattern& p, std::string* error = nullptr);

// Returns the frame index encoded in `img`, or -1 if the code is unreadable.
int readFrameCode(const Image& img);
// True when the sync square is lit.
bool readSyncFlash(const Image& img);
// Mean RGB of a rectangle, for colour checks.
void meanColor(const Image& img, int x, int y, int w, int h, double rgb[3]);

}  // namespace vela
