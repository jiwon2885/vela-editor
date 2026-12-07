#include "vela/media/TestMedia.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace vela {

namespace {

constexpr int kBits = 16;  // 15 data bits + parity

void fillRect(Image& img, int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b) {
    int x1 = std::min(img.width, x + w), y1 = std::min(img.height, y + h);
    for (int yy = std::max(0, y); yy < y1; ++yy) {
        uint8_t* p = img.row(yy) + size_t(std::max(0, x)) * 4;
        for (int xx = std::max(0, x); xx < x1; ++xx, p += 4) {
            p[0] = r;
            p[1] = g;
            p[2] = b;
            p[3] = 255;
        }
    }
}

int codeBandHeight(int h) { return std::max(8, h / 6); }

inline uint32_t hash2(uint32_t x, uint32_t y, uint32_t z) {
    uint32_t h = x * 0x8DA6B343u ^ y * 0xD8163841u ^ z * 0xCB1AB31Fu;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    return h;
}

// Texture in 2x2 blocks moving 3 px right and 1 px down per frame (motion-compensable, like
// a pan over a detailed scene) plus +-3 levels of per-frame noise (sensor noise).
void addDetail(Image& img, int64_t index) {
    const uint32_t dx = uint32_t(index * 3), dy = uint32_t(index);
    for (int y = 0; y < img.height; ++y) {
        uint8_t* p = img.row(y);
        const uint32_t ty = (uint32_t(y) + 0x10000u - dy) >> 1;
        for (int x = 0; x < img.width; ++x, p += 4) {
            const uint32_t tx = (uint32_t(x) + 0x10000u - dx) >> 1;
            const int tex = int(hash2(tx, ty, 7) & 63u) - 32;
            const int noise = int(hash2(uint32_t(x), uint32_t(y), uint32_t(index)) % 7u) - 3;
            for (int c = 0; c < 3; ++c) p[c] = uint8_t(std::clamp(int(p[c]) + tex + noise, 0, 255));
        }
    }
}

}  // namespace

float testNoiseSample(uint32_t seed, int64_t s) {
    // White noise (hash of the sample index) times a slowly varying envelope (syllable-like
    // bursts, 60..250 ms), so cross-correlation has one clear peak and real-world-like gaps.
    auto white = [&](int64_t i) {
        return float(int(hash2(uint32_t(uint64_t(i)), uint32_t(uint64_t(i) >> 32), seed) & 0xFFFFu) - 32768) / 32768.0f;
    };
    const int64_t block = 2400;  // 50 ms at 48 kHz
    const int64_t b = s >= 0 ? s / block : -((-s + block - 1) / block);
    const uint32_t h = hash2(uint32_t(uint64_t(b)), uint32_t(uint64_t(b) >> 32), seed ^ 0x5bd1e995u);
    const float env = (h & 3u) == 0 ? 0.05f : 0.2f + float(h % 1000u) / 2000.0f;
    // Mild low-pass (average of two) keeps most energy below a few kHz like speech.
    return 0.6f * env * 0.5f * (white(s) + white(s - 1));
}

Image makePatternFrame(const TestPattern& p, int64_t index) {
    Image img(p.width, p.height);
    // Background: slow colour ramp that differs per seed.
    double phase = double(index) / 60.0 + p.colorSeed * 1.7;
    uint8_t br = uint8_t(60 + 50 * std::sin(phase));
    uint8_t bg = uint8_t(60 + 50 * std::sin(phase + 2.1));
    uint8_t bb = uint8_t(60 + 50 * std::sin(phase + 4.2));
    fillRect(img, 0, 0, p.width, p.height, br, bg, bb);
    if (p.detail) addDetail(img, index);
    // Frame code band.
    int band = codeBandHeight(p.height);
    fillRect(img, 0, 0, p.width, band, 128, 128, 128);
    unsigned v = unsigned(index) & 0x7fffu;
    unsigned parity = 0;
    for (int i = 0; i < 15; ++i) parity ^= (v >> i) & 1u;
    unsigned code = v | (parity << 15);
    int bw = p.width / kBits;
    for (int i = 0; i < kBits; ++i) {
        bool bit = (code >> (kBits - 1 - i)) & 1u;
        uint8_t c = bit ? 235 : 16;
        fillRect(img, i * bw + bw / 6, band / 6, bw - bw / 3, band - band / 3, c, c, c);
    }
    // Sync flash.
    if (p.syncEvery > 0 && index % p.syncEvery == 0) {
        int s = p.height / 4;
        fillRect(img, (p.width - s) / 2, (p.height - s) / 2 + band / 2, s, s, 255, 255, 255);
    } else {
        int s = p.height / 4;
        fillRect(img, (p.width - s) / 2, (p.height - s) / 2 + band / 2, s, s, 0, 0, 0);
    }
    return img;
}

