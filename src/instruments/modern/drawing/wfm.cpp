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

module;

#include "plugin/types/engine_drawing.h"

module deluge.instruments.modern.drawing;

import std.compat;
import deluge.dsp.fp.wavetable;
import deluge.instruments.modern.audio.pool;
import deluge.instruments.modern.audio.rows;

namespace deluge::instruments::modern::drawing {

namespace {

using instruments::modern::audio::pool::kWfmOps;
using instruments::modern::audio::pool::WfmOpSound;
using instruments::modern::audio::pool::WfmShape;

/// The band a drawing reads a table at: 64 harmonics, more than 128 columns show.
constexpr std::size_t kBand = 4;

/// A value by id, NaN and missing as @p otherwise.
float value_at(std::span<const float> values, std::size_t id, float otherwise) {
	return id < values.size() && !std::isnan(values[id]) ? values[id] : otherwise;
}

/// Operator @p k 's pitch over the note's: its snapped ratio, fine and detune; a fixed operator at the note's.
float ratio_of(const WfmOpSound& op, std::span<const float> values, std::size_t k) {
	const auto at = [&](modern::audio::rows::WfmOpParam p, float otherwise) {
		return value_at(values, modern::audio::rows::wfm_op_param(k, p), otherwise);
	};
	const float detune = std::clamp(at(modern::audio::rows::WfmOpParam::Detune, 0.f), -50.f, 50.f);
	float r = 1.f;
	if (!op.fixed) {
		r = modern::audio::rows::detail::snapped_ratio(at(modern::audio::rows::WfmOpParam::Coarse, 1.f))
		    * std::exp2(std::clamp(at(modern::audio::rows::WfmOpParam::Fine, 0.f), -1.f, 1.f) / 12.f);
	}
	return r * std::exp2(detune / 1200.f);
}

/// Operator @p op 's read at phase @p p: a sine, or its table at @p position (silence without one).
float op_read(const WfmOpSound& op, uint32_t p, float position) {
	if (op.shape == WfmShape::Sine) {
		return instruments::modern::audio::pool::wfm::sine_read<float>(p);
	}
	if (op.table == nullptr) {
		return 0.f;
	}
	const auto q15 = dsp::fp::wavetable::read_view<float>(
	    *op.table, kBand, p, instruments::modern::audio::pool::wfm::clamp_position(position));
	return q15 * 0x1p-15f * op.table->gain[kBand];
}

/// Phase @p i of @p n samples of a cycle at @p ratio cycles per note cycle.
uint32_t phase_at(std::size_t i, std::size_t n, float ratio) {
	const float cycles = static_cast<float>(i) * ratio / static_cast<float>(n);
	return static_cast<uint32_t>(static_cast<uint64_t>((cycles - std::floor(cycles)) * 0x1p32f));
}

/// Operator @p to 's cycle into @p out, its sends from each operator in @p sends.
void op_cycle(const modern::audio::rows::WfmRow::Sound& sound, std::span<const float> values, std::size_t to,
              const std::array<bool, kWfmOps>& sends, std::span<float> out) {
	const std::size_t n = out.size();
	std::array<float, kWfmOps> ratio{};
	std::array<float, kWfmOps> position{};
	std::array<float, kWfmOps> mod{};
	std::array<float, kWfmOps> index{};
	for (std::size_t k = 0; k < kWfmOps; ++k) {
		ratio[k] = ratio_of(sound.ops[k], values, k);
		position[k] =
		    value_at(values, modern::audio::rows::wfm_op_param(k, modern::audio::rows::WfmOpParam::Position), 0.f);
		mod[k] = std::clamp(
		    value_at(values, modern::audio::rows::wfm_op_param(k, modern::audio::rows::WfmOpParam::Mod), 0.f), 0.f,
		    1.f);
		const float depth =
		    std::clamp(value_at(values, modern::audio::rows::kWfmPhaseDepthBase + (kWfmOps * k) + to, 0.f), 0.f, 1.f);
		index[k] = instruments::modern::audio::pool::wfm::phase_depth(depth);
	}
	float last = 0.f;
	float before = 0.f;
	for (std::size_t i = 0; i < n; ++i) {
		float cycles = 0.f; // the phase offset the sends add
		for (std::size_t k = 0; k < kWfmOps; ++k) {
			if (!sends[k]) {
				continue;
			}
			// A send to itself is the operator's own last two; another's is that operator, read alone
			const float s = k == to ? instruments::modern::audio::pool::wfm::self_level(last, before)
			                        : op_read(sound.ops[k], phase_at(i, n, ratio[k]), position[k]);
			cycles += s * mod[k] * index[k];
		}
		const float y = op_read(sound.ops[to],
		                        phase_at(i, n, ratio[to]) + instruments::modern::audio::pool::wfm::phase_offset(cycles),
		                        position[to]);
		out[i] = y;
		before = last;
		last = y;
	}
}

} // namespace

void wfm_grid(std::span<const float> values, std::array<float, 36>& depth, std::array<float, 6>& output,
              uint8_t& carriers) {
#pragma clang loop vectorize(disable) interleave(disable) // 36 values, once a redraw: nothing to gain
	for (std::size_t i = 0; i < depth.size(); ++i) {
		depth[i] = std::clamp(value_at(values, modern::audio::rows::kWfmPhaseDepthBase + i, 0.f), 0.f, 1.f);
	}
	carriers = 0;
	for (std::size_t k = 0; k < output.size(); ++k) {
		output[k] = std::clamp(
		    value_at(values, modern::audio::rows::wfm_op_param(k, modern::audio::rows::WfmOpParam::Output), 0.f), 0.f,
		    1.f);
		if (output[k] > 0.f) {
			carriers = static_cast<uint8_t>(carriers | (1U << k));
		}
	}
}

void wfm_edge_cycles(const modern::audio::rows::WfmRow::Sound& sound, std::span<const float> values, uint8_t from,
                     uint8_t to, std::span<float> with, std::span<float> without) {
	const std::size_t t = std::min<std::size_t>(to, kWfmOps - 1);
	const std::size_t f = std::min<std::size_t>(from, kWfmOps - 1);
	if (!sound.ops[t].on) {
		std::ranges::fill(with, 0.f);
		std::ranges::fill(without, 0.f);
		return;
	}
	std::array<bool, kWfmOps> sends{};
	for (std::size_t k = 0; k < kWfmOps; ++k) {
		sends[k] = sound.phase_cells[k][t] && sound.ops[k].on;
	}
	op_cycle(sound, values, t, sends, with);
	sends[f] = false;
	op_cycle(sound, values, t, sends, without);
}

plugin::DrawingKind wfm_overview() {
	return plugin::DrawingKind::OpGrid;
}

plugin::DrawingKind wfm_drawing_for(uint32_t param_id) {
	constexpr uint32_t kEdges = 36;
	if (param_id < modern::audio::rows::kWfmPhaseDepthBase) {
		return param_id % modern::audio::rows::kWfmOpParams
		               == std::to_underlying(modern::audio::rows::WfmOpParam::Position)
		           ? plugin::DrawingKind::TurnedTable
				   : plugin::DrawingKind::None;
	}
	if (param_id < modern::audio::rows::kWfmPhaseDepthBase + kEdges) {
		return plugin::DrawingKind::TurnedCycle;
	}
	if (param_id < modern::audio::rows::kWfmPositionDepthBase + kEdges) {
		return plugin::DrawingKind::TurnedSignedDepth;
	}
	return plugin::DrawingKind::None;
}

} // namespace deluge::instruments::modern::drawing
