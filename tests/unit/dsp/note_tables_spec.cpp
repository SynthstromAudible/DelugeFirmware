#include <array>
#include <cstdint>
#include <cstdlib>
#include <utility>

#include "util/lookuptables/lookuptables.h"

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.fixed.tables;
import deluge.instruments.classic.audio.controls;

using deluge::instruments::classic::audio::controls::split_octave;
namespace tables = deluge::dsp::fixed::tables;

namespace {
/// @p n's octave rounded down and the semitone within it, from the C library's division (which rounds towards zero).
std::pair<int32_t, int32_t> floor_split(int32_t n) {
	const std::div_t d = std::div(n, 12);
	return d.rem < 0 ? std::pair{d.quot - 1, d.rem + 12} : std::pair{d.quot, d.rem};
}
} // namespace

// clang-format off
describe note_tables("the note pitch tables", ${
	it("hold the words the app's lookup tables hold", _ {
		for (int32_t i = 0; i < 12; i++) {
			expect(tables::top_octave_increment(i).raw()).to_equal(noteFrequencyTable[i]);
			expect(tables::semitone_ratio(i).raw()).to_equal(noteIntervalTable[i]);
		}
	});
});

describe octave_split("a count of semitones split into octaves", ${
	it("rounds the octave down and keeps the semitone from 0 to 11, from 240 below", _ {
		for (int32_t n = -240; n <= 400; n++) {
			const auto split = split_octave(n);
			expect(std::pair{n, std::pair{split.octave, split.semitone}}).to_equal(std::pair{n, floor_split(n)});
		}
	});
});
// clang-format on

DELUGE_SPEC(note_tables_spec, note_tables, octave_split)
