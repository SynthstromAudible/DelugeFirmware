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

// The BLEP voice through fp::VoicePool against each part rendered alone. Without the envelope (no runs) every part is
// its solo bit for bit in any packing; a part alone in a Mono bank is, with it; in any packing with it, a part is
// within kBound of its solo, since a bank splits its envelopes at the least run of its lanes.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/envelope/envelope.h"
#include "dsp/float/filter/svf.h"
#include "dsp/float/osc/blep_oscillator.h"
#include "synth/pool/bank_shapes.h"
#include "synth/pool/blep_voice.h"
#include "synth/pool/owned_pool.h"
#include "synth/pool/stage.h"
#include "synth/pool/voice_pool.h"

#include "pool_fake_chain.h"
#include "pool_harness.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <tuple>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::synth::fp;
namespace dsp = deluge::dsp;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

using dsp::f32;
constexpr std::size_t kBlock = 32;
using Pool = OwnedPool<BlepVoiceChain, 16, kBlock, NoPartState, LookAhead::Off>;
/// The voice with its Mono banks' tail looking ahead, whatever the chain's switch.
using AheadPool = OwnedPool<BlepVoiceChain, 16, kBlock, NoPartState, LookAhead::On>;
using DryChain = std::tuple<BlepStage, SvfStage>;
using DryPool = OwnedPool<DryChain, 16, kBlock>;

/// How far a look-ahead pool's part may be from the exact pool's (the owner's call, 2026-12-11): each render's own
/// drift from the true chain, the exact envelope's within a run reaching 2^-18 on a long decay.
constexpr f32 kAheadBound = 0x1p-17f;

/// How far a pooled part may be from its solo with the envelope: measured 0x1.2p-21 (x86) / 0x1.2p-21 (A9 qemu),
/// 2026-11-29; a power of two over 4×.
constexpr f32 kBound = 0x1p-18f;

/// A part's block values from its note, unison part and velocity: what a matrix would give it.
[[nodiscard]] BlepVoiceControls controls_for(const NoteOn& on) {
	const f32 above = on.note - 30.f;
	const auto part = static_cast<f32>(on.unison_part);
	return {.frequency = (above * 0.0004f) + (part * 0.0003f),
	        .width = 0.5f,
	        .cutoff = 0.02f + (above * 0.002f),
	        .q = 0.9f + (part * 0.4f),
	        .gain = on.velocity * 0.8f};
}
void voice_controls(const Pool::Part& part, Pool::Blocks& blocks) {
	write_blocks(controls_for(part.on), blocks);
}
void dry_controls(const DryPool::Part& part, DryPool::Blocks& blocks) {
	const BlepVoiceControls c = controls_for(part.on);
	std::get<0>(blocks) = BlepStage::block({.frequency = c.frequency, .width = c.width});
	std::get<1>(blocks) = SvfStage::block({.cutoff = c.cutoff, .q = c.q});
}

/// The voice's sound: a saw through a low-pass, and an ADSR whose release ends within four blocks.
[[nodiscard]] BlepVoiceSound voice() {
	return {.envelope = {.program = dsp::fp::adsr(40.f, 300.f, 0.5f, 120.f, {})}};
}
[[nodiscard]] Pool::Shared voice_sound() {
	return shared_for(voice());
}
[[nodiscard]] Pool::Settings voice_settings() {
	return settings_for(voice());
}

struct VoiceHarness : pool_harness::Harness<Pool, kBlock> {
	VoiceHarness() : pool_harness::Harness<Pool, kBlock>{voice_sound(), voice_controls, static_cast<f32>(kBlock)} {
		set_settings(voice_settings());
	}
};
struct DryHarness : pool_harness::Harness<DryPool, kBlock> {
	DryHarness() : pool_harness::Harness<DryPool, kBlock>{DryPool::Shared{}, dry_controls} {}
};

/// The voice's controls for a Twin, whose two pools' parts differ in type.
constexpr auto kVoiceControls = [](const auto& part, Pool::Blocks& blocks) {
	write_blocks(controls_for(part.on), blocks);
};
/// The BLEP voice stage by stage.
using StagedPool = OwnedPool<std::tuple<pool_harness::BlockOnly<BlepStage>, pool_harness::BlockOnly<SvfStage>,
                                        pool_harness::BlockOnly<AmpStage>>,
                             16, kBlock>;

