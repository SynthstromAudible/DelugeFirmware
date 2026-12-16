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

// The rows' tone chains at NONE and SVF_AMP against the chains they replaced, through the pool: the warp and WFM
// voices render bit for bit as WarpVoiceChain and WfmVoiceChain did, every block, as parts arrive mid-block, grow
// the banks from Mono to Poly4, and release.

#include "dsp/float/envelope/envelope.h"
#include "dsp/float/warp/warp_osc.h"
#include "instruments/float/engine_row.h"
#include "instruments/float/rows/warp_row.h"
#include "instruments/float/rows/wfm_row.h"
#include "synth/pool/blep_voice.h"
#include "synth/pool/owned_pool.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "synth/pool/stage.h"
#include "synth/pool/voice_pool.h"
#include "synth/pool/warp_voice.h"
#include "synth/pool/wfm_voice.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

namespace {
using namespace deluge::instruments::fp;
namespace sfp = deluge::synth::fp;

constexpr std::size_t kBlock = 64;
constexpr std::size_t kBlocks = 24;

template <class Row>
[[nodiscard]] std::vector<float> defaults() {
	std::vector<float> v;
	for (const auto& p : Row::params()) {
		v.push_back(p.default_value);
	}
	return v;
}

/// @brief What a block does: a note on at a sample (offset), or a release of the n-th note.
struct Event {
	std::size_t block;
	float note;     ///< A note on at this pitch, or 0 for a release.
	uint32_t at;    ///< The note on's sample in its block.
	std::size_t of; ///< The note a release ends.
};
constexpr std::array<Event, 6> kEvents{{
    {.block = 0, .note = 60.f, .at = 0, .of = 0},
    {.block = 2, .note = 64.f, .at = 37, .of = 0},
    {.block = 4, .note = 67.f, .at = 5, .of = 0},
    {.block = 5, .note = 71.f, .at = 50, .of = 0},
    {.block = 9, .note = 0.f, .at = 0, .of = 1},
    {.block = 12, .note = 0.f, .at = 0, .of = 0},
}};

/// @brief The left mix of @p Row's sound through its tone chain (@p tone) and, with @p old_chain, through the chain it
/// replaced, its blocks the tone chain's own: the source's, the SVF's from the filter/amp block, the amp's gain.
template <class Row, class OldChain>
[[nodiscard]] std::vector<float> render(const typename Row::Sound& sound, bool old_chain) {
	const RowContext rc{.sample_rate = 44100.f, .max_block = kBlock};
	const auto values = defaults<Row>();
	const typename Row::Shared shared = Row::shared_for(sound, values, rc);
	const auto program = deluge::dsp::fp::adsr(300.f, 2000.f, 0.6f, 1500.f, {});
	sfp::OwnedPool<typename Row::Chain, 8, kBlock> tone{Row::costs_for(sound)};
	sfp::OwnedPool<OldChain, 8, kBlock> old{Row::costs_for(sound)};
	tone.set_shared(shared);
	tone.set_settings(Row::settings_for(sound, program, rc));
	old.set_shared({std::get<0>(shared), sfp::SvfStage::Shared{}, sfp::AmpStage::Shared{}});
	old.set_settings(
	    {sfp::NoSettings{}, sfp::NoSettings{},
	     sfp::AmpStage::SettingsT{.program = deluge::dsp::fp::Envelope::coefficients({.program = program})}});
	std::vector<uint32_t> voices;
	std::vector<float> left(kBlocks * kBlock, 0.f);
	std::vector<float> right(kBlocks * kBlock, 0.f);
	const auto controls = [&](const auto& part, typename Row::Blocks& blocks) {
		const PartInput input{.on = part.on};
		Row::template controls<float>(shared, values, std::span<const PartInput, 1>{&input, 1}, rc, blocks);
	};
	for (std::size_t b = 0; b < kBlocks; ++b) {
		for (const Event& e : kEvents) {
			if (e.block != b) {
				continue;
			}
			if (e.note > 0.f) {
				const sfp::NoteOn on{.note = e.note, .velocity = 1.f, .offset = e.at};
				voices.push_back(old_chain ? old.note_on(on, static_cast<uint32_t>(voices.size() + 1))
				                           : tone.note_on(on, static_cast<uint32_t>(voices.size() + 1)));
			}
			else if (old_chain) {
				old.release(voices[e.of]);
			}
			else {
				tone.release(voices[e.of]);
			}
		}
		const auto l = std::span{left}.subspan(b * kBlock, kBlock);
		const auto r = std::span{right}.subspan(b * kBlock, kBlock);
		const auto gain = [](const auto&) { return sfp::StereoGain{.left = 1.f, .right = 1.f}; };
		if (old_chain) {
			old.render_into(
			    kBlock,
			    [&](const auto& part, auto& blocks) {
				    typename Row::Blocks t{};
				    controls(part, t);
				    std::get<0>(blocks) = std::get<0>(t);
				    std::get<1>(blocks) = std::get<2>(t).svf;
				    std::get<2>(blocks).gain = std::get<2>(t).gain;
			    },
			    gain, l, r);
		}
		else {
			tone.render_into(kBlock, controls, gain, l, r);
		}
	}
	return left;
}
} // namespace

// clang-format off
describe tone_chain("the rows' tone chains at NONE and SVF_AMP", ${
	it("render the warp voice as WarpVoiceChain did, bit for bit, through the pool", _ {
		WarpRow::prepare();
		sfp::WarpSound s;
		s.osc[0].slots[0] = sfp::WarpSlotSound{.mode = deluge::dsp::fp::warp::Mode::FM_PHASE};
		const std::vector<float> tone = render<WarpRow, sfp::WarpVoiceChain>(s, false);
		const std::vector<float> old = render<WarpRow, sfp::WarpVoiceChain>(s, true);
		expect(tone).to_equal(old);
		float peak = 0.f;
		for (const float y : tone) {
			peak = std::max(peak, y < 0.f ? -y : y);
		}
		expect(peak).to_be_greater_than(1e-3f);
	});

	it("render the WFM voice as WfmVoiceChain did, bit for bit, through the pool", _ {
		WfmRow::prepare();
		const sfp::WfmSound s{};
		const std::vector<float> tone = render<WfmRow, sfp::WfmVoiceChain>(s, false);
		const std::vector<float> old = render<WfmRow, sfp::WfmVoiceChain>(s, true);
		expect(tone).to_equal(old);
		float peak = 0.f;
		for (const float y : tone) {
			peak = std::max(peak, y < 0.f ? -y : y);
		}
		expect(peak).to_be_greater_than(1e-3f);
	});
});
// clang-format on

CPPSPEC_SPEC(tone_chain)
