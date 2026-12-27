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

// A row sound's tone in its saved state: nothing written for the defaults, every kind and path round trips, and a
// missing key or an unknown word keeps the default.

#include "serialization/value.h"

#include <string>

#include <cppspec.hpp>

import deluge.dsp.fp.warp;
import deluge.instruments.modern.audio.pool;
import deluge.instruments.modern.audio.rows;
import deluge.instruments.modern.codec;

namespace {
using namespace deluge::instruments::modern::audio::rows;
using namespace deluge::instruments::modern::codec;
namespace sfp = deluge::instruments::modern::audio::pool;
namespace ser = deluge::serialization;

[[nodiscard]] sfp::ToneSound round_trip(const sfp::ToneSound& tone) {
	auto map = ser::Value::make_map();
	encode_tone(tone, map);
	sfp::ToneSound back{};
	decode_tone(map, back);
	return back;
}
} // namespace

// clang-format off
describe tone_codec("a row sound's tone codec", ${
	it("writes nothing for the defaults", _ {
		auto map = ser::Value::make_map();
		encode_tone(sfp::ToneSound{}, map);
		const ser::Value* none = nullptr;
		expect(map.find("shaper")).to_equal(none);
		expect(map.find("filterAmp")).to_equal(none);
	});

	it("round trips every kind and path", _ {
		for (const auto shaper : {sfp::ShaperKind::None, sfp::ShaperKind::Fold, sfp::ShaperKind::Fold2,
		                          sfp::ShaperKind::Parabolic, sfp::ShaperKind::Table, sfp::ShaperKind::Crush,
		                          sfp::ShaperKind::Drive}) {
			for (const auto path : {sfp::FilterAmpPath::SvfAmp, sfp::FilterAmpPath::LpgFollow,
			                        sfp::FilterAmpPath::LpgStrike}) {
				const sfp::ToneSound tone{.shaper = shaper, .filter_amp = path};
				const sfp::ToneSound back = round_trip(tone);
				expect(static_cast<int>(back.shaper)).to_equal(static_cast<int>(shaper));
				expect(static_cast<int>(back.filter_amp)).to_equal(static_cast<int>(path));
			}
		}
	});

	it("keeps the default on a missing key and on an unknown word, and reads the other key", _ {
		auto map = ser::Value::make_map();
		map.set("shaper", ser::Value::make_text(std::string{"wobble"}));
		map.set("filterAmp", ser::Value::make_text(std::string{"lpgStrike"}));
		sfp::ToneSound tone{};
		decode_tone(map, tone);
		expect(static_cast<int>(tone.shaper)).to_equal(static_cast<int>(sfp::ShaperKind::None));
		expect(static_cast<int>(tone.filter_amp)).to_equal(static_cast<int>(sfp::FilterAmpPath::LpgStrike));
		sfp::ToneSound kept{.shaper = sfp::ShaperKind::Fold};
		decode_tone(ser::Value::make_map(), kept);
		expect(static_cast<int>(kept.shaper)).to_equal(static_cast<int>(sfp::ShaperKind::Fold));
	});

	context("each row's sound", _ {
		it("reads back every choice it saves", _ {
			namespace warp = deluge::dsp::fp::warp;
			sfp::WarpSound warp_sound{.noise = true, .tone = {sfp::ShaperKind::Drive, sfp::FilterAmpPath::LpgFollow}};
			warp_sound.osc[0] = {.shape = warp::Shape::TRIANGLE,
			                     .slots = {{{warp::Mode::FM_PHASE, sfp::Modulator::Self},
			                                {warp::Mode::SYNC_HARD, sfp::Modulator::Noise}}},
			                     .super_count = 3};
			warp_sound.osc[1] = {.shape = warp::Shape::PULSE,
			                     .slots = {{{warp::Mode::FM_LINEAR, sfp::Modulator::Sine},
			                                {warp::Mode::SCAN, sfp::Modulator::Self}}},
			                     .super_count = 2};
			sfp::WarpSound warp_back{};
			expect(RowCodec<WarpRow>::decode(RowCodec<WarpRow>::encode(warp_sound), warp_back)).to_be_true();
			for (std::size_t k = 0; k < 2; ++k) {
				expect(static_cast<int>(warp_back.osc[k].shape)).to_equal(static_cast<int>(warp_sound.osc[k].shape));
				expect(static_cast<int>(warp_back.osc[k].super_count)).to_equal(warp_sound.osc[k].super_count);
				for (std::size_t s = 0; s < 2; ++s) {
					expect(static_cast<int>(warp_back.osc[k].slots[s].mode))
					    .to_equal(static_cast<int>(warp_sound.osc[k].slots[s].mode));
					expect(static_cast<int>(warp_back.osc[k].slots[s].modulator))
					    .to_equal(static_cast<int>(warp_sound.osc[k].slots[s].modulator));
				}
			}
			expect(warp_back.noise).to_be_true();
			expect(warp_back.tone).to_equal(warp_sound.tone);

			sfp::WfmSound wfm_sound{.tone = {sfp::ShaperKind::Table, sfp::FilterAmpPath::LpgStrike}};
			for (std::size_t k = 0; k < sfp::kWfmOps; ++k) {
				wfm_sound.ops[k] = {.on = k % 2 == 0,
				                    .shape = k % 3 == 0 ? sfp::WfmShape::Wavetable : sfp::WfmShape::Sine,
				                    .fixed = k % 2 == 1};
				wfm_sound.phase_cells[k][(k + 1) % sfp::kWfmOps] = true;
				wfm_sound.position_cells[(k + 2) % sfp::kWfmOps][k] = true;
			}
			sfp::WfmSound wfm_back{};
			expect(RowCodec<WfmRow>::decode(RowCodec<WfmRow>::encode(wfm_sound), wfm_back)).to_be_true();
			for (std::size_t k = 0; k < sfp::kWfmOps; ++k) {
				expect(wfm_back.ops[k].on).to_equal(wfm_sound.ops[k].on);
				expect(static_cast<int>(wfm_back.ops[k].shape)).to_equal(static_cast<int>(wfm_sound.ops[k].shape));
				expect(wfm_back.ops[k].fixed).to_equal(wfm_sound.ops[k].fixed);
			}
			expect(wfm_back.phase_cells).to_equal(wfm_sound.phase_cells);
			expect(wfm_back.position_cells).to_equal(wfm_sound.position_cells);
			expect(wfm_back.tone).to_equal(wfm_sound.tone);

			const sfp::ResonatorSound resonator_sound{.exciter = sfp::ExciterKind::Mallet,
			                                          .resonator = sfp::ResonatorKind::Bowed,
			                                          .tone = {sfp::ShaperKind::Fold2, sfp::FilterAmpPath::LpgStrike}};
			sfp::ResonatorSound resonator_back{};
			expect(RowCodec<ResonatorRow>::decode(RowCodec<ResonatorRow>::encode(resonator_sound), resonator_back)).to_be_true();
			expect(resonator_back).to_equal(resonator_sound);
		});
	});
});
// clang-format on

CPPSPEC_SPEC(tone_codec)
