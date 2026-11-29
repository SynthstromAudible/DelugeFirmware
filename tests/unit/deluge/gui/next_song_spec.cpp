/// @file
/// @brief The MIDI next-song command's pick: the neighbour of the current song in its folder, in the browsers' order,
///        wrapping at either end.

#include "gui/ui/load/next_song.h"
#include "util/name_compare.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

bool browsers_order(std::string_view a, std::string_view b) {
	shouldInterpretNoteNames = false;
	octaveStartsFromA = false;
	return strcmpspecial(std::string{a}.c_str(), std::string{b}.c_str()) < 0;
}

/// The pick from @p folder, in the order the card's directory read passes it.
std::optional<std::string> pick(std::string_view current, int8_t direction, const std::vector<std::string>& folder) {
	NextSong next{current, direction, &browsers_order};
	for (const std::string& name : folder) {
		next.observe(name);
	}
	return next.pick();
}

const std::vector<std::string> kFolder{"SONG010.XML", "SONG002.XML", "MY_SONG.json", "SONG001.XML"};

} // namespace

// clang-format off
describe next_song_group("next song", ${
	it("picks the next song in the browsers' order, whatever order the card reads them in", _ {
		expect(pick("SONG001.XML", 1, kFolder)).to_equal(std::optional<std::string>{"SONG002.XML"});
		expect(pick("SONG002.XML", 1, kFolder)).to_equal(std::optional<std::string>{"SONG010.XML"});
	});

	it("wraps from the last to the first", _ {
		expect(pick("SONG010.XML", 1, kFolder)).to_equal(std::optional<std::string>{"MY_SONG.json"});
	});

	it("picks the one before, and wraps from the first to the last", _ {
		expect(pick("SONG002.XML", -1, kFolder)).to_equal(std::optional<std::string>{"SONG001.XML"});
		expect(pick("MY_SONG.json", -1, kFolder)).to_equal(std::optional<std::string>{"SONG010.XML"});
	});

	it("starts from where a song no longer on the card would sort", _ {
		expect(pick("SONG005.XML", 1, kFolder)).to_equal(std::optional<std::string>{"SONG010.XML"});
	});

	it("wraps a song alone in its folder back onto itself, and offers nothing from an empty folder", _ {
		expect(pick("SONG001.XML", 1, {"SONG001.XML"})).to_equal(std::optional<std::string>{"SONG001.XML"});
		expect(pick("SONG001.XML", -1, {"SONG001.XML"})).to_equal(std::optional<std::string>{"SONG001.XML"});
		expect(pick("SONG001.XML", 1, {})).to_equal(std::optional<std::string>{});
	});
});
// clang-format on

DELUGE_SPEC(next_song_spec, next_song_group)