int readFrameCode(const Image& img) {
    if (img.empty()) return -1;
    int band = codeBandHeight(img.height);
    int bw = img.width / kBits;
    if (bw < 2) return -1;
    unsigned code = 0;
    for (int i = 0; i < kBits; ++i) {
        double rgb[3];
        meanColor(img, i * bw + bw / 3, band / 3, std::max(1, bw / 3), std::max(1, band / 3), rgb);
        double luma = 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2];
        code = (code << 1) | (luma > 128 ? 1u : 0u);
    }
    unsigned v = code & 0x7fffu, parity = 0;
    for (int i = 0; i < 15; ++i) parity ^= (v >> i) & 1u;
    if (parity != (code >> 15)) return -1;
    return int(v);
}

bool readSyncFlash(const Image& img) {
    if (img.empty()) return false;
    int band = codeBandHeight(img.height);
    int s = img.height / 8;
    double rgb[3];
    meanColor(img, (img.width - s) / 2, (img.height - s) / 2 + band / 2, s, s, rgb);
    return (rgb[0] + rgb[1] + rgb[2]) / 3.0 > 200.0;
}

void meanColor(const Image& img, int x, int y, int w, int h, double rgb[3]) {
    double sum[3] = {0, 0, 0};
    int64_t n = 0;
    for (int yy = std::max(0, y); yy < std::min(img.height, y + h); ++yy) {
        const uint8_t* p = img.row(yy);
        for (int xx = std::max(0, x); xx < std::min(img.width, x + w); ++xx) {
            sum[0] += p[xx * 4];
            sum[1] += p[xx * 4 + 1];
            sum[2] += p[xx * 4 + 2];
            ++n;
        }
    }
    for (int i = 0; i < 3; ++i) rgb[i] = n ? sum[i] / double(n) : 0.0;
}

bool generateTestMedia(const std::string& path, const TestPattern& p, std::string* error) {
    WriterParams wp;
    wp.width = p.width;
    wp.height = p.height;
    wp.frameRate = p.frameRate;
    wp.codec = p.codec;
    wp.audioCodec = p.audio ? p.audioCodec : AudioCodec::None;
    wp.sampleRate = p.sampleRate;
    wp.channels = p.channels;
    wp.rotation = p.rotation;
    wp.timecode = p.timecode;
    MediaWriter w;
    if (!w.open(path, wp, error)) return false;
    int64_t samplesWritten = 0;
    const int64_t burstLen = p.sampleRate / 100;  // 10 ms
    std::vector<float> buf;
    for (int64_t n = 0; n < p.frames; ++n) {
        if (!w.writeVideo(makePatternFrame(p, n))) {
            if (error) *error = "Video write failed";
            return false;
        }
        if (!p.audio) continue;
        int64_t end = ticksToSamples(p.frameRate.frameToTicks(n + 1), p.sampleRate);
        int count = int(end - samplesWritten);
        buf.assign(size_t(count) * size_t(p.channels), 0.0f);
        for (int i = 0; i < count; ++i) {
            int64_t s = samplesWritten + i;
            double t = double(s) / p.sampleRate;
            float v = float(0.05 * std::sin(2.0 * std::numbers::pi * 440.0 * t));
            if (p.audioNoiseSeed != 0) {
                const int64_t src = s - p.audioDelaySamples;
                v = src >= 0 ? testNoiseSample(p.audioNoiseSeed, src) : testNoiseSample(p.audioNoiseSeed * 7919u + 13u, src);
            } else if (p.syncEvery > 0) {
                // Burst starts at the sample of the most recent sync frame.
                int64_t syncFrame = (p.frameRate.ticksToFrame(samplesToTicks(s, p.sampleRate)) / p.syncEvery) * p.syncEvery;
                int64_t syncSample = ticksToSamples(p.frameRate.frameToTicks(syncFrame), p.sampleRate);
                if (s - syncSample < burstLen) v = float(0.8 * std::sin(2.0 * std::numbers::pi * 1000.0 * t) >= 0 ? 0.8 : -0.8);
            }
            for (int c = 0; c < p.channels; ++c) buf[size_t(i) * size_t(p.channels) + size_t(c)] = v;
        }
        if (!w.writeAudio(buf.data(), count)) {
            if (error) *error = "Audio write failed";
            return false;
        }
        samplesWritten = end;
    }
    return w.finish(error);
}

}  // namespace vela
