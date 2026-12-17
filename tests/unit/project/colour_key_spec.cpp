// project::colour_offset_for: a new clip's or row's colour offset, a hash of the song's colour seed and the thing's
// key, so the same seed gives the same colours however many other random draws came before.
#include "project/colour_key.h"

#include <cstddef>
#include <cstdint>
#include <set>
#include <vector>

#include "project/topology/ids.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::project::ClipColourKey;
using deluge::project::ClipId;
using deluge::project::colour_offset_for;
using deluge::project::kClipColourMax;
using deluge::project::kHostColourSeed;
using deluge::project::KitRowColourKey;
using deluge::project::kRowColourMax;
using deluge::project::NoteRowId;
using deluge::project::PitchRowColourKey;

namespace {

ClipColourKey clip(uint32_t id) {
	return ClipColourKey{ClipId{id}};
}

PitchRowColourKey pitch_row(uint32_t clip_id, int32_t y) {
	return PitchRowColourKey{.clip = ClipId{clip_id}, .y = y};
}

KitRowColourKey kit_row(uint32_t id) {
	return KitRowColourKey{NoteRowId{id}};
}

} // namespace

// clang-format off
describe colour_key_spec_body("a new clip's or row's colour from its key", ${
	it("gives the same offset for the same seed and key", _ {
		expect(colour_offset_for(kHostColourSeed, clip(5), kClipColourMax))
		    .to_equal(colour_offset_for(kHostColourSeed, clip(5), kClipColourMax));
	});

	it("stays within 0..max", _ {
		std::vector<int16_t> bad;
		auto check = [&](int16_t v, int32_t max) {
			if (v < 0 || v > max) {
				bad.push_back(v);
			}
		};
		for (uint32_t i = 0; i < 10000; ++i) {
			check(colour_offset_for(kHostColourSeed, clip(i), kClipColourMax), kClipColourMax);
			check(colour_offset_for(kHostColourSeed, kit_row(i), kRowColourMax), kRowColourMax);
		}
		for (int32_t y = -200; y <= 200; ++y) {
			check(colour_offset_for(kHostColourSeed, pitch_row(1, y), kRowColourMax), kRowColourMax);
		}
		expect(bad).to_equal(std::vector<int16_t>{});
	});

	it("spreads neighbouring clip ids across the range", _ {
		std::set<int16_t> distinct;
		for (uint32_t i = 1; i <= 72; ++i) {
			distinct.insert(colour_offset_for(kHostColourSeed, clip(i), kClipColourMax));
		}
		expect(distinct.size()).to_be_greater_than(std::size_t{39});
	});

	it("keeps the key kinds apart", _ {
		int32_t clip_vs_pitch = 0;
		int32_t clip_vs_kit = 0;
		for (uint32_t i = 0; i < 1000; ++i) {
			const int16_t c = colour_offset_for(kHostColourSeed, clip(i), kRowColourMax);
			clip_vs_pitch += c == colour_offset_for(kHostColourSeed, pitch_row(i, 0), kRowColourMax) ? 1 : 0;
			clip_vs_kit += c == colour_offset_for(kHostColourSeed, kit_row(i), kRowColourMax) ? 1 : 0;
		}
		expect(clip_vs_pitch).to_be_less_than(40);
		expect(clip_vs_kit).to_be_less_than(40);
	});

	it("moves with the seed", _ {
		int32_t differing = 0;
		for (uint32_t i = 1; i <= 72; ++i) {
			differing += colour_offset_for(1, clip(i), kClipColourMax) != colour_offset_for(2, clip(i), kClipColourMax)
			                 ? 1
			                 : 0;
		}
		expect(differing).to_be_greater_than(59);
	});

	it("pins its values", _ {
		const std::vector<int16_t> pinned{
		    colour_offset_for(kHostColourSeed, clip(1), kClipColourMax),
		    colour_offset_for(kHostColourSeed, pitch_row(1, 60), kRowColourMax),
		    colour_offset_for(kHostColourSeed, kit_row(1), kRowColourMax),
		};
		expect(pinned).to_equal(std::vector<int16_t>{68, 37, 31});
	});
});
// clang-format on

DELUGE_SPEC(colour_key_spec, colour_key_spec_body)
