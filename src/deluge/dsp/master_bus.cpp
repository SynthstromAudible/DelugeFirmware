#include "dsp/master_bus.h"

#include "dsp/compressor/glue_compressor.h"
#include "dsp/limiter/brickwall_limiter.h"

namespace deluge::dsp {
namespace {

GlueCompressor glueCompressor;
BrickwallLimiter brickwallLimiter;

// A stateless mid/side width: adding 2^-kMasterBusWidthSideShift of the side difference to each
// channel leaves the mid untouched and scales the side by 1 + 2^(1-kMasterBusWidthSideShift). The
// render domain tops out well below full scale, so the difference and widened channels stay inside
// q31.
void renderStereoWidth(std::span<StereoSample> buffer) {
	for (StereoSample& sample : buffer) {
		const q31_t side = sample.l - sample.r;
		const q31_t widenedSide = side >> kMasterBusWidthSideShift;
		sample.l += widenedSide;
		sample.r -= widenedSide;
	}
}

} // namespace

void renderMasterBus(std::span<StereoSample> buffer) {
	renderStereoWidth(buffer);
	glueCompressor.render(buffer);
	brickwallLimiter.render(buffer);
}

void resetMasterBus() {
	glueCompressor.reset();
	brickwallLimiter.reset();
}

} // namespace deluge::dsp