/// The BLEP voice with a per-lane event before its envelope: a second stage with runs in the fused tail.
using EventChain = std::tuple<BlepStage, pool_fake::Countdown, SvfStage, AmpStage>;
using EventPool = OwnedPool<EventChain, 16, kBlock>;
using StagedEventPool =
    OwnedPool<std::tuple<pool_harness::BlockOnly<BlepStage>, pool_harness::BlockOnly<pool_fake::Countdown>,
                         pool_harness::BlockOnly<SvfStage>, pool_harness::BlockOnly<AmpStage>>,
              16, kBlock>;
constexpr auto kEventControls = [](const auto& part, EventPool::Blocks& blocks) {
	const BlepVoiceControls c = controls_for(part.on);
	std::get<0>(blocks) = BlepStage::block({.frequency = c.frequency, .width = c.width});
	std::get<2>(blocks) = SvfStage::block({.cutoff = c.cutoff, .q = c.q});
	std::get<3>(blocks).gain = c.gain;
};
[[nodiscard]] EventPool::Shared event_sound() {
	const Pool::Shared shared = voice_sound();
	return {std::get<0>(shared), pool_fake::Countdown::Shared{}, std::get<1>(shared), std::get<2>(shared)};
}
[[nodiscard]] EventPool::Settings event_settings() {
	const Pool::Settings settings = voice_settings();
	return {std::get<0>(settings), NoSettings{}, std::get<1>(settings), std::get<2>(settings)};
}

/// Grows to six parts one every other block, spreads a three-part voice, then fills the pool and steals: every
/// packing the pool takes on the way.
template <class H>
void grow_spread_steal(H& h) {
	uint32_t order = 1;
	for (int b = 0; b < 12; ++b) {
		if (b % 2 == 0) {
			std::ignore = h.pool.note_on({.note = 40.f + static_cast<f32>(3 * b), .velocity = 0.7f}, order++);
		}
		h.block();
	}
	std::ignore = h.pool.note_on({.note = 66.f, .unison_count = 3}, order++);
	h.block();
	for (int v = 0; v < 8; ++v) {
		std::ignore = h.pool.note_on({.note = 50.f + static_cast<f32>(v)}, order++);
		h.block();
	}
}

/// grow_spread_steal with every note at sample (order · 13) mod kBlock of its block.
template <class H>
void grow_spread_steal_offset(H& h) {
	uint32_t order = 1;
	const auto on = [&](NoteOn note) {
		note.offset = (order * 13) % kBlock;
		return h.pool.note_on(note, order++);
	};
	for (int b = 0; b < 12; ++b) {
		if (b % 2 == 0) {
			std::ignore = on({.note = 40.f + static_cast<f32>(3 * b), .velocity = 0.7f});
		}
		h.block();
	}
	std::ignore = on({.note = 66.f, .unison_count = 3});
	h.block();
	for (int v = 0; v < 8; ++v) {
		std::ignore = on({.note = 50.f + static_cast<f32>(v)});
		h.block();
	}
	h.block();
}

/// The voice's controls with a fixed cutoff and Q, for holds at the filter's corners.
struct CornerControls {
	f32 cutoff = 0.02f;
	f32 q = 0.7f;
	void operator()(const auto& part, Pool::Blocks& blocks) const {
		BlepVoiceControls c = controls_for(part.on);
		c.cutoff = cutoff;
		c.q = q;
		write_blocks(c, blocks);
	}
};
using AheadTwin = pool_harness::Twin<Pool, AheadPool, kBlock, decltype(kVoiceControls)>;

} // namespace

