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

// The warp voice through fp::VoicePool against each part alone: the warp source and SVF (no runs) bit for bit in any
// packing; with the envelope amplifier within a share of the part's peak, its packing gain error.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/sample.h"
#include "dsp/float/envelope/envelope.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/tri_bands.h"
#include "dsp/float/warp/warp_osc.h"
#include "dsp/float/wavetable/table.h"
#include "synth/pool/blep_voice.h"
#include "synth/pool/owned_pool.h"
#include "synth/pool/stage.h"
#include "synth/pool/voice_pool.h"
#include "synth/pool/warp_voice.h"

#include "pool_harness.h"

#include <cstddef>
#include <cstdint>
#include <tuple>
#include <vector>

#include "float_wavetable_tables.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::synth::fp;
namespace dsp = deluge::dsp;
namespace warp = deluge::dsp::fp::warp;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

using dsp::f32;
constexpr std::size_t kBlock = 64;
using DryChain = std::tuple<WarpStage, SvfStage>;
using DryPool = OwnedPool<DryChain, 8, kBlock>;
using Pool = OwnedPool<WarpVoiceChain, 8, kBlock>;
/// The envelope's packing error as a share of the part's peak: a bank splits its envelopes at the least run of its
/// lanes, a gain error, so the error scales with the signal under it (measured 2^-17.1 of the peak).
constexpr f32 kRelativeBound = 0x1p-16f;

[[nodiscard]] WarpSound sound() {
	WarpSound s;
	s.osc[0] = {.shape = warp::Shape::SAW,
	            .slots = {WarpSlotSound{.mode = warp::Mode::FM_PHASE, .modulator = Modulator::OtherOsc},
	                      WarpSlotSound{.mode = warp::Mode::FOLD}}};
	s.osc[1] = {.shape = warp::Shape::TRIANGLE,
	            .slots = {WarpSlotSound{.mode = warp::Mode::RING, .modulator = Modulator::Noise}, WarpSlotSound{}}};
	return s;
}
const WarpStage::Shared kWarpShared = warp_shared_for(sound());

/// Osc 1 a saw with SUPER (five copies, so two hold their phase) and FM phase from osc 2, osc 2 a triangle: at 2×.
[[nodiscard]] WarpSound super_sound() {
	WarpSound s;
	s.osc[0] = {.shape = warp::Shape::SAW,
	            .slots = {WarpSlotSound{.mode = warp::Mode::SUPER},
	                      WarpSlotSound{.mode = warp::Mode::FM_PHASE, .modulator = Modulator::OtherOsc}},
	            .super_count = 5};
	s.osc[1] = {.shape = warp::Shape::TRIANGLE};
	return s;
}
const WarpStage::Shared kSuperShared = warp_shared_for(super_sound());

/// The specs' wavetable (synthetic), written once.
[[nodiscard]] const dsp::fp::wavetable::View* table64() {
	static const wavetable_tables::Table t = wavetable_tables::synthetic(64, 41U);
	return &t.view;
}
/// sound() with osc 1 the 2D shape on table64 (FM phase from osc 2, a fold).
[[nodiscard]] WarpSound wavetable2d_sound() {
	WarpSound s = sound();
	s.osc[0].shape = warp::Shape::WAVETABLE_2D;
	s.osc[0].table = table64();
	return s;
}
/// Osc 1 the 2D shape on table64 with SUPER (five copies), osc 2 a triangle: at 1x.
[[nodiscard]] WarpSound super_wavetable_sound() {
	WarpSound s = super_sound();
	s.osc[0].shape = warp::Shape::WAVETABLE_2D;
	s.osc[0].table = table64();
	s.osc[0].slots[1] = WarpSlotSound{};
	return s;
}
/// Osc 1 the flat shape on table64 with SCAN from osc 2 and a fold: at 2x.
[[nodiscard]] WarpSound scan_sound() {
	WarpSound s = sound();
	s.osc[0].shape = warp::Shape::WAVETABLE;
	s.osc[0].table = table64();
	s.osc[0].slots[0].mode = warp::Mode::SCAN;
	return s;
}
/// sound() with osc 1 the flat shape on table64 (FM phase from osc 2, a fold): at 2x.
[[nodiscard]] WarpSound flat_sound() {
	WarpSound s = wavetable2d_sound();
	s.osc[0].shape = warp::Shape::WAVETABLE;
	return s;
}
/// Osc 1 the flat shape on table64 with SUPER (five copies) alone: at 1x.
[[nodiscard]] WarpSound super_flat_sound() {
	WarpSound s = super_wavetable_sound();
	s.osc[0].shape = warp::Shape::WAVETABLE;
	return s;
}
const WarpStage::Shared kWavetable2dShared = warp_shared_for(wavetable2d_sound());
const WarpStage::Shared kFlatShared = warp_shared_for(flat_sound());
const WarpStage::Shared kSuperFlatShared = warp_shared_for(super_flat_sound());
const WarpStage::Shared kSuperWavetableShared = warp_shared_for(super_wavetable_sound());
const WarpStage::Shared kScanShared = warp_shared_for(scan_sound());

