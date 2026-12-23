#include "dsp/master_bus.h"

#include "dsp/compressor/glue_compressor.h"
#include "dsp/limiter/brickwall_limiter.h"

namespace deluge::dsp {
namespace {

GlueCompressor glueCompressor;
BrickwallLimiter brickwallLimiter;

// Whether each stage ran on the last window. Both start out false, so the first window after boot resets too.
bool glueRunning = false;
bool limiterRunning = false;

} // namespace

void renderMasterGlue(std::span<StereoSample> buffer, bool enabled) {
	if (!enabled) {
		glueRunning = false;
		return;
	}
	if (!glueRunning) {
		glueCompressor.reset();
		glueRunning = true;
	}
	glueCompressor.render(buffer);
}

void renderMasterLimiter(std::span<StereoSample> buffer, bool enabled) {
	if (!enabled) {
		limiterRunning = false;
		return;
	}
	if (!limiterRunning) {
		brickwallLimiter.reset();
		limiterRunning = true;
	}
	brickwallLimiter.render(buffer);
}

} // namespace deluge::dsp
