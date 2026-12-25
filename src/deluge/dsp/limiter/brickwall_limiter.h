#pragma once

#include "dsp/stereo_sample.h"
#include "util/fixedpoint.h"
#include <span>

// A zero-latency brickwall limiter for the master bus: a per-sample peak envelope computes the
// gain, and a hard clamp at the ceiling guarantees that no sample leaves the stage louder, no
// matter what the envelope does on a sudden transient. No lookahead, so no latency and no pre-ring.

namespace deluge::dsp {

class BrickwallLimiter {
public:
	/// Derives the envelope coefficients and the integer ceiling from the fixed constants.
	void setup();

	/// Resets the peak envelope to silence.
	void reset();

	/// Limits the buffer in place.
	void render(std::span<StereoSample> buffer);

private:
	float attackCoeff_ = 0;   ///< Per-sample one-pole coefficient while rising
	float releaseCoeff_ = 0;  ///< Per-sample one-pole coefficient while falling
	float env_ = 0;           ///< Peak envelope, in render-domain units
	q31_t ceiling_ = 0;       ///< Output ceiling, in render-domain units
	bool configured_ = false; ///< Whether setup() has run
};

} // namespace deluge::dsp
