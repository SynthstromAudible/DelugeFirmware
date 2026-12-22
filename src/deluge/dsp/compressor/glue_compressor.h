#pragma once

#include "dsp/stereo_sample.h"
#include "util/fixedpoint.h"
#include <span>

// A fixed-setting stereo-linked feedforward RMS compressor for the master bus ("glue"): one
// detector reading per render window pulls the whole mix down together, so the tracks settle into
// each other instead of bouncing off the master compressor. The settings live in dsp/master_bus.h.

namespace deluge::dsp {

class GlueCompressor {
public:
	/// Derives the float envelope coefficients from the fixed constants.
	void setup();

	/// Resets the state so that no gain reduction is applied and the makeup gain is in place.
	void reset();

	/// Compresses the buffer in place. One detector reading and one gain update per render window.
	void render(std::span<StereoSample> buffer);

private:
	/// One-pole approach of the gain reduction toward a target, in the RMSFeedbackCompressor idiom.
	[[nodiscard]] float runEnvelope(float current, float desired, float numSamples) const;

	float a_ = 0;               ///< Per-sample attack coefficient, from kGlueAttackMs
	float r_ = 0;               ///< Per-sample release coefficient, from kGlueReleaseMs
	float detectorSamples_ = 0; ///< Detector time constant in samples, from kGlueDetectorMs
	float meanSquare_ = 0;      ///< Detector mean square, smoothed across the render windows
	float gr_ = 0;              ///< Enveloped gain reduction, dB
	q31_t currentG2_ = 0;       ///< Gain applied to the previous sample, as gain * 2^30
	bool configured_ = false;   ///< Whether setup() has run
};

} // namespace deluge::dsp
