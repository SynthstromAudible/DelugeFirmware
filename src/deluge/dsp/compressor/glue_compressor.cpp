#include "dsp/compressor/glue_compressor.h"

#include "dsp/master_bus.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace deluge::dsp {
namespace {

/// The per-sample gain as gain * 2^30, so that a shift left by 2 turns the product of
/// multiply_32x32_rshift32 back into a full-scale result.
constexpr q31_t kGlueGainScale{1 << 30};

} // namespace

void GlueCompressor::setup() {
	a_ = (-1000.f / kMasterBusSampleRate) / kGlueAttackMs;
	r_ = (-1000.f / kMasterBusSampleRate) / kGlueReleaseMs;
	detectorSamples_ = kGlueDetectorMs * kMasterBusSampleRate / 1000.f;
	configured_ = true;
}

void GlueCompressor::reset() {
	gr_ = 0;
	meanSquare_ = 0;
	// Start at the makeup gain rather than at silence, so the first window after a reset or a
	// toggle-on already sounds right.
	currentG2_ = (q31_t)lrintf(powf(10.f, kGlueMakeupDb * 0.05f) * float(kGlueGainScale));
}

void GlueCompressor::render(std::span<StereoSample> buffer) {
	if (buffer.empty()) {
		return;
	}
	if (!configured_) {
		setup();
	}

	// Detector: the mean square of the stereo-linked peak magnitude. The signal here tops out at
	// 2^26 (the master compressor tanh asymptote) and a window is at most 128 samples, so the sum
	// stays well inside int64.
	int64_t sum = 0;
	for (const StereoSample& sample : buffer) {
		q31_t m = std::max(std::abs(sample.l), std::abs(sample.r));
		sum += (int64_t)m * m;
	}
	// A window is shorter than half a cycle of bass, so its own mean square follows the wave, not
	// the level. One pole across the windows steadies it, weighted by the window's length so that
	// the time constant doesn't depend on how the render happened to be cut up.
	const float numSamples = float(buffer.size());
	meanSquare_ += (float(sum) / numSamples - meanSquare_) * numSamples / (numSamples + detectorSamples_);
	float rms = std::sqrt(meanSquare_);
	float levelDb = 20.f * std::log10(std::max(rms / float(kMasterBusFullScale), 1e-7f));

	// Soft-knee gain computer: nothing below the knee, a fraction of the overshoot above it.
	float targetGr = 0.f;
	const float kneeHalf = kGlueKneeDb * 0.5f;
	const float fraction = 1.f - 1.f / kGlueRatio;
	if (levelDb > kGlueThresholdDb + kneeHalf) {
		targetGr = fraction * (levelDb - kGlueThresholdDb);
	}
	else if (levelDb > kGlueThresholdDb - kneeHalf) {
		const float t = levelDb - (kGlueThresholdDb - kneeHalf);
		targetGr = fraction * t * t / (2.f * kGlueKneeDb);
	}

	// Envelope the gain reduction, then turn the target gain into fixed point.
	gr_ = runEnvelope(gr_, targetGr, float(buffer.size()));
	const float gain = powf(10.f, (kGlueMakeupDb - gr_) * 0.05f);
	const q31_t targetG2 = std::clamp((q31_t)lrintf(gain * float(kGlueGainScale)), q31_t{0}, INT32_MAX);

	// Ramp the gain linearly across the window and apply it: at g2 = gain * 2^30,
	// multiply_32x32_rshift32 gives sample * gain / 4, so shifting left by 2 gives sample * gain.
	// The output stage hard-clips well above this, so the shift cannot overflow.
	q31_t increment = (targetG2 - currentG2_) / q31_t(buffer.size());
	for (StereoSample& sample : buffer) {
		currentG2_ += increment;
		sample.l = multiply_32x32_rshift32(sample.l, currentG2_) << 2;
		sample.r = multiply_32x32_rshift32(sample.r, currentG2_) << 2;
	}
}

float GlueCompressor::runEnvelope(float current, float desired, float numSamples) const {
	if (desired > current) {
		return desired + std::exp(a_ * numSamples) * (current - desired);
	}
	return desired + std::exp(r_ * numSamples) * (current - desired);
}

} // namespace deluge::dsp
