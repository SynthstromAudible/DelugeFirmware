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

// Behavioural spec for the L1 deluge::synth::VirtualAnalogSource, run on x86 (SIMDe) and ARM/QEMU via CTest.
// Bit-exact equivalence with the legacy renderOsc on real presets is the golden harness's job; here we pin that
// the engine composes the right DSP library oscillator and applies the right standalone scale per wave. We drive it
// with apply_amplitude=false (the raw "standalone" wave) and cross-check against the DSP library kernel built
// directly. cpu_direness is set high to force the crude (non-band-limited) arms for deterministic comparison.

#include "dsp/core/fixed_point.h"
#include "dsp/core/ramp.h"
#include "synth/sources/source.h"
#include "synth/sources/va/va_shapes.h"
#include "synth/sources/va/virtual_analog_source.h"

#include "dsp/core/buffer_view.h"
#include "dsp/core/phasor.h"
#include "dsp/fixed/bandlimited/analog_saw.h"
#include "dsp/fixed/bandlimited/band_limited_table.h"
#include "dsp/fixed/osc/band_limited_table_oscillator.h"
#include "dsp/fixed/osc/crude_oscillators.h"
#include "dsp/fixed/sync/synced_phasor.h"
#include "dsp/fixed/tables/sine_small.h"
#include "oscillator_kernels.h"
#include "util/lookuptables/lookuptables.h" // sineWaveSmall
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "support/spec_main.h"
#include <cppspec.hpp>

namespace {
using deluge::dsp::Phasor;
using deluge::dsp::Ramp;
using deluge::dsp::UQ;
using deluge::synth::BlockControls;
using deluge::synth::VirtualAnalogSource;
using Wave = deluge::synth::va_shape::Wave;

constexpr std::size_t kN = 8;

// Standalone controls (apply_amplitude=false): the engine writes the raw, scaled wave straight out. pulse_width
// is the raw modulation value (0 ⇒ no pulse); the shapes derive pulse/sync/retrigger/band-select themselves.
BlockControls standalone(int32_t cpu_direness, uint32_t pulse_width = 0, std::optional<Phasor> sync = std::nullopt) {
	return BlockControls{.amplitude = Ramp{deluge::dsp::Q<31>::from_raw(0), deluge::dsp::Q<31>::from_raw(0)},
	                     .apply_amplitude = false,
	                     .pulse_width = pulse_width,
	                     .retrigger_phase = 0,
	                     .sync = sync,
	                     .cpu_direness = cpu_direness};
}

template <typename Osc>
std::array<int32_t, kN> renderKernel(Osc osc) {
	std::array<int32_t, kN> out{};
	osc.render_block(deluge::dsp::typed_view(std::span{out}));
	return out;
}

/// The band-limited oscillator over @p bands at @p increment from @p phase, its band selected for @p increment.
std::array<int32_t, kN> renderBandLimited(const deluge::dsp::fixed::BandlimitedTable& bands, uint32_t phase,
                                          uint32_t increment) {
	using deluge::dsp::fixed::BandLimitedTableOscillator;
	auto osc = oscillator_kernels::at_phase<BandLimitedTableOscillator>(
	    {.bands = &bands, .increment = UQ<32>::from_raw(increment), .selection_increment = UQ<32>::from_raw(increment)},
	    UQ<32>::from_raw(phase));
	return oscillator_kernels::next<kN>(osc);
}

std::array<int32_t, kN> renderEngine(Wave wave, uint32_t phase, uint32_t increment, const BlockControls& controls) {
	VirtualAnalogSource engine{wave, Phasor{UQ<32>::from_raw(phase), UQ<32>::from_raw(increment)}};
	std::array<int32_t, kN> out{};
	std::array<int32_t, kN> scratch{};
	engine.render_block(controls, deluge::dsp::typed_view(std::span<int32_t>{out}),
	                    deluge::dsp::typed_view(std::span<int32_t>{scratch}));
	return out;
}
} // namespace

