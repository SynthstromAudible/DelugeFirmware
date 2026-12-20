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

// Pins the *stateful* contract the DSP library oscillators gained: phase persists across blocks, and per-block
// param updates (configure) are bit-identical to constructing a fresh oscillator. This is the
// foundation the persistent voice model relies on; the band reselected by configure is the key hazard.
// Run on x86 (SIMDe) + ARM/QEMU via CTest.

#include "dsp/core/buffer_view.h"
#include "dsp/core/fixed_point_names.h"
#include "dsp/core/phasor.h"
#include "dsp/fixed/bandlimited/saw.h"
#include "dsp/fixed/bandlimited/square.h"
#include "dsp/fixed/bandlimited/table.h"
#include "dsp/fixed/osc/band_limited_table_oscillator.h"
#include "dsp/fixed/osc/crude_oscillators.h"
#include "dsp/fixed/osc/pulse_oscillator.h"
#include "dsp/fixed/osc/table_oscillator.h"
#include "oscillator_kernels.h"
#include "phase_words.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "support/spec_main.h"
#include <cppspec.hpp>

namespace {
using deluge::dsp::Phasor;
using deluge::dsp::UQ;
using deluge::dsp::fixed::BandLimitedTableOscillator;
using deluge::dsp::fixed::CrudeSaw;
using deluge::dsp::fixed::PulseOscillator;
using deluge::dsp::fixed::saw_bandlimited_table;
using deluge::dsp::fixed::square_bandlimited_table;
using deluge::dsp::fixed::Table;
using deluge::dsp::fixed::TableOscillator;
using oscillator_kernels::at_phase;
using oscillator_kernels::next;

constexpr std::size_t kN = 16; // a render block

/// The saw's band-limited oscillator at @p increment, its band selected for it.
BandLimitedTableOscillator::Settings band_limited(uint32_t increment) {
	return {.bands = &saw_bandlimited_table(), .increment = uq(increment), .selection_increment = uq(increment)};
}

template <typename Osc>
std::array<int32_t, kN> block(Osc& osc) {
	std::array<int32_t, kN> out{};
	osc.render_block(deluge::dsp::typed_view(std::span{out}));
	return out;
}
} // namespace

