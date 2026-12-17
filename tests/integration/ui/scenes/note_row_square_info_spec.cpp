/// @file
/// @brief `NoteRow::getRowSquareInfo` over a window's square edges: the sixteen squares a row shows, for zooms from a
///        tick to a bar, scrolls on and off a page, triplets on and off, a row as long as the clip and one shorter
///        than the screen. The expected squares are the clip view's answers, frozen in
///        `tests/golden/ui/note_row_oracle/square_info.txt`; with `SQUARE_INFO_DUMP` set, the spec writes what it got
///        to that path.

#include "board_layout.hpp"
#include "support/song_fixture.h"

#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "ui/scenes/timeline/timeline.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <span>
#include <sstream>
#include <string>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace spec = deluge::ui::scenes::spec;

namespace {

/// @brief One note of the spec's rows.
struct NoteSpec {
	int32_t pos;
	int32_t length;
	int32_t velocity;
	int32_t probability;
};

/// @brief The long row: notes on and between squares at every zoom, a head whose tail reaches the next square's note,
///        two notes in one square at the wider zooms, a tail across many squares, notes past the first page.
constexpr std::array kLongRow{NoteSpec{0, 24, 100, 20},   NoteSpec{50, 10, 64, 20},   NoteSpec{96, 4, 80, 15},
                              NoteSpec{100, 3, 30, 20},   NoteSpec{103, 250, 50, 20}, NoteSpec{400, 48, 127, 10},
                              NoteSpec{1600, 96, 90, 20}, NoteSpec{3000, 400, 70, 5}, NoteSpec{5000, 10, 110, 20}};
/// @brief The short row: a note whose tail runs past the row's end.
constexpr std::array kShortRow{NoteSpec{0, 12, 90, 20}, NoteSpec{96, 200, 60, 20}};
constexpr int32_t kLongLength = 6144;
constexpr int32_t kShortLength = 192;

constexpr std::array<uint32_t, 5> kZooms{3, 48, 96, 384, 3072};
constexpr std::array<int32_t, 3> kScrolls{0, 96, 1536};

void fill(NoteRow& row, std::span<const NoteSpec> notes) {
	for (const NoteSpec& n : notes) {
		if (const auto at = row.notes.insertSorted(n.pos); at.has_value()) {
			row.notes[*at].setLength(n.length);
			row.notes[*at].setVelocity(n.velocity);
			row.notes[*at].setProbability(n.probability);
		}
	}
}

/// @brief The window's name: zoom, scroll, triplets.
[[nodiscard]] std::string window_name(uint32_t zoom, int32_t scroll, bool triplets) {
	return std::format("z{} s{} t{}", zoom, scroll, triplets ? 1 : 0);
}

/// @brief The sixteen squares, one `type/notes/velocity/probability/fill/start-end/first` a square.
[[nodiscard]] std::string squares_text(NoteRow& row, const std::array<SquareInfo, kDisplayWidth>& info) {
	std::string out;
	for (const SquareInfo& s : info) {
		const int32_t first = s.firstNote == nullptr ? -1 : static_cast<int32_t>(s.firstNote - &row.notes[0]);
		out += std::format("{}/{}/{}/{}/{}/{}-{}/{} ", s.squareType, s.numNotes, s.averageVelocity, s.probability,
		                   s.fill, s.squareStartPos, s.squareEndPos, first);
	}
	return out;
}

/// @brief The frozen squares.
[[nodiscard]] std::string frozen() {
	std::ifstream in{std::filesystem::path{GOLDEN_ROOT} / "ui" / "note_row_oracle" / "square_info.txt"};
	std::stringstream text;
	text << in.rdbuf();
	return text.str();
}

} // namespace

// clang-format off
describe note_row_square_info("model/note NoteRow::getRowSquareInfo over a window's square edges", $ {
	it("answers the clip view's squares for every window, for a row as long as the clip and one shorter", _ {
		spec::SongFixture f = spec::make_synth_song();
		(void)f.clip->noteRows.insertNoteRowAtIndex(0);
		(void)f.clip->noteRows.insertNoteRowAtIndex(1); // may move the first: both are found after
		NoteRow* long_row = &f.clip->noteRows[0];
		NoteRow* short_row = &f.clip->noteRows[1];
		fill(*long_row, kLongRow);
		fill(*short_row, kShortRow);
		std::string got;
		for (const bool triplets : {false, true}) {
			for (const uint32_t zoom : kZooms) {
				for (const int32_t scroll : kScrolls) {
					deluge::ui::scenes::timeline::TimelineState window;
					window.x_zoom = zoom;
					window.x_scroll = scroll;
					window.triplets_on = triplets;
					window.triplets_level = zoom * 4 / 3;
					for (auto [row, length] : {std::pair{long_row, kLongLength}, std::pair{short_row, kShortLength}}) {
						std::array<SquareInfo, kDisplayWidth> info{};
						row->getRowSquareInfo(length, window.square_edges(), info);
						got += window_name(zoom, scroll, triplets) + std::format(" len{}: ", length)
						       + squares_text(*row, info) + "\n";
					}
				}
			}
		}
		if (const char* dump = std::getenv("SQUARE_INFO_DUMP"); dump != nullptr) {
			std::ofstream{dump} << got;
		}
		expect(got).to_equal(frozen());
	});
});
// clang-format on

DELUGE_SPEC(note_row_square_info_spec, note_row_square_info)
