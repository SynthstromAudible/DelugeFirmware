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

// dsp::fp::EnvBank, the block stepper of an envelope's Program: against fp::Envelope at every block edge for each kind,
// four lanes at once against four scalars, stages ending inside a block, retriggers, live changes, rest, and the
// same levels on host and ARM.

#include "dsp/core/mono.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/envelope/block_envelope.h"
#include "dsp/float/envelope/envelope.h"
#include "synth/matrix_float/envelope.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace mf = deluge::synth::matrix_float;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

constexpr f32 kRate = 44100.f;
using Bank4 = fp::EnvBank<Pack<f32, 4>>;
using Bank1 = fp::EnvBank<f32>;
constexpr std::array<int32_t, 4> kNoRelease{-1, -1, -1, -1};
constexpr std::array<int32_t, 1> kNoRelease1{-1};

const mf::EnvParams kParams{.attack = 0.01f, .hold = 0.02f, .decay = 0.05f, .sustain = 0.4f, .release = 0.03f};

[[nodiscard]] fp::Program program_of(mf::EnvKind kind, const mf::EnvParams& p = kParams,
                                     mf::EnvRetrigger retrigger = mf::EnvRetrigger::FromLevel) {
	return mf::env_program({.kind = kind, .retrigger = retrigger}, p, kRate);
}

/// The last of @p n samples of @p env.
f32 last_of(Mono<fp::Envelope>& env, std::size_t n) {
	std::vector<f32> out(n);
	env.render_block(fp::Buffer{out});
	return out.back();
}

[[nodiscard]] uint32_t mix(uint32_t h, f32 x) {
	return (h ^ std::bit_cast<uint32_t>(x)) * 0x01000193U;
}

/// Four lanes of varied programs over 300 blocks, a release in each.
[[nodiscard]] uint32_t digest() {
	std::array<fp::Program, 4> programs{program_of(mf::EnvKind::Adsr),
	                                    program_of(mf::EnvKind::Ad, {.attack = 0.003f, .decay = 0.4f}),
	                                    program_of(mf::EnvKind::Ahd, {.attack = 0.02f, .hold = 0.01f, .decay = 0.2f}),
	                                    program_of(mf::EnvKind::Asr, {.attack = 0.1f, .release = 0.25f})};
	Bank4 bank;
	for (std::size_t l = 0; l < 4; ++l) {
		fp::env_start(programs[l], bank, l);
	}
	uint32_t h = 2166136261U;
	for (int32_t b = 0; b < 300; ++b) {
		std::array<int32_t, 4> release{-1, -1, -1, -1};
		for (std::size_t l = 0; l < 4; ++l) {
			if (b == 40 + (37 * static_cast<int32_t>(l))) {
				release[l] = 11 * static_cast<int32_t>(l + 1);
			}
		}
		fp::env_advance<Pack<f32, 4>>(programs, bank, 64, release);
		for (std::size_t l = 0; l < 4; ++l) {
			h = mix(h, bank.level.get(l));
		}
	}
	return h;
}

} // namespace

