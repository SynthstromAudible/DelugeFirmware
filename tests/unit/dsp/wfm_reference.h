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

#pragma once

// The Wavetable FM voice's scalar reference, for the specs: one voice, sample by sample, operators in index order,
// each send's timing taken from the grid's rule directly (a lower source's current sample, a higher one's previous, a
// self send the average of its last two), not from the stage's schedule. The stage must match it bit for bit.

#include "dsp/core/sample.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/warp/warp_osc.h"
#include "dsp/float/wavetable/read.h"
#include "dsp/float/wavetable/table.h"
#include "synth/pool/wfm_kernels.h"
#include "synth/pool/wfm_topology.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace wfm_test {

namespace sfp = deluge::synth::fp;
namespace wt = deluge::dsp::fp::wavetable;
using deluge::dsp::f32;

/// One operator of the reference voice.
struct RefOp {
	bool on = false;
	bool sine = true;                ///< SINE (the saw set's last band); else WAVETABLE.
	const wt::View* table = nullptr; ///< WAVETABLE: its table; null is silence.
	std::size_t band = 0;            ///< WAVETABLE: the table band read.
	uint32_t inc = 0;                ///< Phase step a render sample.
	f32 position = 0.f;              ///< Frame position before modulation.
	f32 out = 0.f;                   ///< Output level.
	f32 mod = 0.f;                   ///< Mod amount.
	std::vector<f32> env;            ///< Envelope a render sample; empty is 1 throughout.
};

/// The reference voice: its operators and grid.
struct RefVoice {
	std::array<RefOp, sfp::kWfmOps> ops{};
	sfp::CellMask phase_cells{};
	sfp::CellMask position_cells{};
	std::array<std::array<f32, sfp::kWfmOps>, sfp::kWfmOps> phase_depth{};    ///< [from][to], 0 to 1.
	std::array<std::array<f32, sfp::kWfmOps>, sfp::kWfmOps> position_depth{}; ///< [from][to], −1 to 1.
};

/// Operator @p op 's read at @p phase and frame position @p y.
[[nodiscard]] inline f32 read_op(const RefOp& op, uint32_t phase, f32 y) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	if (op.sine) {
		return sfp::wfm::sine_read<f32>(phase);
	}
	if (op.table == nullptr) {
		return 0.f;
	}
	const wt::View& t = *op.table;
	return wt::read_flat<f32>(reinterpret_cast<const std::byte*>(t.samples),
	                          static_cast<uint32_t>(2 * wt::band_offset(t.frames, op.band)),
	                          deluge::dsp::fp::band_bits(op.band), static_cast<f32>(2 * wt::row_samples(op.band)),
	                          wt::stored_frames(t.frames), phase, y)
	       * t.gain[op.band];
}

/// @p v 's mix at the render rate for @p samples samples: Σ s·output over the active operators, in index order.
[[nodiscard]] inline std::vector<f32> render_reference(const RefVoice& v, std::size_t samples) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	std::array<bool, sfp::kWfmOps> on{};
	for (std::size_t k = 0; k < sfp::kWfmOps; ++k) {
		on[k] = v.ops[k].on;
	}
	const sfp::WfmTopology t = sfp::compile_topology(on, v.phase_cells, v.position_cells);
	std::array<uint32_t, sfp::kWfmOps> phase{};
	std::array<f32, sfp::kWfmOps> level{};  // s, latest
	std::array<f32, sfp::kWfmOps> before{}; // s, one older
	std::vector<f32> mix(samples, 0.f);
	for (std::size_t n = 0; n < samples; ++n) {
		f32 sum = 0.f;
		for (std::size_t k = 0; k < sfp::kWfmOps; ++k) {
			if (!t.active[k]) {
				continue;
			}
			const RefOp& op = v.ops[k];
			f32 pm = 0.f;
			f32 pp = 0.f;
			for (std::size_t q = 0; q < t.input_count[k]; ++q) {
				const sfp::WfmInput& in = t.inputs[k][q];
				// level[from] is this sample's when from < k (already rendered), the last sample's otherwise
				const f32 s = in.self ? sfp::wfm::self_level(level[in.from], before[in.from]) : level[in.from];
				const f32 send = s * v.ops[in.from].mod;
				if (in.phase) {
					pm = pm + (sfp::wfm::phase_depth(v.phase_depth[in.from][k]) * send);
				}
				if (in.position) {
					pp = pp + (v.position_depth[in.from][k] * send);
				}
			}
			const f32 y = sfp::wfm::clamp_position(op.position + pp);
			const f32 raw = read_op(op, phase[k] + sfp::wfm::phase_offset(pm), y);
			const f32 e = op.env.empty() ? 1.f : op.env[n];
			before[k] = level[k];
			level[k] = raw * e;
			phase[k] += op.inc;
			sum = sum + (level[k] * op.out);
		}
		mix[n] = sum;
	}
	return mix;
}

/// @p render (2×) through warp's half-band decimator, from rest.
[[nodiscard]] inline std::vector<f32> decimated(std::span<const f32> render) {
	deluge::dsp::fp::warp::DecimatorStateT<f32> state{};
	std::vector<f32> out(render.size() / 2);
	deluge::dsp::fp::warp::decimate<f32>(state, render, out);
	return out;
}

} // namespace wfm_test
