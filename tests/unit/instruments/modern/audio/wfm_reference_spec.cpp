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

// The Wavetable FM operator arithmetic and the scalar reference built on it: a phase offset in cycles, a phase depth's
// index (two cycles per unit send at depth 1), a send's timing (a lower operator's current sample, a higher one's
// previous, a self send the average of its last two), and the frame position clamped to the table.

import deluge.instruments.modern.audio.pool;

#include "wfm_reference.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "fp_wavetable_tables.h"

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.fp.osc;

using namespace wfm_test;
namespace wfm = deluge::instruments::modern::audio::pool::wfm;

namespace {

[[nodiscard]] uint32_t bits_of(f32 x) {
	return std::bit_cast<uint32_t>(x);
}

constexpr uint32_t kInc0 = 0x01234567U; ///< A carrier's phase step.
constexpr uint32_t kInc1 = 0x02D82D82U; ///< A modulator's.

/// A SINE operator heard at @p out, sending at @p mod.
[[nodiscard]] RefOp sine_op(uint32_t inc, f32 out, f32 mod) {
	return RefOp{.on = true, .sine = true, .inc = inc, .out = out, .mod = mod};
}

} // namespace

// clang-format off
describe wfm_reference_spec_body("Wavetable FM reference", ${
	before_all([] { deluge::dsp::fp::build_saw_bands(); });

	it("offsets a phase by cycles: half a cycle is half the phase circle, whole cycles wrap", _ {
		expect(wfm::phase_offset(0.5f)).to_equal(0x80000000U);
		expect(wfm::phase_offset(2.25f)).to_equal(0x40000000U);
		expect(wfm::phase_offset(-0.25f)).to_equal(0xC0000000U);
		expect(wfm::phase_offset(std::bit_cast<f32>(0x7FC00000U))).to_equal(0U);
	});

	it("gives two cycles of phase per unit send at depth 1, and none at depth 0", _ {
		expect(wfm::phase_depth(1.f)).to_equal(2.f);
		expect(wfm::phase_depth(0.f)).to_equal(0.f);
		expect(wfm::phase_depth(0.5f)).to_equal(0.5f);
	});

	it("renders one SINE operator with no inputs as the saw set's last band, rescaled, times its output", _ {
		RefVoice v;
		v.ops[0] = sine_op(kInc0, 0.5f, 0.f);
		const std::vector<f32> got = render_reference(v, 64);
		uint32_t phase = 0;
		for (std::size_t n = 0; n < got.size(); ++n) {
			expect(bits_of(got[n])).to_equal(bits_of(0.f + ((wfm::sine_read<f32>(phase) * 1.f) * 0.5f)));
			phase += kInc0;
		}
	});

	it("adds a constant send's phase offset to its carrier: depth 1 is two cycles per unit", _ {
		const wavetable_tables::Table ramp = wavetable_tables::ramp_frames(2);
		RefVoice v;
		// Operator 0 reads a constant (the ramp table's last frame) and sends it into operator 1
		v.ops[0] = RefOp{.on = true, .sine = false, .table = &ramp.view, .band = 0, .position = 1.f, .mod = 0.5f};
		v.ops[1] = sine_op(kInc0, 1.f, 0.f);
		v.phase_cells[0][1] = true;
		v.phase_depth[0][1] = 1.f;
		const f32 level = read_op(v.ops[0], 0, 1.f);
		const f32 send = level * 0.5f;
		const std::vector<f32> got = render_reference(v, 32);
		uint32_t phase = 0;
		for (std::size_t n = 0; n < got.size(); ++n) {
			const f32 carrier = wfm::sine_read<f32>(phase + wfm::phase_offset(2.f * send));
			expect(bits_of(got[n])).to_equal(bits_of(0.f + (level * 0.f) + (carrier * 1.f)));
			phase += kInc0;
		}
	});

	it("reads a lower operator's current sample and a higher operator's previous one", _ {
		// The source's own samples: it has no inputs
		std::vector<f32> src(16);
		uint32_t sp = 0;
		for (f32& s : src) {
			s = wfm::sine_read<f32>(sp);
			sp += kInc1;
		}
		const auto carrier_from = [&](bool source_is_higher) {
			RefVoice v;
			const std::size_t s = source_is_higher ? 1 : 0;
			const std::size_t c = source_is_higher ? 0 : 1;
			v.ops[s] = sine_op(kInc1, 0.f, 1.f);
			v.ops[c] = sine_op(kInc0, 1.f, 0.f);
			v.phase_cells[s][c] = true;
			v.phase_depth[s][c] = 0.5f;
			return render_reference(v, src.size());
		};
		const std::vector<f32> current = carrier_from(false);
		const std::vector<f32> previous = carrier_from(true);
		uint32_t phase = 0;
		for (std::size_t n = 0; n < src.size(); ++n) {
			const f32 now = wfm::sine_read<f32>(phase + wfm::phase_offset(0.5f * src[n]));
			const f32 last = wfm::sine_read<f32>(phase + wfm::phase_offset(0.5f * (n > 0 ? src[n - 1] : 0.f)));
			expect(bits_of(current[n])).to_equal(bits_of((0.f + (src[n] * 0.f)) + now));
			expect(bits_of(previous[n])).to_equal(bits_of((0.f + last) + (src[n] * 0.f)));
			phase += kInc0;
		}
	});

	it("averages a self send's last two samples", _ {
		RefVoice v;
		v.ops[0] = sine_op(kInc0, 1.f, 0.75f);
		v.phase_cells[0][0] = true;
		v.phase_depth[0][0] = 0.8f;
		const std::vector<f32> got = render_reference(v, 32);
		f32 last = 0.f;
		f32 before = 0.f;
		uint32_t phase = 0;
		for (std::size_t n = 0; n < got.size(); ++n) {
			const f32 send = ((last + before) * 0.5f) * 0.75f;
			const f32 s = wfm::sine_read<f32>(phase + wfm::phase_offset(wfm::phase_depth(0.8f) * send));
			expect(bits_of(got[n])).to_equal(bits_of(0.f + s));
			before = last;
			last = s;
			phase += kInc0;
		}
	});

	it("clamps the position to the table's frames", _ {
		const wavetable_tables::Table ramp = wavetable_tables::ramp_frames(2);
		RefVoice v;
		v.ops[0] = RefOp{.on = true, .sine = false, .table = &ramp.view, .band = 0, .position = 1.f, .mod = 1.f};
		v.ops[1] = RefOp{.on = true, .sine = false, .table = &ramp.view, .band = 0, .position = 0.9f, .out = 1.f};
		v.position_cells[0][1] = true;
		v.position_depth[0][1] = 1.f;
		const std::vector<f32> got = render_reference(v, 8);
		const f32 top = read_op(v.ops[1], 0, 1.f);
		for (const f32 x : got) {
			expect(bits_of(x)).to_equal(bits_of(0.f + top));
		}
	});
});
// clang-format on
DELUGE_SPEC(wfm_reference_spec, wfm_reference_spec_body)
