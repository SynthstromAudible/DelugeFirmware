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

// The BLEP voice's pool stages: each meets the contract; a part rendered through them alone equals the float voice
// slice's Mono<Chain<BlepOscillator, Svf, Vca<Envelope>>> bit for bit; a value-initialised lane renders silence; the
// amplifier finishes after its release and after a fade, and not before.

#include "dsp/core/chain.h"
#include "dsp/core/flush_to_zero.h"
#include "dsp/core/mono.h"
#include "dsp/core/pack_f32.h"
#include "dsp/float/envelope/envelope.h"
#include "dsp/float/filter/svf.h"
#include "dsp/float/osc/blep_oscillator.h"
#include "dsp/float/vca/vca.h"
#include "synth/pool/blep_voice.h"
#include "synth/pool/owned_pool.h"

#include "pool_harness.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cppspec.hpp>
#include <cstddef>
#include <span>
#include <tuple>
#include <vector>

#include "support/spec_main.h"

using namespace deluge::synth::fp;
namespace dsp = deluge::dsp;

// The spec's own float arithmetic rounds as written, so its twin under the device's float flags holds the same results.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

static_assert(pool_stage<BlepStage> && pool_stage<SvfStage> && pool_stage<AmpStage>);
static_assert(has_release<AmpStage> && has_finished<AmpStage>);
static_assert(!has_release<BlepStage> && !has_finished<SvfStage>);

namespace {

using dsp::f32;
using VcaEnv = dsp::fp::Vca<dsp::fp::Envelope>;
using SliceVoice = dsp::Chain<dsp::fp::BlepOscillator, dsp::fp::Svf, VcaEnv>;
constexpr std::size_t kBlock = 32;
using Solo = pool_harness::Solo<BlepVoiceChain, kBlock>;

/// The spec's programs, lengths in samples: an ADSR, a DX7-shaped four-segment and an ASR.
[[nodiscard]] dsp::fp::Program program(std::size_t which) {
	const dsp::fp::Curves curves{};
	switch (which) {
	case 0:
		return dsp::fp::adsr(40.f, 300.f, 0.5f, 200.f, curves);
	case 1:
		return dsp::fp::four_segment({0.9f, 0.4f, 0.6f, 0.1f}, {30.f, 25.f, 40.f, 50.f});
	default:
		return dsp::fp::asr(15.f, 90.f, curves);
	}
}

using Owned = OwnedPool<BlepVoiceChain, 8, kBlock>;
using Voices = VoicePool<BlepVoiceChain, kBlock>;

/// A saw at a steady pitch through one pool part, @p blocks blocks: @p hand(block, settings) may hand the part its own
/// settings (true when it did), @p depth is the envelope's.
template <class Hand>
[[nodiscard]] std::vector<f32> owned_render(std::size_t blocks, const Hand& hand, f32 depth = 1.f) {
	Owned pool{kBlepVoiceCosts};
	pool.set_settings({NoSettings{}, NoSettings{},
	                   AmpStage::SettingsT{.program = dsp::fp::Envelope::coefficients({.program = program(0)})}});
	std::ignore = pool.note_on({.note = 60.f}, 1);
	std::vector<f32> left(blocks * kBlock, 0.f);
	std::vector<f32> right(blocks * kBlock, 0.f);
	for (std::size_t b = 0; b < blocks; ++b) {
		pool.render_into(
		    kBlock,
		    [&](const Voices::Part& /*part*/, Voices::Blocks& out, Voices::PartSettings& settings) {
			    write_blocks(BlepVoiceControls{.frequency = 0.01f, .cutoff = 0.4f}, out);
			    std::get<2>(out).depth = depth;
			    settings.changed = hand(b, settings.settings);
		    },
		    [](const auto&) { return StereoGain{.left = 1.f, .right = 1.f}; },
		    std::span{left}.subspan(b * kBlock, kBlock), std::span{right}.subspan(b * kBlock, kBlock));
	}
	return left;
}
/// The peak of @p y over block @p b.
[[nodiscard]] f32 block_peak(const std::vector<f32>& y, std::size_t b) {
	f32 top = 0.f;
	for (std::size_t i = b * kBlock; i < (b + 1) * kBlock; ++i) {
		top = std::max(top, std::abs(y[i]));
	}
	return top;
}

} // namespace

