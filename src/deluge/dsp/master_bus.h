#pragma once

#include "dsp/stereo_sample.h"
#include "util/fixedpoint.h"
#include <span>

// The master-bus end-of-chain stage: a fixed-setting stereo-width stage, "glue" compressor and
// zero-latency brickwall limiter, applied after the existing master compressor in renderSongFX().
// The caller gates this on the GlueLimiter runtime feature setting.
//
// Level domain: the song render path hard-clips at +/- kMasterBusFullScale further down (in
// doSomeOutputting), so 0 dBFS here is +/- 2^24. The glue threshold and the limiter ceiling are
// both relative to that.

namespace deluge::dsp {

/// 0 dBFS of the song render domain: the output stage hard-clips just above this.
constexpr q31_t kMasterBusFullScale{1 << 24};

/// The sample rate this stage assumes; must match kSampleRate in definitions_cxx.hpp.
constexpr float kMasterBusSampleRate{44100.f};

// Stereo width, fixed settings.

/// Each channel gets 2^-kMasterBusWidthSideShift of the side difference, which scales the side by
/// 1 + 2^(1-kMasterBusWidthSideShift) and leaves the mid alone: a shift of 3 gives 1.25x side gain
/// and preserves the mono sum.
constexpr int kMasterBusWidthSideShift{3};

// Glue compressor, fixed settings.

/// The level (dBFS) where gain reduction starts.
constexpr float kGlueThresholdDb{-10.f};

/// The total width (dB) of the soft knee, centred on the threshold.
constexpr float kGlueKneeDb{6.f};

/// The compression ratio above the knee.
constexpr float kGlueRatio{2.f};

/// The gain-reduction attack time constant (ms).
constexpr float kGlueAttackMs{20.f};

/// The gain-reduction release time constant (ms).
constexpr float kGlueReleaseMs{200.f};

/// The trim (dB) applied on top of the gain reduction.
constexpr float kGlueMakeupDb{2.f};

// Brickwall limiter, fixed settings.

/// The output ceiling (dBFS): no sample leaves the stage louder than this.
constexpr float kLimiterCeilingDb{-0.5f};

/// The peak-envelope attack time constant (ms).
constexpr float kLimiterAttackMs{0.2f};

/// The peak-envelope release time constant (ms).
constexpr float kLimiterReleaseMs{60.f};

/// Runs the stereo-width stage, the glue compressor then the limiter over a rendered window, in place.
///
/// The buffer is one render window: at most SSI_TX_BUFFER_NUM_SAMPLES samples.
void renderMasterBus(std::span<StereoSample> buffer);

/// Resets the envelope and gain state of the compressor and limiter, e.g. when a song is swapped.
/// The stereo-width stage is stateless, so it needs no reset.
void resetMasterBus();

} // namespace deluge::dsp
