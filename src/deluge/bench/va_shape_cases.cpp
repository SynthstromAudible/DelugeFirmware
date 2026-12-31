/// @file
/// @brief The virtual-analog shape cases' rig, setup and blocks.
/// @details Each block is a shape's block as a voice renders it: sources::va's render, mixing into the rig's own
/// output block (the shared one is read-only outside cases.cpp).

#include "bench/cases.h"

import deluge.instruments.classic.audio.backend;
import deluge.instruments.classic.audio.sources;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.fixed.vca;

namespace deluge::bench {

namespace {

namespace va = deluge::instruments::classic::audio::sources::va;

/// @brief The VCA's amplitude: a quarter, steady.
constexpr dsp::Q<31> kAmplitude = dsp::q<31>(0.25);

dsp::Phasor phasor(uint32_t increment) {
	return dsp::Phasor{dsp::UQ<32>{}, dsp::UQ<32>::from_raw(increment)};
}

/// @brief One shape per wave the cases time; a case seeks and renders its own. A standard container over the shapes
/// would instantiate library code over the render tier's types in this Thumb unit, which the ISA gate refuses.
struct VaShapeRig {
	va::Shape<va::Wave::Saw> saw{phasor(0)};
	va::Shape<va::Wave::Square> square{phasor(0)};
	va::Shape<va::Wave::Triangle> triangle{phasor(0)};
	va::Shape<va::Wave::AnalogSaw> analog_saw{phasor(0)};
	dsp::Phasor master = phasor(0);
	alignas(16) std::array<dsp::Q<31>, kMaxBlock> output{};
	alignas(16) std::array<dsp::Q<31>, kMaxBlock> scratch{};
};

VaShapeRig rig{};

/// @brief Calls @p fn with the rig's shape for @p wave.
void with_shape(VaWave wave, auto&& fn) {
	switch (wave) {
	case VaWave::SAW:
		fn(rig.saw);
		break;
	case VaWave::SQUARE:
		fn(rig.square);
		break;
	case VaWave::TRIANGLE:
		fn(rig.triangle);
		break;
	case VaWave::ANALOG_SAW:
		fn(rig.analog_saw);
		break;
	}
}

} // namespace

void VaShapeCase::setup(std::size_t /*n*/) {
	rig.output.fill(dsp::Q<31>{});
	const dsp::Phasor audible = phasor(config_.increment);
	with_shape(config_.wave, [&](auto& shape) {
		shape.seek(audible.phase());
		shape.set_increment(audible.increment());
	});
	rig.master = phasor(config_.increment / 5 * 2);
}

void VaShapeCase::block(std::size_t n) {
	instruments::classic::audio::backend::BlockControls controls{.amplitude = dsp::Ramp{kAmplitude, dsp::Q<31>{}},
	                                                             .apply_amplitude = true};
	if (config_.sync) {
		controls.sync = rig.master;
	}
	const std::span<dsp::Q<31>> output{rig.output.data(), n};
	const std::span<dsp::Q<31>> scratch{rig.scratch.data(), n};
	with_shape(config_.wave, [&](auto& shape) { shape.render_block(controls, output, scratch); });
	rig.master.seek(dsp::advanced(rig.master.phase(), rig.master.increment(), static_cast<uint32_t>(n)));
}

} // namespace deluge::bench
