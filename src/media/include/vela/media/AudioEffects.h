// Audio effects applied per clip by AudioMixer (preview and export share them).
//
// Unlike video effects, audio filters need history (filter memories, envelopes, the
// noise estimate and overlap-add buffers), so processing is stateful: one AudioFxChain
// per clip instance, owned by the AudioMixer that renders it. The chain is a pure
// function of the input stream since its last reset(): processing a region in one call
// or in many small calls gives the same samples (parameters are evaluated at control
// points every kAudioControlBlock samples counted from the reset, never per call).
//
// Latency: the noise reducer (STFT) delays its output by kNoiseReductionLatency samples.
// AudioFxChain::latency() reports the total; the mixer feeds the chain that far ahead,
// so the output stays sample-aligned with the timeline (see AudioMixer::mix).
#pragma once

#include "vela/core/Model.h"
#include "vela/media/Effects.h"

#include <memory>
#include <string>
#include <vector>

namespace vela {

struct AudioEffectSpec {
    std::string type;      // stable id stored in projects, e.g. "eq"
    std::string name;      // UI name
    std::string category;  // "EQ", "Dynamics", "Restoration", "Utility"
    std::vector<EffectParamSpec> params;
};

// All registered audio effects, in UI order.
const std::vector<AudioEffectSpec>& audioEffectSpecs();
const AudioEffectSpec* findAudioEffect(const std::string& type);
// A new audio effect instance with default parameter values (type must be registered).
Effect makeAudioEffect(const std::string& type);

inline constexpr int kAudioControlBlock = 32;       // samples between parameter evaluations
inline constexpr int kNoiseReductionFft = 1024;     // STFT size
inline constexpr int kNoiseReductionHop = 256;      // STFT hop (75 % overlap)
inline constexpr int kNoiseReductionLatency = kNoiseReductionFft;  // samples

// Identifies the processor layout of an effect list: types of the enabled effects in
// order. A chain must be rebuilt (and its state reset) when this changes.
std::string audioFxSignature(const std::vector<Effect>& effects);
// True if any effect in the list is enabled and registered (i.e. processing is needed).
bool hasActiveAudioEffects(const std::vector<Effect>& effects);

class AudioFxProcessor;

class AudioFxChain {
public:
    AudioFxChain(int sampleRate, int channels);
    ~AudioFxChain();
    AudioFxChain(const AudioFxChain&) = delete;
    AudioFxChain& operator=(const AudioFxChain&) = delete;

    // Builds processors for the enabled, registered effects of `effects` (allocates;
    // call outside real-time loops). Resets all state.
    void configure(const std::vector<Effect>& effects);
    const std::string& signature() const { return signature_; }
    // True if `effects` has the configured layout: the same enabled types at the same list
    // positions (no allocation; the mixer checks this on every call).
    bool matches(const std::vector<Effect>& effects) const;
    // Clears all filter/envelope/overlap state (after a discontinuity).
    void reset();
    // Output delay in samples (the input must be fed this many samples ahead).
    int latency() const;
    // Samples of input history after a reset that make the output (nearly) identical to
    // uninterrupted processing: filter ring-out, envelope release, noise estimate window.
    int preroll() const;
    // Processes `n` interleaved frames in place. `local0` is the clip-local time of the
    // first INPUT sample; keyframed parameters are evaluated at the time each effect's
    // own input represents (after upstream latency). `effects` must have the signature
    // the chain was configured with. No allocations.
    void process(const std::vector<Effect>& effects, float* buf, int n, Ticks local0);
    bool empty() const { return procs_.empty(); }

private:
    int rate_, ch_;
    std::string signature_;
    std::vector<std::unique_ptr<AudioFxProcessor>> procs_;
    std::vector<size_t> effectIndex_;  // procs_[i] processes effects[effectIndex_[i]]
    std::vector<std::string> types_;  // effect type of procs_[i]
};

// Convenience for tests and offline use: processes a whole buffer with a fresh chain
// (output aligned to the input: the latency is compensated by trimming and zero-padding
// the input tail, i.e. the last latency() samples see silence after the buffer).
void processAudioEffectsOffline(const std::vector<Effect>& effects, int sampleRate, int channels,
                                std::vector<float>& interleaved, Ticks local0 = 0);

}  // namespace vela