// clang-format off
describe stateful_oscillator("the DSP library stateful oscillators", ${
	constexpr int32_t kMag = 2;
	constexpr uint32_t kInc = 0x08000000u;
	constexpr uint32_t kInc2 = 0x01000000u;

	context("TableOscillator", _ {
		it("persisting across two blocks equals reseeding a fresh oscillator", _ {
			std::array<int16_t, 8> table{0, 1000, 2000, 3000, 4000, 5000, 6000, 7000};
			const TableOscillator::Settings settings{.table = Table{table, kMag}, .increment = uq(kInc)};
			auto persistent = at_phase<TableOscillator>(settings, uq(0u));
			block(persistent);                       // block 1
			auto cont = block(persistent);           // block 2 (continues)

			auto first = at_phase<TableOscillator>(settings, uq(0u));
			block(first);
			auto reseeded = at_phase<TableOscillator>(settings, first.state().phase);
			expect(cont).to_equal(block(reseeded));
		});

		it("configure at a new increment then render equals a fresh oscillator at it and the phase", _ {
			std::array<int16_t, 8> table{0, 1000, 2000, 3000, 4000, 5000, 6000, 7000};
			auto a = at_phase<TableOscillator>({.table = Table{table, kMag}, .increment = uq(kInc)}, uq(0u));
			block(a);
			a.configure({.table = Table{table, kMag}, .increment = uq(kInc2)});
			auto got = block(a);

			auto b = at_phase<TableOscillator>({.table = Table{table, kMag}, .increment = uq(kInc)}, uq(0u));
			block(b);
			auto fresh = at_phase<TableOscillator>({.table = Table{table, kMag}, .increment = uq(kInc2)}, b.state().phase);
			expect(got).to_equal(block(fresh));
		});

		it("configure with a new table swaps the band, keeping the phase", _ {
			std::array<int16_t, 8> tableA{0, 1000, 2000, 3000, 4000, 5000, 6000, 7000};
			std::array<int16_t, 8> tableB{7000, 6000, 5000, 4000, 3000, 2000, 1000, 0};
			auto a = at_phase<TableOscillator>({.table = Table{tableA, kMag}, .increment = uq(kInc)}, uq(0u));
			block(a);
			a.configure({.table = Table{tableB, kMag}, .increment = uq(kInc)});
			auto got = block(a);

			auto b = at_phase<TableOscillator>({.table = Table{tableA, kMag}, .increment = uq(kInc)}, uq(0u));
			block(b);
			auto fresh = at_phase<TableOscillator>({.table = Table{tableB, kMag}, .increment = uq(kInc)}, b.state().phase);
			expect(got).to_equal(block(fresh));
		});
	});

	// The primary hazard: a band-limited oscillator must re-select its band when the pitch changes, and that must
	// be bit-identical to constructing fresh at the new pitch. Two widely different increments pick different bands.
	context("BandLimitedTableOscillator", _ {
		it("configure at a new pitch re-selects the band, equalling a fresh oscillator at it", _ {
			constexpr uint32_t kLow = 0x00200000u;
			constexpr uint32_t kHigh = 0x30000000u;
			auto a = at_phase<BandLimitedTableOscillator>(band_limited(kLow), uq(0u));
			block(a);
			a.configure(band_limited(kHigh));
			auto got = block(a);

			auto b = at_phase<BandLimitedTableOscillator>(band_limited(kLow), uq(0u));
			block(b);
			auto fresh = at_phase<BandLimitedTableOscillator>(band_limited(kHigh), b.state().phase);
			expect(got).to_equal(block(fresh));
		});
	});

	context("PulseOscillator", _ {
		it("persisting across two blocks equals reseeding a fresh oscillator", _ {
			const PulseOscillator::Settings settings{
			    .table = square_bandlimited_table().select(kInc), .increment = uq(kInc), .phase_offset = uq(0x40000000u)};
			auto persistent = at_phase<PulseOscillator>(settings, uq(0u));
			block(persistent);
			auto cont = block(persistent);

			auto first = at_phase<PulseOscillator>(settings, uq(0u));
			block(first);
			auto reseeded = at_phase<PulseOscillator>(settings, first.state().phase);
			expect(cont).to_equal(block(reseeded));
		});
	});

	// A block that is not a lane multiple ends with one more whole vector step, as the deleted Generator mixin did: seven
	// samples are two vectors, so the phase stands eight increments on.
	context("a partial block", _ {
		it("advances a whole vector on a partial block", _ {
			std::array<int16_t, 8> table{0, 1000, 2000, 3000, 4000, 5000, 6000, 7000};
			auto table_osc = at_phase<TableOscillator>({.table = Table{table, kMag}, .increment = uq(kInc2)}, uq(0u));
			auto band_osc = at_phase<BandLimitedTableOscillator>(band_limited(kInc2), uq(0u));
			auto pulse_osc = at_phase<PulseOscillator>(
			    {.table = square_bandlimited_table().select(kInc2), .increment = uq(kInc2), .phase_offset = uq(0u)},
			    uq(0u));
			next<7>(table_osc);
			next<7>(band_osc);
			next<7>(pulse_osc);
			expect(table_osc.state().phase.raw()).to_equal(8 * kInc2);
			expect(band_osc.state().phase.raw()).to_equal(8 * kInc2);
			expect(pulse_osc.state().phase.raw()).to_equal(8 * kInc2);
		});
	});

	context("CrudeSaw", _ {
		it("set_increment then render equals a fresh oscillator at the new increment + phase", _ {
			CrudeSaw a{Phasor{UQ<32>::from_raw(0u), UQ<32>::from_raw(kInc)}};
			block(a);
			a.set_increment(UQ<32>::from_raw(kInc2));
			auto got = block(a);

			CrudeSaw b{Phasor{UQ<32>::from_raw(0u), UQ<32>::from_raw(kInc)}};
			block(b);
			CrudeSaw fresh{Phasor{b.phase(), UQ<32>::from_raw(kInc2)}};
			expect(got).to_equal(block(fresh));
		});
	});
});
// clang-format on

DELUGE_SPEC(stateful_oscillator_spec, stateful_oscillator)
