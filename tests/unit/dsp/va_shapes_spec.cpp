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

// Characterisation of the virtual-analog shapes: every arm (crude, band-limited, perfect pulse, both pulse-as-sync
// rewrites, real sync, the VCA mix and the standalone scales, the retrigger tweaks) rendered over three blocks and
// folded into one digest per wave, increment and direness. The digests are the shapes' output as recorded; a change
// to any sample or phase of any arm changes one.

import deluge.instruments.classic.audio.backend;
#include "instruments/classic/audio/sources/va/va_shapes.h"
import deluge.instruments.classic.audio.sources;
import deluge.instruments.classic.types;

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.fixed.vca;

namespace {
using deluge::dsp::Phasor;
using deluge::dsp::Q;
using deluge::dsp::Ramp;
using deluge::dsp::UQ;
using deluge::instruments::classic::audio::backend::BlockControls;
using deluge::instruments::classic::audio::sources::VirtualAnalogSource;
using deluge::instruments::classic::types::OscType;
namespace va = deluge::synth::va_shape;
using Wave = va::Wave;

constexpr std::size_t kBlock = 16;
constexpr int kBlocks = 3;
constexpr std::array kWaves{Wave::Sine, Wave::Triangle, Wave::Square, Wave::Saw, Wave::AnalogSaw, Wave::AnalogSquare};
// Low (crude for most), middle and high (band-limited; the analog saw's downgrade band) increments, UQ0.32 words
constexpr std::array<uint32_t, 3> kIncrements{1u << 22, 1u << 26, 1u << 29};
constexpr std::array<int32_t, 2> kDireness{0, 7};
// No pulse, a positive and a negative width (two's complement Q0.31 words)
constexpr std::array<uint32_t, 3> kWidths{0u, 0x30000000u, 0xD0000000u};
constexpr std::array<uint32_t, 2> kRetriggers{0u, 0x20000000u};

/// FNV-1a over 32-bit words, byte by byte.
struct Fnv {
	uint64_t h = 1469598103934665603ull;
	void add(uint32_t word) {
		for (int b = 0; b < 4; b++) {
			h = (h ^ ((word >> (8 * b)) & 0xFFu)) * 1099511628211ull;
		}
	}
};

/// One case: kBlocks blocks of one wave, the output pre-filled (the VCA mixes into it), each sample and each block's
/// end phase folded in.
void render_case(Fnv& fnv, Wave wave, uint32_t increment, int32_t direness, uint32_t width, bool synced,
                 bool apply_amplitude, uint32_t retrigger) {
	VirtualAnalogSource source{wave, Phasor{UQ<32>::from_raw(0x12345678u), UQ<32>::from_raw(increment)}};
	Phasor master{UQ<32>::from_raw(0x40000000u), UQ<32>::from_raw(increment / 2 * 3)};
	for (int block = 0; block < kBlocks; block++) {
		std::array<Q<31>, kBlock> out{};
		std::array<Q<31>, kBlock> scratch{};
		for (std::size_t i = 0; i < kBlock; i++) {
			out[i] = Q<31>::from_raw(static_cast<int32_t>(0x01000000u * i));
		}
		const BlockControls controls{.amplitude = Ramp{Q<31>::from_raw(0x30000000), Q<31>::from_raw(0x00100000)},
		                             .apply_amplitude = apply_amplitude,
		                             .pulse_width = width,
		                             .retrigger_phase = retrigger,
		                             .sync = synced ? std::optional<Phasor>{master} : std::nullopt,
		                             .cpu_direness = direness};
		source.render_block(controls, out, scratch);
		for (Q<31> s : out) {
			fnv.add(static_cast<uint32_t>(s.raw()));
		}
		fnv.add(source.phase().raw());
		master.seek(deluge::dsp::advanced(master.phase(), master.increment(), kBlock));
	}
}

uint64_t digest(Wave wave, uint32_t increment, int32_t direness) {
	Fnv fnv;
	for (uint32_t width : kWidths) {
		for (bool synced : {false, true}) {
			for (bool amp : {false, true}) {
				for (uint32_t retrigger : kRetriggers) {
					render_case(fnv, wave, increment, direness, width, synced, amp, retrigger);
				}
			}
		}
	}
	return fnv.h;
}

// [wave][increment][direness], recorded from the shapes as they render
constexpr std::array<std::array<std::array<uint64_t, 2>, 3>, 6> kDigests{{
    {{{0x1f15f8572dbfb8f3ull, 0x1f15f8572dbfb8f3ull},
	  {0x87df989735d27a77ull, 0x87df989735d27a77ull},
	  {0x8e102ba640d1af2aull, 0x8e102ba640d1af2aull}}},
    {{{0x0bd8db7f1a6f0823ull, 0x0bd8db7f1a6f0823ull},
	  {0x111bc0a1f3eb8593ull, 0x9b417d7453d96fbfull},
	  {0x690ea731df874919ull, 0x56fb9fb861950396ull}}},
    {{{0x2b18713d3351a803ull, 0x2b18713d3351a803ull},
	  {0x9cbdcc7be52c81d5ull, 0x31ff7621bce541a4ull},
	  {0xb46700f181914233ull, 0xb46700f181914233ull}}},
    {{{0xbbefdecbdfd8ba13ull, 0xbbefdecbdfd8ba13ull},
	  {0x352955e4001b6520ull, 0x08f332b7eee64545ull},
	  {0x8ba082acf4dc934bull, 0x8ba082acf4dc934bull}}},
    {{{0x724b910058b0ac1bull, 0x724b910058b0ac1bull},
	  {0x90e03a550e1aeb56ull, 0xb832fa4352b89738ull},
	  {0xfdb2800dc36e1e73ull, 0xfdb2800dc36e1e73ull}}},
    {{{0xc6fa6b2580037b13ull, 0xc6fa6b2580037b13ull},
	  {0xde549ac18c46b53bull, 0xde549ac18c46b53bull},
	  {0x2c4079bdd2486467ull, 0x2c4079bdd2486467ull}}},
}};
} // namespace