// clang-format off
describe block_envelope_spec_body("the block envelope", ${
	it("matches fp::Envelope at block edges, each kind, four lanes at once", _ {
		const std::array<mf::EnvKind, 4> kinds{mf::EnvKind::Adsr, mf::EnvKind::Ad, mf::EnvKind::Ahd, mf::EnvKind::Asr};
		std::array<fp::Program, 4> programs{};
		std::array<Mono<fp::Envelope>, 4> refs{};
		Bank4 bank;
		for (std::size_t l = 0; l < 4; ++l) {
			programs[l] = program_of(kinds[l]);
			refs[l].configure({.program = programs[l]});
			refs[l].on<&fp::Envelope::gate_on>();
			fp::env_start(programs[l], bank, l);
		}
		f32 worst = 0.f;
		for (int32_t b = 0; b < 200; ++b) {
			const bool off = b == 120;
			for (std::size_t l = 0; l < 4; ++l) {
				f32 ref = 0.f;
				if (off) {
					std::ignore = last_of(refs[l], 17);
					refs[l].on<&fp::Envelope::gate_off>();
					ref = last_of(refs[l], 64 - 17);
				}
				else {
					ref = last_of(refs[l], 64);
				}
				if (l == 3) {
					fp::env_advance<Pack<f32, 4>>(programs, bank, 64,
					                              off ? std::array<int32_t, 4>{17, 17, 17, 17} : kNoRelease);
				}
				(void)ref;
			}
			for (std::size_t l = 0; l < 4; ++l) {
				worst = std::max(worst, std::abs(bank.level.get(l) - refs[l].state().v));
			}
		}
		expect(worst).to_be_less_than(2e-5f);
	});

	it("matches fp::Envelope with curves either way, a retrigger, a stage ending mid-block and a live change", _ {
		// Lane by lane against its own fp::Envelope: steep, gentle and inverted curves; a 30-sample decay (ending inside a
		// block); a retrigger from 0 at block 50; at block 80 a new program (a longer decay, a lower sustain)
		const auto with = [](mf::EnvSettings s, mf::EnvParams p) { return mf::env_program(s, p, kRate); };
		const std::array<fp::Program, 4> first{
		    with({.attack_curve = 8.f, .decay_curve = -3.f, .release_curve = 2.f}, kParams),
		    with({.attack_curve = -6.f, .decay_curve = 0.f}, {.attack = 0.003f, .decay = 30.f / kRate, .sustain = 0.6f}),
		    with({.retrigger = mf::EnvRetrigger::FromZero}, kParams),
		    with({.kind = mf::EnvKind::Ahd, .decay_curve = 12.f}, {.attack = 0.004f, .hold = 0.01f, .decay = 0.08f})};
		std::array<fp::Program, 4> second = first;
		second[0] = with({.attack_curve = 8.f, .decay_curve = -3.f, .release_curve = 2.f},
		                 {.attack = 0.01f, .decay = 0.2f, .sustain = 0.2f, .release = 0.03f});
		std::array<Mono<fp::Envelope>, 4> refs{};
		Bank4 bank;
		for (std::size_t l = 0; l < 4; ++l) {
			refs[l].configure({.program = first[l]});
			refs[l].on<&fp::Envelope::gate_on>();
			fp::env_start(first[l], bank, l);
		}
		f32 worst = 0.f;
		for (int32_t b = 0; b < 160; ++b) {
			const bool changed = b >= 80;
			if (b == 50) {
				refs[2].on<&fp::Envelope::gate_on>();
				fp::env_start(first[2], bank, 2);
			}
			if (b == 80) {
				refs[0].configure({.program = second[0]});
			}
			for (std::size_t l = 0; l < 4; ++l) {
				std::ignore = last_of(refs[l], 64);
			}
			fp::env_advance<Pack<f32, 4>>(changed ? second : first, bank, 64, kNoRelease);
			for (std::size_t l = 0; l < 4; ++l) {
				// After the live change, the per-sample envelope closes its gap over a few blocks
				if (l == 0 && b >= 80 && b < 90) {
					continue;
				}
				worst = std::max(worst, std::abs(bank.level.get(l) - refs[l].state().v));
			}
		}
		expect(worst).to_be_less_than(5e-5f);
	});

	it("gives the scalar and the four-lane stepper the same bits", _ {
		const std::array<mf::EnvKind, 4> kinds{mf::EnvKind::Adsr, mf::EnvKind::Ad, mf::EnvKind::Ahd, mf::EnvKind::Asr};
		std::array<fp::Program, 4> programs{};
		Bank4 four;
		std::array<Bank1, 4> ones{};
		for (std::size_t l = 0; l < 4; ++l) {
			programs[l] = program_of(kinds[l]);
			fp::env_start(programs[l], four, l);
			fp::env_start(programs[l], ones[l], 0);
		}
		std::size_t differ = 0;
		for (int32_t b = 0; b < 150; ++b) {
			const int32_t at = b == 90 ? 5 : -1;
			fp::env_advance<Pack<f32, 4>>(programs, four, 64, std::array<int32_t, 4>{at, at, at, at});
			for (std::size_t l = 0; l < 4; ++l) {
				fp::env_advance<f32>(std::span<const fp::Program, 1>{&programs[l], 1}, ones[l], 64,
				                     std::array<int32_t, 1>{at});
				differ += std::bit_cast<uint32_t>(four.level.get(l)) != std::bit_cast<uint32_t>(ones[l].level) ? 1 : 0;
			}
		}
		expect(differ).to_equal(std::size_t{0});
	});

	it("hands a stage that ends inside a block the rest of it", _ {
		const fp::Program p = program_of(mf::EnvKind::Adsr, {.attack = 0.0005f, .decay = 0.05f, .sustain = 0.4f});
		Bank1 bank;
		fp::env_start(p, bank, 0);
		fp::env_advance<f32>(std::span<const fp::Program, 1>{&p, 1}, bank, 64, kNoRelease1);
		expect(fp::env_stage(bank.stage, 0)).to_equal(1);
		expect(bank.level).to_be_less_than(1.f);
		expect(bank.level).to_be_greater_than(0.4f);
	});

	it("restarts from its level, or from 0", _ {
		for (const auto retrigger : {mf::EnvRetrigger::FromLevel, mf::EnvRetrigger::FromZero}) {
			const fp::Program p = program_of(mf::EnvKind::Adsr, kParams, retrigger);
			Bank1 bank;
			fp::env_start(p, bank, 0);
			for (int b = 0; b < 30; ++b) {
				fp::env_advance<f32>(std::span<const fp::Program, 1>{&p, 1}, bank, 64, kNoRelease1);
			}
			const f32 there = bank.level;
			expect(there).to_be_greater_than(0.4f);
			fp::env_start(p, bank, 0);
			expect(fp::env_stage(bank.stage, 0)).to_equal(0);
			expect(bank.level).to_equal(retrigger == mf::EnvRetrigger::FromZero ? 0.f : there);
			// From the level, the attack resumes where its curve from 0 reaches it: it is that far along already
			if (retrigger == mf::EnvRetrigger::FromLevel) {
				expect(bank.hi).to_be_greater_than(0.1f);
			}
			else {
				expect(bank.hi).to_equal(0.f);
			}
			fp::env_advance<f32>(std::span<const fp::Program, 1>{&p, 1}, bank, 64, kNoRelease1);
			expect(bank.level).to_be_greater_than(retrigger == mf::EnvRetrigger::FromZero ? 0.f : there);
		}
	});

	it("takes a live change from its phase", _ {
		const fp::Program slow = program_of(mf::EnvKind::Ad, {.attack = 0.0005f, .decay = 0.1f});
		const fp::Program slower = program_of(mf::EnvKind::Ad, {.attack = 0.0005f, .decay = 0.2f});
		Bank1 bank;
		fp::env_start(slow, bank, 0);
		for (int b = 0; b < 35; ++b) { // half through the decay
			fp::env_advance<f32>(std::span<const fp::Program, 1>{&slow, 1}, bank, 64, kNoRelease1);
		}
		const f32 hi = bank.hi;
		fp::env_advance<f32>(std::span<const fp::Program, 1>{&slower, 1}, bank, 0, kNoRelease1);
		expect(bank.hi).to_equal(hi);
		Bank1 fresh;
		fresh.stage = 1.f;
		fresh.hi = hi;
		fresh.from = bank.from;
		fp::env_advance<f32>(std::span<const fp::Program, 1>{&slower, 1}, fresh, 0, kNoRelease1);
		expect(bank.level).to_equal(fresh.level);
		expect(bank.inverse).to_equal(1.f / (0.2f * kRate));
	});

	it("rests after its release", _ {
		const fp::Program p = program_of(mf::EnvKind::Adsr);
		Bank1 bank;
		fp::env_start(p, bank, 0);
		for (int b = 0; b < 40; ++b) {
			fp::env_advance<f32>(std::span<const fp::Program, 1>{&p, 1}, bank, 64, kNoRelease1);
		}
		expect(fp::env_resting(bank, 0)).to_be_false();
		fp::env_advance<f32>(std::span<const fp::Program, 1>{&p, 1}, bank, 64, std::array<int32_t, 1>{3});
		expect(fp::env_released(bank, 0)).to_be_true();
		for (int b = 0; b < 22; ++b) { // 0.03 s is 21 blocks of 64
			fp::env_advance<f32>(std::span<const fp::Program, 1>{&p, 1}, bank, 64, kNoRelease1);
		}
		expect(fp::env_resting(bank, 0)).to_be_true();
		expect(bank.level).to_equal(0.f);
	});

	it("packs a lane into a bank of four and back, every field", _ {
		const fp::Program p = program_of(mf::EnvKind::Adsr);
		Bank1 one;
		fp::env_start(p, one, 0);
		for (int b = 0; b < 3; ++b) {
			fp::env_advance<f32>(std::span<const fp::Program, 1>{&p, 1}, one, 64, std::array<int32_t, 1>{b == 2 ? 9 : -1});
		}
		Bank4 four;
		deluge::dsp::set_lane(four, 2, one);
		const Bank1 back = deluge::dsp::get_lane<Bank1>(four, 2);
		expect(std::bit_cast<std::array<uint32_t, 11>>(back)).to_equal(std::bit_cast<std::array<uint32_t, 11>>(one));
		expect(fp::env_stage(four.stage, 2)).to_equal(fp::env_stage(one.stage, 0));
		expect(fp::env_released(four, 2)).to_be_true();
	});

	it("gives the same levels on host and ARM", _ { expect(digest()).to_equal(3999462888U); });
});
// clang-format on
DELUGE_SPEC(block_envelope_spec, block_envelope_spec_body)