// clang-format off
describe voice_pool_chain_spec_body("BLEP voice through the pool", ${
	dsp::fp::FlushToZero ftz;
	it("without the envelope, is every part's solo bit for bit in every packing", _ {
		DryHarness h;
		grow_spread_steal(h);
		expect(h.compared).to_be_greater_than(std::size_t{0});
		expect(h.mismatches).to_equal(std::size_t{0});
	});
	it("with the envelope, is a lone part's solo bit for bit in its Mono bank", _ {
		VoiceHarness h;
		const auto voice = h.pool.note_on({.note = 57.f, .velocity = 0.9f}, 1);
		for (int b = 0; b < 20; ++b) {
			if (b == 12) { h.release(voice); }
			h.block();
		}
		expect(h.pool.shapes() == shapes_for(0)).to_equal(true); // released, finished and retired
		expect(h.compared).to_be_greater_than(std::size_t{12 * kBlock});
		expect(h.mismatches).to_equal(std::size_t{0});
	});
	it("with the envelope, keeps every part within the bound of its solo in every packing", _ {
		VoiceHarness h;
		grow_spread_steal(h);
		h.block(); // the note that needed the last steal is admitted
		std::vector<Pool::VoiceId> held;
		h.pool.for_each_part([&](std::size_t, const Pool::Part& p) { held.push_back(p.voice); });
		for (const Pool::VoiceId v : held) { h.release(v); }
		for (int b = 0; b < 6; ++b) { h.block(); }
		expect(h.pool.live_parts()).to_equal(std::size_t{0}); // every release ran out and retired
		expect(h.worst).to_be_less_than(kBound);
	});
	it("steps every stage, so a bank runs the whole voice fused", _ {
		expect(steppable_stage<BlepStage>).to_equal(true);
		expect(steppable_stage<SvfStage>).to_equal(true);
		expect(steppable_stage<AmpStage>).to_equal(true);
		expect(Pool::kFusedFrom).to_equal(std::size_t{0});
	});
	it("fuses as it renders stage by stage, through growth, steals and releases", _ {
		pool_harness::Twin<Pool, StagedPool, kBlock, decltype(kVoiceControls)> h{voice_sound(), kVoiceControls};
		h.set_settings(voice_settings());
		grow_spread_steal(h);
		h.block();
		std::vector<Pool::VoiceId> held;
		h.pool.for_each_part([&](std::size_t, const Pool::Part& p) { held.push_back(p.voice); });
		for (const Pool::VoiceId v : held) { h.release(v); }
		for (int b = 0; b < 6; ++b) { h.block(); }
		expect(h.compared).to_be_greater_than(std::size_t{2000});
		expect(h.differing).to_equal(std::size_t{0});
		expect(h.pool.layout_differs).to_equal(std::size_t{0});
	});
	it("fuses as it renders stage by stage in short blocks", _ {
		pool_harness::Twin<Pool, StagedPool, kBlock, decltype(kVoiceControls)> h{voice_sound(), kVoiceControls, 7};
		h.set_settings(voice_settings());
		grow_spread_steal(h);
		expect(h.compared).to_be_greater_than(std::size_t{500});
		expect(h.differing).to_equal(std::size_t{0});
	});
	it("keeps the envelope's runs its own beside a stage whose lane events split the loop", _ {
		pool_harness::Twin<EventPool, StagedEventPool, kBlock, decltype(kEventControls)> h{event_sound(), kEventControls};
		h.set_settings(event_settings());
		grow_spread_steal(h);
		expect(h.compared).to_be_greater_than(std::size_t{2000});
		expect(h.differing).to_equal(std::size_t{0});
		expect(h.pool.layout_differs).to_equal(std::size_t{0});
	});
	it("renders into stereo as its banks' blocks summed bank by bank, through growth, steals and releases", _ {
		pool_harness::Twin<Pool, Pool, kBlock, decltype(kVoiceControls)> h{voice_sound(), kVoiceControls};
		h.set_settings(voice_settings());
		h.mix = true;
		grow_spread_steal(h);
		std::vector<Pool::VoiceId> held;
		h.pool.for_each_part([&](std::size_t, const Pool::Part& p) { held.push_back(p.voice); });
		for (const Pool::VoiceId v : held) { h.release(v); }
		for (int b = 0; b < 6; ++b) { h.block(); }
		expect(h.compared).to_be_greater_than(std::size_t{20 * kBlock});
		expect(h.differing).to_equal(std::size_t{0});
	});
	it("renders a lone part as its kernels stepped by hand, in every mode", _ {
		for (const auto osc : {dsp::fp::BlepOscillator::Mode::SAW, dsp::fp::BlepOscillator::Mode::PULSE}) {
			for (const auto filter : {dsp::fp::Svf::Mode::LOW_PASS, dsp::fp::Svf::Mode::BAND_PASS,
			                          dsp::fp::Svf::Mode::HIGH_PASS, dsp::fp::Svf::Mode::NOTCH}) {
				auto pool = std::make_unique<DryPool>();
				pool->set_shared({BlepStage::Shared{.mode = osc}, SvfStage::Shared{.mode = filter}});
				const NoteOn on{.note = 57.f, .velocity = 0.9f};
				std::ignore = pool->note_on(on, 1);
				DryPool::Blocks blocks{};
				dry_controls(DryPool::Part{.on = on}, blocks);
				BlepStage::StateT<f32> osc_state{};
				SvfStage::StateT<f32> filter_state{};
				std::size_t differ = 0;
				for (int b = 0; b < 4; ++b) {
					pool->render(kBlock, dry_controls);
					dsp::with_mode<dsp::fp::BlepOscillator::Modes>(osc, [&]<dsp::fp::BlepOscillator::Mode O> {
						dsp::with_mode<dsp::fp::Svf::Modes>(filter, [&]<dsp::fp::Svf::Mode F> {
							for (std::size_t i = 0; i < kBlock; ++i) {
								const f32 x = dsp::fp::BlepOscillator::step<O, f32>(std::get<0>(blocks), dsp::EmptyBlock{},
								                                                     osc_state);
								const f32 y = dsp::fp::Svf::step<F, f32>(std::get<1>(blocks), dsp::EmptyBlock{},
								                                         filter_state, x);
								differ += pool->output(0, i) != y ? 1 : 0;
							}
						});
					});
				}
				expect(differ).to_equal(std::size_t{0});
			}
		}
	});
	it("releases and fades parts on their samples, within the bound of each solo and bit for bit stage by stage", _ {
		VoiceHarness h;
		pool_harness::Twin<Pool, StagedPool, kBlock, decltype(kVoiceControls)> t{voice_sound(), kVoiceControls};
		t.set_settings(voice_settings());
		std::array<Pool::VoiceId, 5> v{};
		for (uint32_t k = 0; k < 5; ++k) {
			v[k] = h.pool.note_on({.note = 50.f + static_cast<f32>(3 * k), .velocity = 0.8f}, k + 1);
			std::ignore = t.pool.note_on({.note = 50.f + static_cast<f32>(3 * k), .velocity = 0.8f}, k + 1);
		}
		for (int b = 0; b < 4; ++b) { h.block(); t.block(); }
		h.release(v[0], 7);
		t.pool.release(v[0], 7);
		h.release(v[3], 25);
		t.pool.release(v[3], 25);
		h.fade(v[1], 13);
		t.pool.fade(v[1], 13);
		for (int b = 0; b < 8; ++b) { h.block(); t.block(); }
		expect(h.compared).to_be_greater_than(std::size_t{20 * kBlock});
		expect(h.worst).to_be_less_than(kBound);
		expect(t.differing).to_equal(std::size_t{0});
	});
	it("starts notes on their samples: without the envelope every part its solo bit for bit", _ {
		DryHarness h;
		grow_spread_steal_offset(h);
		expect(h.compared).to_be_greater_than(std::size_t{40 * kBlock});
		expect(h.mismatches).to_equal(std::size_t{0});
	});
	it("starts notes on their samples: with the envelope within the bound, and bit for bit stage by stage", _ {
		VoiceHarness h;
		grow_spread_steal_offset(h);
		expect(h.compared).to_be_greater_than(std::size_t{40 * kBlock});
		expect(h.worst).to_be_less_than(kBound);
		pool_harness::Twin<Pool, StagedPool, kBlock, decltype(kVoiceControls)> t{voice_sound(), kVoiceControls};
		t.set_settings(voice_settings());
		t.mix_both = true; // the blocks parts run ahead in are compared through the mix
		grow_spread_steal_offset(t);
		expect(t.differing).to_equal(std::size_t{0});
		expect(t.pool.layout_differs).to_equal(std::size_t{0});
	});
	it("crosses held parts over to a new waveform and response bit for bit stage by stage, into stereo too", _ {
		for (const bool both : {false, true}) {
			pool_harness::Twin<Pool, StagedPool, kBlock, decltype(kVoiceControls)> h{voice_sound(), kVoiceControls};
			h.set_settings(voice_settings());
			h.mix_both = both;
			BlepVoiceSound pulse = voice();
			pulse.oscillator = dsp::fp::BlepOscillator::Mode::PULSE;
			pulse.filter = dsp::fp::Svf::Mode::BAND_PASS;
			uint32_t order = 1;
			for (int b = 0; b < 14; ++b) {
				if (b < 9) {
					std::ignore = h.pool.note_on({.note = 45.f + static_cast<f32>(2 * b), .velocity = 0.7f,
					                              .offset = b % 3 == 1 ? 11U : 0U},
					                             order++);
				}
				if (b % 4 == 3) {
					h.set_shared(b % 8 == 3 ? shared_for(pulse) : voice_sound());
				}
				h.block();
			}
			expect(h.compared).to_be_greater_than(std::size_t{both ? 10 * kBlock : 30 * kBlock});
			expect(h.differing).to_equal(std::size_t{0});
			expect(h.pool.layout_differs).to_equal(std::size_t{0});
		}
	});
	it("starts each part with the settings set before it, a held part keeping its own", _ {
		VoiceHarness h;
		const auto first = h.pool.note_on({.note = 50.f, .velocity = 0.8f}, 1);
		h.block();
		const BlepVoiceSound quick{.envelope = {.program = dsp::fp::adsr(4.f, 30.f, 0.2f, 20.f, {})}};
		expect(shared_for(quick) == voice_sound()).to_equal(true); // a program is no code path
		h.set_settings(settings_for(quick));
		std::ignore = h.pool.note_on({.note = 50.f, .velocity = 0.8f}, 2);
		for (int b = 0; b < 4; ++b) { h.block(); }
		h.release(first);
		for (int b = 0; b < 4; ++b) { h.block(); }
		expect(h.compared).to_be_greater_than(std::size_t{12 * kBlock});
		expect(h.worst).to_be_less_than(kBound);
	});
	it("costs the BLEP voice from its measured bank table", _ {
		Pool pool{kBlepVoiceCosts};
		pool.set_shared(voice_sound());
		pool.set_settings(voice_settings());
		std::ignore = pool.note_on({.note = 57.f}, 1);
		pool.render(kBlock, voice_controls);
		expect(pool.cost()).to_equal(kBlepVoiceCosts.mono);
		expect(kBlepVoiceCosts.mono).to_be_less_than(kBlepVoiceCosts.poly2);
		expect(kBlepVoiceCosts.poly2).to_be_less_than(kBlepVoiceCosts.poly4);
		expect(kBlepVoiceCosts.poly4).to_be_less_than(4.f * kBlepVoiceCosts.mono); // the point of lanes
	});
	it("takes a NaN as the worst difference, so a bound sees it", _ {
		const f32 nan = std::numeric_limits<f32>::quiet_NaN();
		expect(std::isnan(pool_harness::worse(0.5f, nan))).to_equal(true);
		expect(std::isnan(pool_harness::worse(nan, 0.25f))).to_equal(true);
		expect(pool_harness::worse(0.5f, 0.25f)).to_equal(0.5f);
		expect(pool_harness::worse(0.25f, 0.5f)).to_equal(0.5f);
	});
	it("with look-ahead, keeps a lone part within the bound of the exact pool through attack, release and a fade", _ {
		AheadTwin h{voice_sound(), kVoiceControls};
		h.set_settings(voice_settings());
		const auto first = h.pool.note_on({.note = 57.f, .velocity = 0.9f}, 1);
		for (int b = 0; b < 20; ++b) {
			if (b == 12) { h.release(first); }
			h.block();
		}
		const auto second = h.pool.note_on({.note = 45.f, .velocity = 1.f}, 2);
		for (int b = 0; b < 12; ++b) {
			if (b == 5) { h.pool.fade(second, 9); }
			h.block();
		}
		expect(h.compared).to_be_greater_than(std::size_t{20 * kBlock});
		expect(h.differing).to_be_greater_than(std::size_t{0}); // it looked ahead: it rounds differently
		expect(h.pool.layout_differs).to_equal(std::size_t{0});
		expect(h.worst).to_be_less_than(kAheadBound);
	});
	// Note 57 keeps the lowest cutoff's output small enough that the exact pool stays near double. A low note rings
	// the resonance there and the exact pool drifts ~6e-4 from double: look_ahead_spec holds that corner to double.
	it("with look-ahead, holds the bound over 10 s at the lowest and highest cutoff, Q 40", _ {
		for (const f32 cutoff : {1.f / 48000.f, 0.49f}) {
			pool_harness::Twin<Pool, AheadPool, kBlock, CornerControls> h{voice_sound(), {.cutoff = cutoff, .q = 40.f}};
			h.set_settings(voice_settings());
			std::ignore = h.pool.note_on({.note = 57.f, .velocity = 1.f}, 1);
			for (int b = 0; b < 15000; ++b) { h.block(); }
			expect(h.compared).to_equal(std::size_t{15000 * kBlock});
			expect(h.worst).to_be_less_than(kAheadBound);
		}
	});
	it("with look-ahead, keeps a part moving Mono, Poly2 and back to Mono within the bound", _ {
		AheadTwin h{voice_sound(), kVoiceControls};
		h.set_settings(voice_settings());
		std::ignore = h.pool.note_on({.note = 57.f, .velocity = 0.9f}, 1);
		for (int b = 0; b < 4; ++b) { h.block(); }
		const auto second = h.pool.note_on({.note = 64.f, .velocity = 0.8f}, 2);
		for (int b = 0; b < 4; ++b) { h.block(); }
		expect(h.pool.a->live_parts()).to_equal(std::size_t{2}); // a Poly2 bank
		h.release(second);
		for (int b = 0; b < 8; ++b) { h.block(); }
		expect(h.pool.a->live_parts()).to_equal(std::size_t{1}); // back in a Mono bank
		expect(h.pool.layout_differs).to_equal(std::size_t{0});
		expect(h.worst).to_be_less_than(kAheadBound);
	});
	it("with look-ahead, renders pieces shorter than a group, a block of one and a late note's run-ahead", _ {
		AheadTwin h{voice_sound(), kVoiceControls};
		h.set_settings(voice_settings());
		std::ignore = h.pool.note_on({.note = 57.f, .velocity = 0.9f, .offset = 31}, 1);
		constexpr std::array<std::size_t, 6> kLengths{32, 1, 2, 3, 5, 7};
		for (int b = 0; b < 60; ++b) {
			h.block_length = kLengths[static_cast<std::size_t>(b) % kLengths.size()];
			h.block();
		}
		h.mix_both = true; // a run-ahead keeps no block; the mix has it
		h.block_length = kBlock;
		std::ignore = h.pool.note_on({.note = 50.f, .velocity = 0.7f, .offset = 29}, 2);
		for (int b = 0; b < 4; ++b) { h.block(); }
		const auto third = h.pool.note_on({.note = 62.f, .velocity = 0.8f, .offset = 20}, 3); // 12 samples: 3 groups
		for (int b = 0; b < 4; ++b) { h.block(); }
		h.release(third);
		expect(h.compared).to_be_greater_than(std::size_t{180});
		expect(h.worst).to_be_less_than(kAheadBound);
	});
	it("with look-ahead, glides a Mono bank's stereo gains four samples at a time within the bound", _ {
		AheadTwin h{voice_sound(), kVoiceControls};
		h.set_settings(voice_settings());
		h.mix_both = true;
		std::ignore = h.pool.note_on({.note = 57.f, .velocity = 0.9f}, 1);
		for (int b = 0; b < 24; ++b) {
			h.gain_scale = 0.25f + (0.5f * static_cast<f32>(b % 3)); // a jump each block: the gains glide across it
			h.block();
		}
		expect(h.compared).to_equal(std::size_t{24 * kBlock});
		expect(h.differing).to_be_greater_than(std::size_t{0});
		expect(h.worst).to_be_less_than(kAheadBound);
	});
	it("with look-ahead, fades a part through its bank's ramp within the bound, into stereo too", _ {
		AheadTwin h{voice_sound(), kVoiceControls};
		h.set_settings(voice_settings());
		h.mix_both = true;
		const auto voice = h.pool.note_on({.note = 57.f, .velocity = 0.9f}, 1);
		for (int b = 0; b < 3; ++b) { h.block(); }
		h.pool.fade(voice, 5);
		for (int b = 0; b < 3; ++b) { h.block(); }
		expect(h.compared).to_be_greater_than(std::size_t{5 * kBlock});
		expect(h.worst).to_be_less_than(kAheadBound);
	});
});
// clang-format on
DELUGE_SPEC(voice_pool_chain_spec, voice_pool_chain_spec_body)
