#include "dsp/limiter/brickwall_limiter.h"

#include "dsp/master_bus.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace deluge::dsp {

void BrickwallLimiter::setup() {
	attackCoeff_ = 1.f - std::exp(-1000.f / (kMasterBusSampleRate * kLimiterAttackMs));
	releaseCoeff_ = 1.f - std::exp(-1000.f / (kMasterBusSampleRate * kLimiterReleaseMs));
	ceiling_ = (q31_t)lrintf(powf(10.f, kLimiterCeilingDb * 0.05f) * float(kMasterBusFullScale));
	configured_ = true;
}

void BrickwallLimiter::reset() {
	env_ = 0;
}

void BrickwallLimiter::render(std::span<StereoSample> buffer) {
	if (buffer.empty()) {
		return;
	}
	if (!configured_) {
		setup();
	}

	for (StereoSample& sample : buffer) {
		// Stereo-linked peak envelope, one pole per sample.
		q31_t peak = std::max(std::abs(sample.l), std::abs(sample.r));
		if (peak > env_) {
			env_ += attackCoeff_ * (float(peak) - env_);
		}
		else {
			env_ += releaseCoeff_ * (float(peak) - env_);
		}

		if (env_ > float(ceiling_)) {
			// The envelope lags a sudden transient, so the gain alone cannot guarantee the
			// ceiling; the clamp below does. The division only runs while limiting.
			const q31_t g2 = q31_from_float(float(ceiling_) / env_);
			sample.l = multiply_32x32_rshift32(sample.l, g2) << 1;
			sample.r = multiply_32x32_rshift32(sample.r, g2) << 1;
		}

		// Brickwall: whatever the envelope math did, nothing leaves louder than the ceiling.
		sample.l = std::clamp(sample.l, -ceiling_, ceiling_);
		sample.r = std::clamp(sample.r, -ceiling_, ceiling_);
	}
}

} // namespace deluge::dsp