// clang-format off
describe vae_spec("deluge::synth::VirtualAnalogSource", ${
	constexpr uint32_t kPhase = 0x12340000u;
	constexpr uint32_t kInc = 0x02000000u; // low pitch ⇒ low table number ⇒ crude arms (with cpu_direness 7)

	it("crude SAW is the phase ramp halved (standalone)", _ {
		auto got = renderEngine(Wave::Saw, kPhase, kInc, standalone(7));
		auto raw = renderKernel(deluge::dsp::fixed::CrudeSaw{Phasor{UQ<32>::from_raw(kPhase), UQ<32>::from_raw(kInc)}});
		for (std::size_t i = 0; i < kN; ++i) {
			expect(got[i]).to_equal(raw[i] >> 1); // Standalone::Halve
		}
	});

	it("crude SQUARE is the square halved (standalone)", _ {
		auto got = renderEngine(Wave::Square, kPhase, kInc, standalone(7));
		auto raw = renderKernel(deluge::dsp::fixed::CrudeSquare{Phasor{UQ<32>::from_raw(kPhase), UQ<32>::from_raw(kInc)}, 2147483648u});
		for (std::size_t i = 0; i < kN; ++i) {
			expect(got[i]).to_equal(raw[i] >> 1); // Standalone::Halve
		}
	});

	it("crude TRIANGLE is the triangle doubled (standalone)", _ {
		auto got = renderEngine(Wave::Triangle, kPhase, kInc, standalone(7));
		auto raw = renderKernel(deluge::dsp::fixed::CrudeTriangle{Phasor{UQ<32>::from_raw(kPhase), UQ<32>::from_raw(kInc)}});
		for (std::size_t i = 0; i < kN; ++i) {
			expect(got[i]).to_equal(raw[i] << 1); // Standalone::Double
		}
	});

	it("SINE reads the sine band directly (no scale)", _ {
		static const deluge::dsp::fixed::Band kSineBand[] = {{deluge::dsp::fixed::tables::kSineSmall.data(), 8, 0xFFFFFFFFu}};
		static const deluge::dsp::fixed::BandlimitedTable kSineTable{kSineBand};
		auto got = renderEngine(Wave::Sine, kPhase, kInc, standalone(7));
		auto raw = renderBandLimited(kSineTable, kPhase, kInc);
		for (std::size_t i = 0; i < kN; ++i) {
			expect(got[i]).to_equal(raw[i]); // Standalone::Direct
		}
	});

	// kInc ⇒ table number 10. With dire CPU (10 < 7+6) the analog saw downgrades — a decision the AnalogSaw
	// shape now owns internally — to the crude *digital* saw (kHalve, no retrigger tweak); with fine CPU it
	// stays band-limited.
	it("analog SAW downgrades to the crude digital saw at dire CPU", _ {
		auto got = renderEngine(Wave::AnalogSaw, kPhase, kInc, standalone(7));
		auto raw = renderKernel(deluge::dsp::fixed::CrudeSaw{Phasor{UQ<32>::from_raw(kPhase), UQ<32>::from_raw(kInc)}});
		for (std::size_t i = 0; i < kN; ++i) {
			expect(got[i]).to_equal(raw[i] >> 1); // Standalone::Halve
		}
	});

	it("analog SAW stays band-limited when CPU is fine", _ {
		auto got = renderEngine(Wave::AnalogSaw, kPhase, kInc, standalone(0));
		auto raw = renderBandLimited(deluge::dsp::fixed::analog_saw_bandlimited_table(), kPhase, kInc);
		for (std::size_t i = 0; i < kN; ++i) {
			expect(got[i]).to_equal(raw[i]); // Standalone::Direct
		}
	});

	// Persistence: the engine owns its phase across blocks. With no real sync it advances the original-domain
	// phase by increment·numSamples per block, so a second block equals a fresh engine seeded at the advanced
	// phase — this is what lets Voice retire oscPos and hold the engine across render blocks.
	it("phase persists across blocks (== reseed each block)", _ {
		VirtualAnalogSource persistent{Wave::Saw, Phasor{UQ<32>::from_raw(kPhase), UQ<32>::from_raw(kInc)}};
		std::array<int32_t, kN> out1{};
		std::array<int32_t, kN> scratch1{};
		persistent.render_block(standalone(7), deluge::dsp::typed_view(std::span<int32_t>{out1}), deluge::dsp::typed_view(std::span<int32_t>{scratch1}));
		expect(persistent.phase().raw()).to_equal(kPhase + kInc * kN); // original-domain self-advance

		std::array<int32_t, kN> out2{};
		std::array<int32_t, kN> scratch2{};
		persistent.render_block(standalone(7), deluge::dsp::typed_view(std::span<int32_t>{out2}), deluge::dsp::typed_view(std::span<int32_t>{scratch2}));

		auto fresh = renderEngine(Wave::Saw, kPhase + kInc * kN, kInc, standalone(7));
		for (std::size_t i = 0; i < kN; ++i) {
			expect(out2[i]).to_equal(fresh[i]);
		}
	});

	it("set_increment sets the per-block pitch (and the self-advance follows it)", _ {
		VirtualAnalogSource engine{Wave::Saw, Phasor{UQ<32>::from_raw(kPhase), UQ<32>::from_raw(0)}};
		engine.set_increment(UQ<32>::from_raw(kInc));
		expect(engine.increment().raw()).to_equal(kInc);
		std::array<int32_t, kN> out{};
		std::array<int32_t, kN> scratch{};
		engine.render_block(standalone(7), deluge::dsp::typed_view(std::span<int32_t>{out}), deluge::dsp::typed_view(std::span<int32_t>{scratch}));
		expect(engine.phase().raw()).to_equal(kPhase + kInc * kN);
	});

	it("hard-synced crude SAW matches the synced kernel and reports its phase", _ {
		constexpr uint32_t kResetPhase = 0x40000000u;
		constexpr uint32_t kResetInc = 0x01000000u;
		auto controls = standalone(7, 0, Phasor{UQ<32>::from_raw(kResetPhase), UQ<32>::from_raw(kResetInc)});

		VirtualAnalogSource engine{Wave::Saw, Phasor{UQ<32>::from_raw(kPhase), UQ<32>::from_raw(kInc)}};
		std::array<int32_t, kN> out{};
		std::array<int32_t, kN> scratch{};
		engine.render_block(controls, deluge::dsp::typed_view(std::span<int32_t>{out}), deluge::dsp::typed_view(std::span<int32_t>{scratch}));

		// The Saw shape applies the +2^31 retrigger tweak internally, so the synced kernel must use it too.
		deluge::dsp::fixed::CrudeSaw ref{deluge::dsp::fixed::SyncedPhasor{
		    Phasor{UQ<32>::from_raw(kPhase), UQ<32>::from_raw(kInc)}, Phasor{UQ<32>::from_raw(kResetPhase), UQ<32>::from_raw(kResetInc)}, UQ<32>::from_raw(2147483648u)}};
		std::array<int32_t, kN> raw{};
		ref.render_block(deluge::dsp::typed_view(std::span{raw})); // render in place so ref.phase() reflects the advanced phase
		for (std::size_t i = 0; i < kN; ++i) {
			expect(out[i]).to_equal(raw[i] >> 1);
		}
		expect(engine.phase().raw()).to_equal(ref.phase().raw());
	});

	// adjust_pitch (synth/engines/pitch.h) reports success with a zero increment when its pitch multiply rounds down to nothing. A
	// pulse width turns that into a self-sync whose resetter is the oscillator's own zero increment, which no caller
	// guard can see; an explicit sync can pass a stalled master straight through. Either divides by zero unless the
	// sync machinery treats the stalled resetter as never crossing. Returning at all is the assertion.
	it("renders a zero increment on the pulse-width path of every wave", _ {
		for (Wave wave : {Wave::Sine, Wave::Triangle, Wave::Square, Wave::Saw, Wave::AnalogSaw, Wave::AnalogSquare}) {
			for (int32_t direness : {0, 7}) {
				renderEngine(wave, 0, 0, standalone(direness, 1u << 30));
			}
		}
	});

	it("renders against a stalled sync master at low and band-limited increments", _ {
		for (Wave wave : {Wave::Sine, Wave::Triangle, Wave::Square, Wave::Saw, Wave::AnalogSaw, Wave::AnalogSquare}) {
			for (uint32_t increment : {1u << 20, 1u << 26}) {
				renderEngine(wave, 0, increment, standalone(0, 0, Phasor{UQ<32>::from_raw(0), UQ<32>::from_raw(0)}));
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(virtual_analog_source_spec, vae_spec)