// clang-format off
describe va_shapes_describe("the virtual-analog shapes", ${
	it("renders every arm of every wave as recorded", _ {
		for (std::size_t w = 0; w < kWaves.size(); w++) {
			for (std::size_t i = 0; i < kIncrements.size(); i++) {
				for (std::size_t d = 0; d < kDireness.size(); d++) {
					const uint64_t got = digest(kWaves[w], kIncrements[i], kDireness[d]);
					if (got != kDigests[w][i][d]) {
						std::printf("digest [%zu][%zu][%zu] = 0x%016llxull\n", w, i, d, static_cast<unsigned long long>(got));
					}
					expect(got).to_equal(kDigests[w][i][d]);
				}
			}
		}
	});

	// The phase rule: without a real sync a block advances the phase by n times the original increment, whatever
	// pulse-as-sync rewrote for the render; the next block continues from there
	it("advances by the block on every pulse-as-sync arm", _ {
		for (Wave wave : kWaves) {
			for (uint32_t increment : kIncrements) {
				for (int32_t direness : kDireness) {
					VirtualAnalogSource source{wave, Phasor{UQ<32>::from_raw(0x12345678u), UQ<32>::from_raw(increment)}};
					for (int block = 0; block < kBlocks; block++) {
						std::array<Q<31>, kBlock> out{};
						std::array<Q<31>, kBlock> scratch{};
						const UQ<32> start = source.phase();
						const BlockControls controls{.amplitude = Ramp{Q<31>{}, Q<31>{}},
						                             .apply_amplitude = false,
						                             .pulse_width = 0x30000000u,
						                             .retrigger_phase = 0,
						                             .sync = std::nullopt,
						                             .cpu_direness = direness};
						source.render_block(controls, out, scratch);
						expect(source.phase().raw())
						    .to_equal(deluge::dsp::advanced(start, UQ<32>::from_raw(increment), kBlock).raw());
					}
				}
			}
		}
	});

	it("maps the six VA types to their waves", _ {
		expect(va::is_virtual_analog(OscType::Sine)).to_be_true();
		expect(va::is_virtual_analog(OscType::AnalogSaw2)).to_be_true();
		expect(va::is_virtual_analog(OscType::Supersaw)).to_be_false();
		expect(va::is_virtual_analog(OscType::Wavetable)).to_be_false();
		expect(va::wave_for(OscType::Sine)).to_equal(Wave::Sine);
		expect(va::wave_for(OscType::Triangle)).to_equal(Wave::Triangle);
		expect(va::wave_for(OscType::Square)).to_equal(Wave::Square);
		expect(va::wave_for(OscType::AnalogSquare)).to_equal(Wave::AnalogSquare);
		expect(va::wave_for(OscType::Saw)).to_equal(Wave::Saw);
		expect(va::wave_for(OscType::AnalogSaw2)).to_equal(Wave::AnalogSaw);
	});

	it("starts the triangle a quarter cycle in and every other type at 0", _ {
		expect(va::initial_phase_for_zero(OscType::Triangle)).to_equal(0x40000000u);
		expect(va::initial_phase_for_zero(OscType::Sine)).to_equal(0u);
		expect(va::initial_phase_for_zero(OscType::Wavetable)).to_equal(0u);
	});

	it("rewrites a master for pulse-as-sync as recorded", _ {
		const va::PulseRewrite r = va::multiply_pulse_rewrite(0x30000000u, 0x12345678u, 1u << 26);
		expect(r.phase).to_equal(419952360u);
		expect(r.increment).to_equal(92274688u);
	});
});
// clang-format on

DELUGE_SPEC(va_shapes_spec, va_shapes_describe)
