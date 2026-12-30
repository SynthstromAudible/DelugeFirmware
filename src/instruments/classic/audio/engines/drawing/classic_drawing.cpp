/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "instruments/classic/audio/engines/drawing/classic_drawing.h"

import deluge.instruments.classic.audio.controls;
import deluge.instruments.classic.audio.backend;
#include "instruments/classic/audio/sources/va/va_shapes.h"
import deluge.instruments.classic.audio.sources;
#include "modulation/params/param.h"
#include "plugin/types/engine_drawing.h"
#include "plugin/types/engine_view.h"

import std.compat;
import deluge.base.numeric.fixed_point;
import deluge.dsp.core;
import deluge.dsp.fixed.dx7;
import deluge.synth.source;
import deluge.instruments.classic.types;

namespace deluge::synth::drawing {

namespace {

namespace params = modulation::params;
namespace dx7 = dsp::fixed::dx7;

/// The samples a render takes at once: a cycle longer than this renders in pieces, the phase carried.
constexpr std::size_t kChunk = 128;

/// A param by id as the matrix's int32 (NaN and missing as @p otherwise).
int32_t word_of(std::span<const float> params, std::size_t id, int32_t otherwise = 0) {
	if (id >= params.size() || std::isnan(params[id])) {
		return otherwise;
	}
	return static_cast<int32_t>(std::clamp(static_cast<double>(params[id]), -0x1p31, 0x1p31 - 1.));
}

/// Whether @p type has a cycle the drawing renders.
bool drawn(instruments::classic::types::OscType type) {
	return va_shape::is_virtual_analog(type) || type == instruments::classic::types::OscType::Supersaw;
}

/// @p type 's raw cycle at @p pulse_width, @p n samples long, handed to @p each a piece at a time as floats about
/// ±1 (unscaled), with the piece's first sample's index.
template <class F>
void render(instruments::classic::types::OscType type, uint32_t pulse_width, std::size_t n, const F& each) {
	const instruments::classic::types::OscType wave =
	    type == instruments::classic::types::OscType::Supersaw ? instruments::classic::types::OscType::Saw : type;
	// Words in, as the sources take them: one cycle in n samples is 2^32 / n a sample, and the wave's zero-crossing
	// phase is the slot's word (initial_phase_for_zero)
	const auto increment = dsp::UQ<32>::from_raw(static_cast<uint32_t>(0x1p32 / static_cast<double>(n)));
	const auto start = dsp::UQ<32>::from_raw(va_shape::initial_phase_for_zero(wave));
	instruments::classic::audio::sources::VirtualAnalogSource source{va_shape::wave_for(wave),
	                                                                 dsp::Phasor{start, increment}};
	// The ring-mod engine's raw render: no amplitude, no sync, no retrigger
	const instruments::classic::audio::backend::BlockControls controls =
	    instruments::classic::audio::controls::make_block_controls(dsp::Q<31>{}, dsp::Q<31>{}, pulse_width,
		                                                           /*apply_amplitude=*/false, /*do_osc_sync=*/false,
		                                                           dsp::UQ<32>{}, dsp::UQ<32>{}, 0, 0);
	std::array<dsp::Q<31>, kChunk> block{};
	std::array<dsp::Q<31>, kChunk> scratch{};
	std::array<float, kChunk> piece{};
	for (std::size_t at = 0; at < n; at += kChunk) {
		const std::size_t count = std::min(kChunk, n - at);
		const std::span<dsp::Q<31>> raw{block.data(), count};
		std::ranges::fill(raw, dsp::Q<31>{});
		source.render_into(controls, increment, raw, std::span{scratch.data(), count});
		for (std::size_t i = 0; i < count; ++i) {
			piece[i] = base::numeric::to_float(raw[i]);
		}
		each(at, std::span<const float>{piece.data(), count});
	}
}

/// @p out scaled to peak 1 (left as it is when silent).
void scale_to_one(std::span<float> out) {
	float peak = 0.f;
	for (const float x : out) {
		peak = std::max(peak, std::abs(x));
	}
	if (peak > 0.f) {
#pragma clang loop vectorize(disable) interleave(disable) // a drawing's cycle, once a redraw: nothing to gain
		for (float& x : out) {
			x /= peak;
		}
	}
}

/// Source @p source 's pulse width from its phase-width param.
uint32_t pulse_width_of(std::span<const float> params, uint8_t source) {
	return instruments::classic::audio::controls::pulse_width_from(
	    word_of(params, params::LOCAL_OSC_A_PHASE_WIDTH + std::min<std::size_t>(source, 1)));
}

/// A value 0..1 from @p values at @p i (NaN and missing as @p otherwise).
float unit_at(std::span<const float> values, std::size_t i, float otherwise) {
	const float v = i < values.size() && !std::isnan(values[i]) ? values[i] : otherwise;
	return std::clamp(v, 0.f, 1.f);
}

/// The bus @p flags names by @p one and @p two: 1, 2, or 0 for none (the output, for a write).
std::size_t bus_of(uint8_t flags, dx7::Flag one, dx7::Flag two) {
	if (dx7::has(flags, one)) {
		return 1;
	}
	return dx7::has(flags, two) ? 2 : 0;
}

} // namespace

void source_cycle(instruments::classic::types::OscType type, std::span<const float> params, uint8_t source,
                  std::span<float> out) {
	if (!drawn(type)) {
		std::ranges::fill(out, std::numeric_limits<float>::quiet_NaN());
		return;
	}
	render(type, pulse_width_of(params, source), out.size(),
	       [&](std::size_t at, std::span<const float> piece) { std::ranges::copy(piece, out.subspan(at).begin()); });
	scale_to_one(out);
}

void ring_cycle(instruments::classic::types::OscType a, instruments::classic::types::OscType b,
                std::span<const float> params, std::span<float> out) {
	if (!drawn(a) || !drawn(b)) {
		std::ranges::fill(out, std::numeric_limits<float>::quiet_NaN());
		return;
	}
	render(a, pulse_width_of(params, 0), out.size(),
	       [&](std::size_t at, std::span<const float> piece) { std::ranges::copy(piece, out.subspan(at).begin()); });
	render(b, pulse_width_of(params, 1), out.size(), [&](std::size_t at, std::span<const float> piece) {
#pragma clang loop vectorize(disable) interleave(disable) // a drawing's cycle, once a redraw: nothing to gain
		for (std::size_t i = 0; i < piece.size(); ++i) {
			out[at + i] *= piece[i];
		}
	});
	scale_to_one(out);
}

void fm_boxes(std::span<const float> params, std::span<const float> extra, std::array<OpBoxLevel, 4>& out) {
	constexpr std::array<std::size_t, 4> kVolume{params::LOCAL_MODULATOR_0_VOLUME, params::LOCAL_MODULATOR_1_VOLUME,
	                                             params::LOCAL_OSC_A_VOLUME, params::LOCAL_OSC_B_VOLUME};
	for (std::size_t k = 0; k < out.size(); ++k) {
		const float volume = static_cast<float>(word_of(params, kVolume[k])) * 0x1p-31f;
		out[k] = {.level = std::clamp(volume * unit_at(extra, k, 1.f), 0.f, 1.f), .carrier = k >= 2};
	}
}

void dx7_boxes(uint8_t algorithm, std::span<const float> extra, std::array<OpBoxLevel, 6>& out,
               std::array<DxLink, 8>& links, uint8_t& link_count, int8_t& feedback) {
	const auto& routing = dx7::kAlgorithms[std::min<std::size_t>(algorithm, dx7::kAlgorithms.size() - 1)];
	link_count = 0;
	feedback = -1;
	// Walk the ops as the engine does, op 6 first: each reads its input bus (a link from each op on it), then sets or
	// adds to its output bus, or the output (a carrier)
	std::array<uint8_t, 3> bus{}; // a bit per op on bus one and two (index 0 unused: the output)
	for (std::size_t i = 0; i < routing.size(); ++i) {
		const uint8_t flags = routing[i];
		const auto op = static_cast<uint8_t>(routing.size() - 1 - i); // op 6 is index 0 in the table
		const std::size_t in = bus_of(flags, dx7::Flag::IN_BUS_ONE, dx7::Flag::IN_BUS_TWO);
		for (uint8_t from = 0; in != 0 && from < 6; ++from) {
			if ((bus[in] & (1U << from)) != 0 && link_count < links.size()) {
				links[link_count++] = {.from = from, .to = op};
			}
		}
		const std::size_t to = bus_of(flags, dx7::Flag::OUT_BUS_ONE, dx7::Flag::OUT_BUS_TWO);
		if (to != 0) {
			const auto mine = static_cast<uint8_t>(1U << op);
			bus[to] = dx7::has(flags, dx7::Flag::OUT_BUS_ADD) ? static_cast<uint8_t>(bus[to] | mine) : mine;
		}
		if (dx7::has(flags, dx7::Flag::FB_IN)) {
			feedback = static_cast<int8_t>(op);
		}
		out[op] = {.level = unit_at(extra, op, 0.f), .carrier = to == 0};
	}
}

plugin::DrawingKind overview_for(plugin::EngineKind kind) {
	using plugin::DrawingKind;
	using plugin::EngineKind;
	switch (kind) {
	case EngineKind::Subtractive:
		return DrawingKind::CyclePair;
	case EngineKind::Ringmod:
		return DrawingKind::Cycle;
	case EngineKind::Fm:
	case EngineKind::Dx7:
		return DrawingKind::OpBoxes;
	case EngineKind::Sample:
		return DrawingKind::Sample;
	case EngineKind::Wavetable:
		return DrawingKind::Table;
	default:
		return DrawingKind::None;
	}
}

plugin::DrawingKind drawing_for(plugin::EngineKind kind, uint32_t param_id) {
	using plugin::DrawingKind;
	using plugin::EngineKind;
	const bool pulse_width = param_id == params::LOCAL_OSC_A_PHASE_WIDTH || param_id == params::LOCAL_OSC_B_PHASE_WIDTH;
	const bool wave_index = param_id == params::LOCAL_OSC_A_WAVE_INDEX || param_id == params::LOCAL_OSC_B_WAVE_INDEX;
	if ((kind == EngineKind::Subtractive || kind == EngineKind::Ringmod) && pulse_width) {
		return DrawingKind::TurnedCycle;
	}
	if (kind == EngineKind::Wavetable && wave_index) {
		return DrawingKind::TurnedTable;
	}
	return DrawingKind::None;
}

uint8_t turned_source(uint32_t param_id) {
	return param_id == params::LOCAL_OSC_B_PHASE_WIDTH || param_id == params::LOCAL_OSC_B_WAVE_INDEX ? 1 : 0;
}

float table_position(std::span<const float> params, uint8_t source) {
	const std::size_t index = params::LOCAL_OSC_A_WAVE_INDEX + std::min<std::size_t>(source, 1);
	const float word = index < params.size() && !std::isnan(params[index]) ? params[index] : 0.0F;
	return std::clamp((word * 0x1p-32F) + 0.5F, 0.0F, 1.0F);
}

} // namespace deluge::synth::drawing
