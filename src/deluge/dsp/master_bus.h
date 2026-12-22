#pragma once

#include "definitions_cxx.hpp"
#include "dsp/stereo_sample.h"
#include "util/fixedpoint.h"
#include <span>

// The master-bus end-of-chain stages: a fixed-setting "glue" compressor, which follows the song's own compressor in
// renderSongFX(), and a zero-latency brickwall limiter, which comes after everything the render mixes in (the
// metronome too) and after the level meter's reading. Each has its own runtime feature setting (MasterGlue,
// MasterLimiter), and both are off unless the user turns them on.
//
// Level domain: the song render path hard-clips at +/- kMasterBusFullScale further down (in doSomeOutputting), so
// 0 dBFS here is +/- 2^24. The glue threshold and the limiter ceiling are both relative to that.

namespace deluge::dsp {

/// 0 dBFS of the song render domain: the output stage hard-clips just above this.
constexpr q31_t kMasterBusFullScale{1 << 24};

/// The sample rate the time constants below are worked out at.
constexpr float kMasterBusSampleRate{kSampleRate};

// Glue compressor, fixed settings.

/// The level (dBFS) where gain reduction starts.
constexpr float kGlueThresholdDb{-10.f};

/// The total width (dB) of the soft knee, centred on the threshold.
constexpr float kGlueKneeDb{6.f};

/// The compression ratio above the knee.
constexpr float kGlueRatio{2.f};

/// The time constant (ms) of the detector's mean square. A render window is under half a cycle of anything below
/// about 170 Hz, so a window's own mean square swings with the wave; this holds the reading over a few cycles of bass.
constexpr float kGlueDetectorMs{30.f};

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

/// Runs the glue compressor over a rendered window, in place, if it's enabled.
///
/// Call this for every window, whatever the setting says: that's how the stage learns it was off, and so starts from
/// rest (no gain reduction, makeup gain in place) when it's turned on, not from wherever it was left.
///
/// The buffer is one render window: at most SSI_TX_BUFFER_NUM_SAMPLES samples.
void renderMasterGlue(std::span<StereoSample> buffer, bool enabled);

/// Runs the brickwall limiter over a rendered window, in place, if it's enabled. Call it for every window, like
/// renderMasterGlue().
void renderMasterLimiter(std::span<StereoSample> buffer, bool enabled);

} // namespace deluge::dsp
