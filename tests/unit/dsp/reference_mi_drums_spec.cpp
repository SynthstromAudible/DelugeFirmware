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

// The vendored MI drums (reference_mi_drums.h) against MI's upstream code, built from mutable-eurorack and pinned here:
// 24000 samples per drum, one trigger at 0, rendered in MI's 4-sample blocks from a freshly zeroed object with the
// stmlib generator seeded to 0x21. Full mode at {32768, 32768, 32768, 32768}; half mode at {20000, 45000}.

#include "reference_mi_drums.h"

#include <array>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "support/spec_main.h"

using namespace deluge::dsp::test::mi_drums_ref;

namespace {

/// @brief FNV-1a over the samples, each widened to 32 bits.
uint32_t fnv(std::span<const int16_t> v) {
	uint32_t h = 2166136261U;
	for (const int16_t x : v) {
		h = (h ^ static_cast<uint32_t>(static_cast<int32_t>(x))) * 16777619U;
	}
	return h;
}

struct Pin {
	Drum drum;
	bool half;
	uint32_t digest;
	std::array<int16_t, 8> head;
};

constexpr std::array<Pin, 9> kPins{{
    {Drum::BASS, false, 0x79F8EDD4, {9083, 14998, 18930, 21611, 23493, 24859, 25885, 26683}},
    {Drum::SNARE, false, 0xA8B4FF8A, {21662, 17592, 18000, 12196, 14292, 14570, 6121, 4945}},
    {Drum::HAT, false, 0xCADC0185, {0, 0, 0, 0, 0, 0, 0, 0}},
    {Drum::FM_BD, false, 0x6F221B83, {0, 0, 0, 16649, 28666, 32709, 27660, 11994}},
    {Drum::FM_SD, false, 0x6F221B83, {0, 0, 0, 16649, 28666, 32709, 27660, 11994}},
    {Drum::BASS, true, 0x57AEB07F, {3054, 5839, 8373, 10673, 12758, 14646, 16354, 17898}},
    {Drum::SNARE, true, 0x5E5497B2, {26618, 21670, 22299, 14274, 16936, 17099, 5367, 3545}},
    {Drum::FM_BD, true, 0xCDC0A7A7, {0, 0, 0, 1759, 3508, 5239, 6945, 8668}},
    {Drum::FM_SD, true, 0xA02D127C, {6023, 6575, 10032, -1944, 10574, 9334, -7523, 474}},
}};

} // namespace

// clang-format off
describe reference_mi_drums_spec_body("the vendored MI drums", ${
	it("each drum matches MI's upstream code bit for bit", _ {
		constexpr std::array<uint32_t, 1> kTrigger{0};
		for (const Pin& pin : kPins) {
			const std::array<uint16_t, 4> params = pin.half ? std::array<uint16_t, 4>{20000, 45000, 0, 0}
			                                                : std::array<uint16_t, 4>{32768, 32768, 32768, 32768};
			const std::vector<int16_t> out = render(pin.drum, params, pin.half, kTrigger, 24000);
			expect(out.size()).to_equal(std::size_t{24000});
			expect(fnv(out)).to_equal(pin.digest);
			for (std::size_t i = 0; i < pin.head.size(); ++i) {
				expect(out[i]).to_equal(pin.head[i]);
			}
		}
	});

	it("an injected noise source replaces stmlib's generator", _ {
		struct Silence final : NoiseSource {
			int16_t next() override { return 0; }
		};
		Silence silence;
		constexpr std::array<uint32_t, 1> kTrigger{0};
		const std::vector<int16_t> quiet = render(Drum::SNARE, {32768, 0, 0, 32768}, false, kTrigger, 4800, &silence);
		const std::vector<int16_t> noisy = render(Drum::SNARE, {32768, 0, 0, 32768}, false, kTrigger, 4800);
		expect(fnv(quiet)).not_().to_equal(fnv(noisy));
	});
});
// clang-format on

DELUGE_SPEC(reference_mi_drums_spec, reference_mi_drums_spec_body)
