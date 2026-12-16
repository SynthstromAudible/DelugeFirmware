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

#include "effects/chain.h"
#include "effects/words.h"

#include <cstddef>
#include <string_view>
#include <utility>

#include <cppspec.hpp>

using namespace deluge::effects;

// clang-format off
describe filter_words("the filter types and families", ${
	it("orders the filter types as the file words name them", _ {
		expect(std::to_underlying(FilterType::Lpf)).to_equal(0);
		expect(std::to_underlying(FilterType::Hpf)).to_equal(1);
		expect(std::to_underlying(FilterType::Eq)).to_equal(2);
		expect(kFilterTypeWords[std::to_underlying(FilterType::Lpf)]).to_equal(std::string_view("lpf"));
		expect(kFilterTypeWords[std::to_underlying(FilterType::Hpf)]).to_equal(std::string_view("hpf"));
		expect(kFilterTypeWords[std::to_underlying(FilterType::Eq)]).to_equal(std::string_view("eq"));
		expect(kNumFilterTypes).to_equal(3);
	});
	it("puts the ladder modes in the ladder families and the SVF modes in the SVF family", _ {
		expect(filter_family(LpfMode::Transistor12dB)).to_equal(FilterFamily::LpLadder);
		expect(filter_family(LpfMode::Transistor24dB)).to_equal(FilterFamily::LpLadder);
		expect(filter_family(LpfMode::Transistor24dBDrive)).to_equal(FilterFamily::LpLadder);
		expect(filter_family(LpfMode::SvfBand)).to_equal(FilterFamily::Svf);
		expect(filter_family(LpfMode::SvfNotch)).to_equal(FilterFamily::Svf);
		expect(filter_family(LpfMode::Off)).to_equal(FilterFamily::None);
		expect(filter_family(HpfMode::SvfBand)).to_equal(FilterFamily::Svf);
		expect(filter_family(HpfMode::SvfNotch)).to_equal(FilterFamily::Svf);
		expect(filter_family(HpfMode::HpLadder)).to_equal(FilterFamily::HpLadder);
		expect(filter_family(HpfMode::Off)).to_equal(FilterFamily::None);
	});
	it("each filter's words round-trip", _ {
		for (const LpfMode mode : kLpfModes) {
			expect(parse_lpf_mode(to_string(mode))).to_equal(mode);
		}
		expect(parse_lpf_mode(to_string(LpfMode::Off))).to_equal(LpfMode::Off);
		for (const HpfMode mode : kHpfModes) {
			expect(parse_hpf_mode(to_string(mode))).to_equal(mode);
		}
		expect(parse_hpf_mode(to_string(HpfMode::Off))).to_equal(HpfMode::Off);
	});
	it("a word a filter lacks loads as Off", _ {
		expect(parse_hpf_mode("24dB")).to_equal(HpfMode::Off);
		expect(parse_lpf_mode("HPLadder")).to_equal(LpfMode::Off);
		expect(parse_lpf_mode("flanger")).to_equal(LpfMode::Off);
		expect(parse_hpf_mode("LPG")).to_equal(HpfMode::Off);
	});
	it("lists each filter's modes in its menu's order", _ {
		expect(kLpfModes.size()).to_equal(std::size_t{5});
		expect(kHpfModes.size()).to_equal(std::size_t{3});
		for (std::size_t i = 0; i < kLpfModes.size(); ++i) {
			expect(std::size_t{std::to_underlying(kLpfModes[i])}).to_equal(i);
		}
		for (std::size_t i = 0; i < kHpfModes.size(); ++i) {
			expect(std::size_t{std::to_underlying(kHpfModes[i])}).to_equal(i);
		}
	});
	it("cycling keeps today's order", _ {
		expect(next_mode(LpfMode::Transistor12dB)).to_equal(LpfMode::Transistor24dB);
		expect(next_mode(LpfMode::SvfNotch)).to_equal(LpfMode::Transistor12dB);
		expect(next_mode(LpfMode::Off)).to_equal(LpfMode::Transistor24dBDrive);
		expect(next_mode(HpfMode::SvfBand)).to_equal(HpfMode::SvfNotch);
		expect(next_mode(HpfMode::HpLadder)).to_equal(HpfMode::SvfBand);
		expect(next_mode(HpfMode::Off)).to_equal(HpfMode::SvfNotch);
	});
	it("orders the families ladder, SVF, high-pass ladder, none", _ {
		expect(std::to_underlying(FilterFamily::LpLadder)).to_equal(0);
		expect(std::to_underlying(FilterFamily::Svf)).to_equal(1);
		expect(std::to_underlying(FilterFamily::HpLadder)).to_equal(2);
		expect(std::to_underlying(FilterFamily::None)).to_equal(3);
	});
});

CPPSPEC_SPEC(filter_words)
// clang-format on
