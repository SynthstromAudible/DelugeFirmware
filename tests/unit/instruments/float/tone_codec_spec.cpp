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

#include "instruments/float/rows/tone_codec.h"
#include "serialization/tree.h"
#include "synth/pool/tone.h"

#include <cppspec.hpp>
#include <string>

#include "support/spec_main.h"

namespace {
using namespace deluge::instruments::fp;
namespace sfp = deluge::synth::fp;
namespace ser = deluge::serialization;

[[nodiscard]] sfp::ToneSound round_trip(const sfp::ToneSound& tone) {
	auto map = ser::Value::makeMap();
	encode_tone(tone, map);
	sfp::ToneSound back{};
	decode_tone(map, back);
	return back;
}
} // namespace

// clang-format off
describe tone_codec("a row sound's tone codec", ${
	it("writes nothing for the defaults", _ {
		auto map = ser::Value::makeMap();
		encode_tone(sfp::ToneSound{}, map);
		const ser::Value* none = nullptr;
		expect(map.find("shaper")).to_equal(none);
		expect(map.find("filterAmp")).to_equal(none);
	});

	it("round trips every kind and path", _ {
		for (const auto shaper : {sfp::ShaperKind::NONE, sfp::ShaperKind::FOLD, sfp::ShaperKind::FOLD_2,
		                          sfp::ShaperKind::PARABOLIC, sfp::ShaperKind::TABLE, sfp::ShaperKind::CRUSH,
		                          sfp::ShaperKind::DRIVE}) {
			for (const auto path : {sfp::FilterAmpPath::SVF_AMP, sfp::FilterAmpPath::LPG_FOLLOW,
			                        sfp::FilterAmpPath::LPG_STRIKE}) {
				const sfp::ToneSound tone{.shaper = shaper, .filter_amp = path};
				const sfp::ToneSound back = round_trip(tone);
				expect(static_cast<int>(back.shaper)).to_equal(static_cast<int>(shaper));
				expect(static_cast<int>(back.filter_amp)).to_equal(static_cast<int>(path));
			}
		}
	});

	it("keeps the default on a missing key and on an unknown word, and reads the other key", _ {
		auto map = ser::Value::makeMap();
		map.set("shaper", ser::Value::makeScalar(std::string{"wobble"}));
		map.set("filterAmp", ser::Value::makeScalar(std::string{"lpgStrike"}));
		sfp::ToneSound tone{};
		decode_tone(map, tone);
		expect(static_cast<int>(tone.shaper)).to_equal(static_cast<int>(sfp::ShaperKind::NONE));
		expect(static_cast<int>(tone.filter_amp)).to_equal(static_cast<int>(sfp::FilterAmpPath::LPG_STRIKE));
		sfp::ToneSound kept{.shaper = sfp::ShaperKind::FOLD};
		decode_tone(ser::Value::makeMap(), kept);
		expect(static_cast<int>(kept.shaper)).to_equal(static_cast<int>(sfp::ShaperKind::FOLD));
	});
});
// clang-format on

CPPSPEC_SPEC(tone_codec)
