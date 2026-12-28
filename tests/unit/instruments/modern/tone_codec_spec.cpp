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
// missing key or an unknown word keeps the default. And each row's sound reads back every choice it saves.

import deluge.serialization.value;

#include <string>

#include <cppspec.hpp>

import deluge.dsp.fp.warp;
import deluge.instruments.modern.audio.pool;
import deluge.instruments.modern.audio.rows;
import deluge.instruments.modern.codec;

namespace {
using namespace deluge::instruments::modern::audio::rows;
using namespace deluge::instruments::modern::codec;
namespace pool = deluge::instruments::modern::audio::pool;
namespace ser = deluge::serialization;

[[nodiscard]] pool::ToneSound round_trip(const pool::ToneSound& tone) {
	auto map = ser::Value::make_map();
	encode_tone(tone, map);
	pool::ToneSound back{};
	decode_tone(map, back);
	return back;
}
} // namespace

// clang-format off
describe tone_codec("a row sound's tone codec", ${
	it("writes nothing for the defaults", _ {
		auto map = ser::Value::make_map();
		encode_tone(pool::ToneSound{}, map);
		const ser::Value* none = nullptr;
		expect(map.find("shaper")).to_equal(none);
		expect(map.find("filterAmp")).to_equal(none);
	});

	it("round trips every kind and path", _ {
		for (const auto shaper : {pool::ShaperKind::None, pool::ShaperKind::Fold, pool::ShaperKind::Fold2,
		                          pool::ShaperKind::Parabolic, pool::ShaperKind::Table, pool::ShaperKind::Crush,
		                          pool::ShaperKind::Drive}) {
			for (const auto path : {pool::FilterAmpPath::SvfAmp, pool::FilterAmpPath::LpgFollow,
			                        pool::FilterAmpPath::LpgStrike}) {
				const pool::ToneSound tone{.shaper = shaper, .filter_amp = path};
				const pool::ToneSound back = round_trip(tone);
				expect(static_cast<int>(back.shaper)).to_equal(static_cast<int>(shaper));
				expect(static_cast<int>(back.filter_amp)).to_equal(static_cast<int>(path));
			}
		}
	});

	it("keeps the default on a missing key and on an unknown word, and reads the other key", _ {
		auto map = ser::Value::make_map();
		map.set("shaper", ser::Value::make_text(std::string{"wobble"}));
		map.set("filterAmp", ser::Value::make_text(std::string{"lpgStrike"}));
		pool::ToneSound tone{};
		decode_tone(map, tone);
		expect(static_cast<int>(tone.shaper)).to_equal(static_cast<int>(pool::ShaperKind::None));
		expect(static_cast<int>(tone.filter_amp)).to_equal(static_cast<int>(pool::FilterAmpPath::LpgStrike));
		pool::ToneSound kept{.shaper = pool::ShaperKind::Fold};
		decode_tone(ser::Value::make_map(), kept);
		expect(static_cast<int>(kept.shaper)).to_equal(static_cast<int>(pool::ShaperKind::Fold));
	});

	context("each row's sound", _ {
		it("reads back every choice it saves", _ {
			namespace warp = deluge::dsp::fp::warp;
			pool::WarpSound warp_sound{.noise = true, .tone = {pool::ShaperKind::Drive, pool::FilterAmpPath::LpgFollow}};
			warp_sound.osc[0] = {.shape = warp::Shape::TRIANGLE,
			                     .slots = {{{warp::Mode::FM_PHASE, pool::Modulator::Self},
			                                {warp::Mode::SYNC_HARD, pool::Modulator::Noise}}},
			                     .super_count = 3};
			warp_sound.osc[1] = {.shape = warp::Shape::PULSE,
			                     .slots = {{{warp::Mode::FM_LINEAR, pool::Modulator::Sine},
			                                {warp::Mode::SCAN, pool::Modulator::Self}}},
			                     .super_count = 2};
			pool::WarpSound warp_back{};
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

			pool::WfmSound wfm_sound{.tone = {pool::ShaperKind::Table, pool::FilterAmpPath::LpgStrike}};
			for (std::size_t k = 0; k < pool::kWfmOps; ++k) {
				wfm_sound.ops[k] = {.on = k % 2 == 0,
				                    .shape = k % 3 == 0 ? pool::WfmShape::Wavetable : pool::WfmShape::Sine,
				                    .fixed = k % 2 == 1};
				wfm_sound.phase_cells[k][(k + 1) % pool::kWfmOps] = true;
				wfm_sound.position_cells[(k + 2) % pool::kWfmOps][k] = true;
			}
			pool::WfmSound wfm_back{};
			expect(RowCodec<WfmRow>::decode(RowCodec<WfmRow>::encode(wfm_sound), wfm_back)).to_be_true();
			for (std::size_t k = 0; k < pool::kWfmOps; ++k) {
				expect(wfm_back.ops[k].on).to_equal(wfm_sound.ops[k].on);
				expect(static_cast<int>(wfm_back.ops[k].shape)).to_equal(static_cast<int>(wfm_sound.ops[k].shape));
				expect(wfm_back.ops[k].fixed).to_equal(wfm_sound.ops[k].fixed);
			}
			expect(wfm_back.phase_cells).to_equal(wfm_sound.phase_cells);
			expect(wfm_back.position_cells).to_equal(wfm_sound.position_cells);
			expect(wfm_back.tone).to_equal(wfm_sound.tone);

			const pool::ResonatorSound resonator_sound{.exciter = pool::ExciterKind::Mallet,
			                                          .resonator = pool::ResonatorKind::Bowed,
			                                          .tone = {pool::ShaperKind::Fold2, pool::FilterAmpPath::LpgStrike}};
			pool::ResonatorSound resonator_back{};
			expect(RowCodec<ResonatorRow>::decode(RowCodec<ResonatorRow>::encode(resonator_sound), resonator_back)).to_be_true();
			expect(resonator_back).to_equal(resonator_sound);
		});
	});
});
// clang-format on

CPPSPEC_SPEC(tone_codec)