[[nodiscard]] WarpPartControls part_controls(const NoteOn& on) {
	const f32 above = on.note - 30.f;
	WarpPartControls c;
	c.osc = {warp::OscSettings{.frequency = above * 0.0004f}, warp::OscSettings{.frequency = above * 0.0002f}};
	c.slots = {{{warp::SlotSettings{.depth = 0.5f, .wet = 0.8f}, warp::SlotSettings{.depth = 0.3f}},
	            {warp::SlotSettings{.depth = 0.4f, .wet = 0.6f}, warp::SlotSettings{}}}};
	c.level1 = 0.7f;
	c.level2 = 0.4f;
	return c;
}
template <const WarpStage::Shared& kShared>
void dry_controls(const DryPool::Part& part, DryPool::Blocks& blocks) {
	std::get<0>(blocks) = WarpStage::block(kShared, part_controls(part.on));
	std::get<1>(blocks) = SvfStage::block({.cutoff = 0.05f + ((part.on.note - 40.f) * 0.002f), .q = 1.2f});
}
template <const WarpStage::Shared& kShared>
void voice_controls(const Pool::Part& part, Pool::Blocks& blocks) {
	std::get<0>(blocks) = WarpStage::block(kShared, part_controls(part.on));
	std::get<1>(blocks) = SvfStage::block({.cutoff = 0.05f + ((part.on.note - 40.f) * 0.002f), .q = 1.2f});
	std::get<2>(blocks).gain = part.on.velocity * 0.8f;
}

template <const WarpStage::Shared& kShared>
struct DryHarness : pool_harness::Harness<DryPool, kBlock> {
	DryHarness()
	    : pool_harness::Harness<DryPool, kBlock>{DryPool::Shared{kShared, SvfStage::Shared{}}, dry_controls<kShared>} {}
};
/// The voice's sound over @p kShared.
template <const WarpStage::Shared& kShared>
Pool::Shared voice_sound() {
	return {kShared, SvfStage::Shared{}, AmpStage::Shared{}};
}
/// The voice's settings: an ADSR.
Pool::Settings voice_settings() {
	return {NoSettings{}, NoSettings{},
	        AmpStage::SettingsT{
	            .program = dsp::fp::Envelope::coefficients({.program = dsp::fp::adsr(40.f, 300.f, 0.5f, 120.f, {})})}};
}
template <const WarpStage::Shared& kShared>
struct VoiceHarness : pool_harness::Harness<Pool, kBlock> {
	VoiceHarness()
	    : pool_harness::Harness<Pool, kBlock>{voice_sound<kShared>(), voice_controls<kShared>,
	                                          static_cast<f32>(kBlock)} {
		set_settings(voice_settings());
	}
};

/// The warp voice stage by stage.
using StagedPool = OwnedPool<std::tuple<pool_harness::BlockOnly<WarpStage>, pool_harness::BlockOnly<SvfStage>,
                                        pool_harness::BlockOnly<AmpStage>>,
                             8, kBlock>;
/// The voice's controls for a Twin, whose two pools' parts differ in type.
template <const WarpStage::Shared& kShared>
constexpr auto kTwinControls = [](const auto& part, Pool::Blocks& blocks) {
	std::get<0>(blocks) = WarpStage::block(kShared, part_controls(part.on));
	std::get<1>(blocks) = SvfStage::block({.cutoff = 0.05f + ((part.on.note - 40.f) * 0.002f), .q = 1.2f});
	std::get<2>(blocks).gain = part.on.velocity * 0.8f;
};