// clang-format off
describe pool_voice_chain_spec_body("BLEP voice pool stages", ${
	dsp::fp::FlushToZero ftz;
	it("lets a part take its own settings mid-note, from its phase", _ {
		const auto keep = [](std::size_t, auto&) { return false; };
		const auto lower = [](std::size_t b, auto& settings) {
			if (b != 20) {
				return false;
			}
			std::get<2>(settings).program = dsp::fp::Envelope::coefficients(
			    {.program = dsp::fp::adsr(40.f, 300.f, 0.2f, 200.f, dsp::fp::Curves{})});
			return true;
		};
		const std::vector<f32> a = owned_render(40, keep);
		const std::vector<f32> b = owned_render(40, lower);
		std::size_t differ = 0;
		for (std::size_t i = 0; i < 20 * kBlock; ++i) {
			differ += a[i] != b[i] ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
		// 300 samples of decay: sustain from block 11 on, 0.5 against 0.2
		expect(block_peak(b, 35) / block_peak(a, 35)).to_be_within(0.02f).of(0.4f);
	});

	it("shapes by the envelope at depth 1 and passes the gain alone at depth 0", _ {
		const auto keep = [](std::size_t, auto&) { return false; };
		const std::vector<f32> deep = owned_render(30, keep, 1.f);
		const std::vector<f32> flat = owned_render(30, keep, 0.f);
		// Over windows a saw's cycle fits in: at depth 1 the sustain's half, at depth 0 the same level throughout
		const auto window = [](const std::vector<f32>& y, std::size_t from) {
			f32 top = 0.f;
			for (std::size_t b = from; b < from + 5; ++b) {
				top = std::max(top, block_peak(y, b));
			}
			return top;
		};
		expect(window(deep, 25) / window(flat, 25)).to_be_within(0.01f).of(0.5f);
		expect(window(flat, 25) / window(flat, 15)).to_be_within(0.01f).of(1.f);
	});

	it("renders a part through the stages as the voice slice's Mono chain, bit for bit", _ {
		const BlepVoiceControls controls{.frequency = 0.0137f, .width = 0.3f, .cutoff = 0.08f, .q = 1.8f, .gain = 0.7f};
		for (std::size_t which = 0; which < 3; ++which) {
			for (const auto mode : {dsp::fp::BlepOscillator::Mode::SAW, dsp::fp::BlepOscillator::Mode::PULSE}) {
				const BlepVoiceSound sound{.oscillator = mode, .envelope = {.program = program(which)}};
				Solo solo{shared_for(sound), settings_for(sound), NoteOn{}};
				Solo::Blocks blocks{};
				write_blocks(controls, blocks);
				dsp::Mono<SliceVoice> mono;
				mono.configure(SliceVoice::Settings{
				    dsp::fp::BlepOscillator::Settings{.frequency = controls.frequency, .width = controls.width, .mode = mode},
				    dsp::fp::Svf::Settings{.cutoff = controls.cutoff, .q = controls.q, .mode = dsp::fp::Svf::Mode::LOW_PASS},
				    VcaEnv::Settings{.envelope = {.program = program(which)}, .gain = controls.gain}});
				mono.reset();
				mono.template on<dsp::part_event<2, &VcaEnv::gate_on>>();
				std::array<f32, kBlock> want{};
				std::size_t mismatches = 0;
				bool audible = false;
				for (std::size_t b = 0; b < 24; ++b) {
					if (b == 12) {
						solo.release();
						mono.template on<dsp::part_event<2, &VcaEnv::gate_off>>();
					}
					mono.render_block(dsp::fp::Buffer{want});
					const std::array<f32, kBlock> got = solo.block(blocks);
					for (std::size_t i = 0; i < kBlock; ++i) {
						if (got[i] != want[i]) { ++mismatches; }
						audible = audible || want[i] != 0.f;
					}
				}
				expect(mismatches).to_equal(std::size_t{0});
				expect(audible).to_equal(true);
			}
		}
	});
	it("renders a value-initialised lane as silence, block after block", _ {
		using V = dsp::Pack<f32, 4>;
		const auto shared = shared_for({.envelope = {.program = program(0)}});
		BlepStage::BlockT<V> osc_block{};
		BlepStage::StateT<V> osc_state{};
		SvfStage::BlockT<V> svf_block{};
		SvfStage::StateT<V> svf_state{};
		AmpStage::CoefficientsT<V> amp_coefficients{};
		AmpStage::BlockT<V> amp_block{};
		AmpStage::StateT<V> amp_state{};
		std::array<V, kBlock> io{};
		std::size_t loud = 0;
		for (int b = 0; b < 8; ++b) {
			BlepStage::render_block(std::get<0>(shared), NoCoefficients<V>{}, osc_block, osc_state, std::span<V>{io});
			SvfStage::render_block(std::get<1>(shared), NoCoefficients<V>{}, svf_block, svf_state, std::span<V>{io});
			AmpStage::render_block(std::get<2>(shared), amp_coefficients, amp_block, amp_state, std::span<V>{io});
			for (const V& y : io) {
				for (std::size_t l = 0; l < 4; ++l) {
					if (y.get(l) != 0.f) { ++loud; }
				}
			}
		}
		expect(loud).to_equal(std::size_t{0});
		expect(AmpStage::finished(dsp::get_lane<AmpStage::StateT<f32>>(amp_state, 2))).to_equal(true);
	});
	it("finishes after its release, and not before", _ {
		const AmpStage::Shared shared{};
		const AmpStage::SettingsT settings{
		    .program = dsp::fp::Envelope::coefficients({.program = dsp::fp::adsr(10.f, 10.f, 0.5f, 50.f, {})})};
		const AmpStage::CoefficientsT<f32> c = AmpStage::coefficients(shared, settings, {});
		std::array<f32, kBlock> io{};
		auto render = [&](AmpStage::StateT<f32>& s) {
			io.fill(1.f);
			AmpStage::render_block(shared, c, AmpStage::BlockT<f32>{.gain = 1.f}, s, std::span<f32>{io});
		};
		AmpStage::StateT<f32> released = AmpStage::start(shared, settings, {});
		render(released);
		expect(AmpStage::finished(released)).to_equal(false);
		AmpStage::release(shared, c, released, 0);
		render(released); // 32 of the release's 50 samples
		expect(AmpStage::finished(released)).to_equal(false);
		render(released);
		expect(AmpStage::finished(released)).to_equal(true);
	});
});
// clang-format on
DELUGE_SPEC(pool_voice_chain_spec, pool_voice_chain_spec_body)
