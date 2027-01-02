/// Renders waveforms from the complex synth mode's engine (src/dsp/fixed/osc/analog, the code's "virtual analog"), for
/// the documentation's plots. It calls the engine itself (analog::render_part(), as va_part_spec does), so the plots
/// show what the Deluge plays, not a re-telling of the formulas.
///
/// Deliberately not a spec: it asserts nothing, and its filename avoids the `*_spec.cpp` glob so ctest never runs it
/// (as StarfieldPreview and RainfallPreview).
///
/// Usage: VaWaveformRender [samples per period] [periods] < jobs > samples
///
/// Each line of jobs is one render: a name, then oscillator 1's type (sine, saw, square), its timbre, colour and shape,
/// then its warper's type (off, fm, sync, ring, phasedist), ratio, colour, shape and timbre, all in the engine's units
/// (see voice_virtual_analog.cpp for how the menus map to them). Each output line is the name and the oscillator's
/// samples for that many periods of the pitch heard, full scale ±1, starting where its cycle starts.
///
/// tests/spec/va_waveform_svg.py writes the jobs, builds and runs this, and turns its output into the docs' SVGs.

#include "dsp/fixed/osc/analog/part.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace analog = deluge::dsp::fixed::analog;
using analog::BlockParams;
using analog::Model;
using analog::OscillatorSetup;
using analog::UnitState;
using analog::WarperSetup;
using analog::WarpType;

bool parse_model(const std::string& name, Model& model) {
	if (name == "sine") {
		model = Model::SINE;
	}
	else if (name == "saw") {
		model = Model::SAW;
	}
	else if (name == "square") {
		model = Model::SQUARE;
	}
	else {
		return false;
	}
	return true;
}

bool parse_warp(const std::string& name, WarpType& type) {
	if (name == "off") {
		type = WarpType::OFF;
	}
	else if (name == "fm") {
		type = WarpType::FM;
	}
	else if (name == "sync") {
		type = WarpType::SYNC;
	}
	else if (name == "ring") {
		type = WarpType::RING;
	}
	else if (name == "phasedist") {
		type = WarpType::PHASE_DISTORTION;
	}
	else {
		return false;
	}
	return true;
}

BlockParams::Ramp held(float value) {
	return {.start = value, .end = value};
}

/// @p periods periods of oscillator 1 of type @p model under its warper @p type, at @p period samples a period of the
/// pitch heard: each block the engine's largest, the first few discarded so the plot starts settled
std::vector<float> render(Model model, const BlockParams& oscillator, WarpType type, float ratio,
                          const BlockParams& warper, int period, int periods) {
	UnitState osc = UnitState::starting_at(0);
	UnitState warp = UnitState::starting_at(0);
	const OscillatorSetup setup{
	    .model = model,
	    .increment = static_cast<uint32_t>(0x1p32 / period),
	    .params = oscillator,
	    .gain = held(0x1p30f), // full scale ±1 comes out at ±2^30
	    .band_limit = true,
	    .state = &osc,
	};
	const std::array<WarperSetup, 2> warpers{
	    WarperSetup{.type = type, .ratio = held(ratio), .params = warper, .state = &warp}, WarperSetup{}};
	static analog::Scratch scratch;

	// The engine's output is one sample late, which its own phase being moved on before each read cancels: from
	// phase 0, output sample j is the wave at j periods' increments. So skipping a whole number of periods (and at
	// least a few blocks, for the warpers to settle) puts the plot's first sample at the cycle's start
	const int wanted = period * periods;
	int skip = period;
	while (skip < 8 * static_cast<int>(analog::kMaxBlock)) {
		skip += period;
	}
	const int total = skip + wanted;
	std::vector<int32_t> out(total + analog::kMaxBlock + 4);
	for (int done = 0; done < total;) {
		const int n = std::min<int>(analog::kMaxBlock, total - done);
		analog::render_part(
		    {&setup, nullptr}, warpers,
		    {reinterpret_cast<deluge::dsp::fixed::Buffer::element_type*>(out.data() + done), static_cast<size_t>(n)},
		    analog::Output::REPLACE, scratch);
		done += n;
	}
	std::vector<float> samples(wanted);
	for (int k = 0; k < wanted; k++) {
		samples[k] = static_cast<float>(out[skip + k]) * 0x1p-30f;
	}
	return samples;
}

} // namespace

int main(int argc, char** argv) {
	const int period = argc > 1 ? std::atoi(argv[1]) : 256;
	const int periods = argc > 2 ? std::atoi(argv[2]) : 3;
	if (period < 8 || periods < 1) {
		std::fprintf(stderr, "usage: %s [samples per period] [periods] < jobs\n", argv[0]);
		return 2;
	}
	std::string line;
	while (std::getline(std::cin, line)) {
		if (line.empty() || line[0] == '#') {
			continue;
		}
		std::istringstream fields{line};
		std::string name;
		std::string model_name;
		std::string warp_name;
		BlockParams oscillator{};
		BlockParams warper{};
		float values[7];
		fields >> name >> model_name >> values[0] >> values[1] >> values[2] >> warp_name >> values[3] >> values[4]
		    >> values[5] >> values[6];
		Model model{};
		WarpType type{};
		if (!fields || !parse_model(model_name, model) || !parse_warp(warp_name, type)) {
			std::fprintf(stderr, "can't read job: %s\n", line.c_str());
			return 1;
		}
		oscillator = {.timbre = held(values[0]), .colour = held(values[1]), .shape = held(values[2])};
		warper = {.timbre = held(values[6]), .colour = held(values[4]), .shape = held(values[5])};
		const std::vector<float> samples = render(model, oscillator, type, values[3], warper, period, periods);
		std::printf("%s", name.c_str());
		for (const float sample : samples) {
			std::printf(" %.6f", sample);
		}
		std::printf("\n");
	}
	return 0;
}