/// Grows to five parts one every other block, then a two-part unison voice, then fills to eight and steals.
template <class H>
void grow_and_steal(H& h) {
	uint32_t order = 1;
	for (int b = 0; b < 10; ++b) {
		if (b % 2 == 0) {
			std::ignore = h.pool.note_on({.note = 45.f + static_cast<f32>(4 * b), .velocity = 0.7f}, order++);
		}
		h.block();
	}
	std::ignore = h.pool.note_on({.note = 62.f, .unison_count = 2}, order++);
	h.block();
	for (int v = 0; v < 3; ++v) {
		std::ignore = h.pool.note_on({.note = 50.f + static_cast<f32>(v)}, order++);
		h.block();
	}
	h.block();
}

/// grow_and_steal with every note at sample (order · 13) mod kBlock of its block.
template <class H>
void grow_and_steal_offset(H& h) {
	uint32_t order = 1;
	const auto on = [&](NoteOn note) {
		note.offset = (order * 13) % kBlock;
		return h.pool.note_on(note, order++);
	};
	for (int b = 0; b < 10; ++b) {
		if (b % 2 == 0) {
			std::ignore = on({.note = 45.f + static_cast<f32>(4 * b), .velocity = 0.7f});
		}
		h.block();
	}
	std::ignore = on({.note = 62.f, .unison_count = 2});
	h.block();
	for (int v = 0; v < 3; ++v) {
		std::ignore = on({.note = 50.f + static_cast<f32>(v)});
		h.block();
	}
	h.block();
}

} // namespace

// clang-format off
describe warp_pool_spec_body("warp voice through the pool", ${
	dsp::fp::FlushToZero ftz;
	dsp::fp::build_saw_bands();
	dsp::fp::build_tri_bands();
	it("without the envelope, is every part's solo bit for bit in every packing", _ {
		DryHarness<kWarpShared> h;
		grow_and_steal(h);
		expect(h.compared).to_be_greater_than(std::size_t{0});
		expect(h.mismatches).to_equal(std::size_t{0});
	});
	it("with the envelope, keeps every part within 2^-16 of its peak", _ {
		VoiceHarness<kWarpShared> h;
		grow_and_steal(h);
		expect(h.compared).to_be_greater_than(std::size_t{0});
		expect(h.worst).to_be_less_than(kRelativeBound * h.peak);
	});
	it("plays wavetable sounds as every part's solo bit for bit in every packing, without the envelope", _ {
		{
			DryHarness<kWavetable2dShared> h;
			grow_and_steal(h);
			expect(h.compared).to_be_greater_than(std::size_t{0});
			expect(h.mismatches).to_equal(std::size_t{0});
		}
		{
			DryHarness<kSuperWavetableShared> h;
			grow_and_steal(h);
			expect(h.compared).to_be_greater_than(std::size_t{0});
			expect(h.mismatches).to_equal(std::size_t{0});
		}
		{
			DryHarness<kScanShared> h;
			grow_and_steal(h);
			expect(h.compared).to_be_greater_than(std::size_t{0});
			expect(h.mismatches).to_equal(std::size_t{0});
		}
		{
			DryHarness<kFlatShared> h;
			grow_and_steal(h);
			expect(h.compared).to_be_greater_than(std::size_t{0});
			expect(h.mismatches).to_equal(std::size_t{0});
		}
		{
			DryHarness<kSuperFlatShared> h;
			grow_and_steal(h);
			expect(h.compared).to_be_greater_than(std::size_t{0});
			expect(h.mismatches).to_equal(std::size_t{0});
		}
	});
	it("plays wavetable sounds within 2^-16 of each part's peak, with the envelope", _ {
		const auto bounded = [&]<class H>(H& h) {
			grow_and_steal(h);
			expect(h.compared).to_be_greater_than(std::size_t{0});
			expect(h.worst).to_be_less_than(kRelativeBound * h.peak);
		};
		{
			VoiceHarness<kFlatShared> h;
			bounded(h);
		}
		{
			VoiceHarness<kWavetable2dShared> h;
			bounded(h);
		}
		{
			VoiceHarness<kScanShared> h;
			bounded(h);
		}
		{
			VoiceHarness<kSuperWavetableShared> h;
			bounded(h);
		}
		{
			VoiceHarness<kSuperFlatShared> h;
			bounded(h);
		}
	});
	it("renders the warp stage a whole block and fuses the filter and amplifier after it", _ {
		expect(steppable_stage<WarpStage>).to_equal(false);
		expect(Pool::kFusedFrom).to_equal(std::size_t{1});
		expect(DryPool::kFusedFrom).to_equal(std::size_t{1});
	});
	it("fuses as it renders stage by stage, through growth and steals", _ {
		pool_harness::Twin<Pool, StagedPool, kBlock, decltype(kTwinControls<kWarpShared>)> h{
		    voice_sound<kWarpShared>(), kTwinControls<kWarpShared>};
		h.set_settings(voice_settings());
		grow_and_steal(h);
		expect(h.compared).to_be_greater_than(std::size_t{1000});
		expect(h.differing).to_equal(std::size_t{0});
		expect(h.pool.layout_differs).to_equal(std::size_t{0});
	});
	it("renders into stereo after the block-only warp stage as its banks' blocks summed bank by bank", _ {
		pool_harness::Twin<Pool, Pool, kBlock, decltype(kTwinControls<kWarpShared>)> h{voice_sound<kWarpShared>(),
		                                                                                kTwinControls<kWarpShared>};
		h.set_settings(voice_settings());
		h.mix = true;
		grow_and_steal(h);
		expect(h.compared).to_be_greater_than(std::size_t{10 * kBlock});
		expect(h.differing).to_equal(std::size_t{0});
	});
	it("crosses held parts over to a new warp sound bit for bit stage by stage, into stereo too", _ {
		for (const bool both : {false, true}) {
			pool_harness::Twin<Pool, StagedPool, kBlock, decltype(kTwinControls<kWarpShared>)> h{
			    voice_sound<kWarpShared>(), kTwinControls<kWarpShared>};
			h.set_settings(voice_settings());
			h.mix_both = both;
			uint32_t order = 1;
			for (int b = 0; b < 12; ++b) {
				if (b < 7) {
					std::ignore = h.pool.note_on({.note = 45.f + static_cast<f32>(3 * b), .velocity = 0.7f}, order++);
				}
				if (b % 4 == 3) {
					h.set_shared(b % 8 == 3 ? voice_sound<kFlatShared>() : voice_sound<kWarpShared>());
				}
				h.block();
			}
			expect(h.compared).to_be_greater_than(std::size_t{both ? 10 * kBlock : 20 * kBlock});
			expect(h.differing).to_equal(std::size_t{0});
			expect(h.pool.layout_differs).to_equal(std::size_t{0});
		}
	});
	it("starts notes on their samples: without the envelope every part its solo bit for bit", _ {
		DryHarness<kWarpShared> h;
		grow_and_steal_offset(h);
		expect(h.compared).to_be_greater_than(std::size_t{10 * kBlock});
		expect(h.mismatches).to_equal(std::size_t{0});
	});
	it("starts notes on their samples bit for bit stage by stage", _ {
		pool_harness::Twin<Pool, StagedPool, kBlock, decltype(kTwinControls<kWarpShared>)> t{
		    voice_sound<kWarpShared>(), kTwinControls<kWarpShared>};
		t.set_settings(voice_settings());
		t.mix_both = true; // the blocks parts run ahead in are compared through the mix
		grow_and_steal_offset(t);
		expect(t.compared).to_be_greater_than(std::size_t{10 * kBlock});
		expect(t.differing).to_equal(std::size_t{0});
	});
	it("orders its measured bank costs as lanes should", _ {
		expect(kWarpVoiceCosts.mono).to_be_less_than(kWarpVoiceCosts.poly2);
		expect(kWarpVoiceCosts.poly2).to_be_less_than(kWarpVoiceCosts.poly4);
		expect(kWarpVoiceCosts.poly4).to_be_less_than(4.f * kWarpVoiceCosts.mono);
	});
	it("plays a SUPER sound as every part's solo bit for bit in every packing, without the envelope", _ {
		DryHarness<kSuperShared> h;
		grow_and_steal(h);
		expect(h.compared).to_be_greater_than(std::size_t{0});
		expect(h.mismatches).to_equal(std::size_t{0});
	});
	it("plays a SUPER sound within 2^-16 of each part's peak, with the envelope", _ {
		VoiceHarness<kSuperShared> h;
		grow_and_steal(h);
		expect(h.compared).to_be_greater_than(std::size_t{0});
		expect(h.worst).to_be_less_than(kRelativeBound * h.peak);
	});
	it("orders the SUPER bank costs as lanes should, above the plain voice's", _ {
		for (const CostTable& t : {kWarpSuperVoiceCosts, kWarpSuperWarpedVoiceCosts}) {
			expect(t.mono).to_be_less_than(t.poly2);
			expect(t.poly2).to_be_less_than(t.poly4);
			expect(t.poly4).to_be_less_than(4.f * t.mono);
		}
		expect(kWarpSuperWarpedVoiceCosts.poly4).to_be_greater_than(kWarpVoiceCosts.poly4);
		expect(kWarpSuperWarpedVoiceCosts.poly4).to_be_greater_than(kWarpSuperVoiceCosts.poly4);
	});
	it("books a sound at its table: plain, SUPER alone, or SUPER beside a warp", _ {
		const auto same = [](const CostTable& a, const CostTable& b) {
			return a.mono == b.mono && a.poly2 == b.poly2 && a.poly4 == b.poly4;
		};
		expect(same(warp_costs_for(sound()), kWarpVoiceCosts)).to_equal(true);
		WarpSound alone = super_sound();
		alone.osc[0].slots[1] = {};
		expect(same(warp_costs_for(alone), kWarpSuperVoiceCosts)).to_equal(true);
		expect(same(warp_costs_for(super_sound()), kWarpSuperWarpedVoiceCosts)).to_equal(true);
		const WarpSound none{};
		expect(same(warp_costs_for(none), kWarpVoiceCosts)).to_equal(true);
	});
	it("books each wavetable oscillator at its class's costliest recipe", _ {
		const auto same = [](const CostTable& a, const CostTable& b) {
			return a.mono == b.mono && a.poly2 == b.poly2 && a.poly4 == b.poly4;
		};
		for (const CostTable* t : {&kWarpWavetableVoiceCosts, &kWarpWavetable2dVoiceCosts, &kWarpSuperWavetableVoiceCosts,
		                           &kWarpSuperWarpedWavetableVoiceCosts}) {
			expect(t->mono).to_be_greater_than(kWarpVoiceCosts.mono);
			expect(t->mono).to_be_less_than(t->poly4);
		}
		WarpSound flat = sound();
		flat.osc[0].shape = warp::Shape::WAVETABLE;
		expect(same(warp_costs_for(flat), kWarpWavetableVoiceCosts)).to_equal(true);
		expect(same(warp_costs_for(scan_sound()), kWarpWavetableVoiceCosts)).to_equal(true); // SCAN is in the recipe
		expect(same(warp_costs_for(wavetable2d_sound()), kWarpWavetable2dVoiceCosts)).to_equal(true);
		expect(same(warp_costs_for(super_wavetable_sound()), kWarpSuperWavetableVoiceCosts)).to_equal(true);
		WarpSound flat_super = super_wavetable_sound();
		flat_super.osc[0].shape = warp::Shape::WAVETABLE;
		expect(same(warp_costs_for(flat_super), kWarpSuperWavetableVoiceCosts)).to_equal(true); // 2D's: the dearer
		WarpSound super_scan = super_wavetable_sound();
		super_scan.osc[0].slots[1] = WarpSlotSound{.mode = warp::Mode::SCAN, .modulator = Modulator::OtherOsc};
		expect(same(warp_costs_for(super_scan), kWarpSuperWarpedWavetableVoiceCosts)).to_equal(true); // a 2x sound
	});
	it("books a sound of several classes as their sum, never as its dearest alone", _ {
		const auto same = [](const CostTable& a, const CostTable& b) {
			return a.mono == b.mono && a.poly2 == b.poly2 && a.poly4 == b.poly4;
		};
		const auto sum = [](const CostTable& a, const CostTable& b) {
			return CostTable{.mono = a.mono + b.mono, .poly2 = a.poly2 + b.poly2, .poly4 = a.poly4 + b.poly4};
		};
		WarpSound two_2d = wavetable2d_sound();
		two_2d.osc[1].shape = warp::Shape::WAVETABLE_2D;
		two_2d.osc[1].table = table64();
		expect(same(warp_costs_for(two_2d), sum(kWarpWavetable2dVoiceCosts, kWarpWavetable2dVoiceCosts))).to_equal(true);
		WarpSound flat_and_2d = wavetable2d_sound();
		flat_and_2d.osc[1].shape = warp::Shape::WAVETABLE;
		expect(same(warp_costs_for(flat_and_2d), sum(kWarpWavetable2dVoiceCosts, kWarpWavetableVoiceCosts)))
		    .to_equal(true);
		WarpSound va_super_and_flat = super_sound();
		va_super_and_flat.osc[1].shape = warp::Shape::WAVETABLE;
		expect(same(warp_costs_for(va_super_and_flat), sum(kWarpSuperWarpedVoiceCosts, kWarpWavetableVoiceCosts)))
		    .to_equal(true);
	});
});
// clang-format on
DELUGE_SPEC(warp_pool_spec, warp_pool_spec_body)
