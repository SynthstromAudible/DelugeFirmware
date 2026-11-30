#include "gui/ui/load/navigation_step.h"

#include <array>
#include <variant>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::gui;

namespace {
constexpr NavigationItem F{};                               // free
constexpr NavigationItem S{.isOld = false, .inSong = true}; // already in the song
constexpr NavigationItem O{.isOld = true, .inSong = true};  // the old instrument

void checkLand(auto& self, const NavigationDecision& d, int32_t index, int32_t wraps) {
	const Land* land = std::get_if<Land>(&d);
	expect(land).not_().to_be_null();
	if (land == nullptr) {
		return;
	}
	expect(land->index).to_equal(index);
	expect(land->wraps).to_equal(wraps);
}
} // namespace

// clang-format off
describe navigation_step_group("navigation step", ${
	// ── One preset on, landing where main's doPresetNavigation lands ─────────────
	it("forward lands on the entry after the listed old one", _ {
		const std::array items{F, O, F, F};
		checkLand(self, decideNavigation(items, 1, true, 1, false), 2, 0);
	});

	it("backward lands on the entry before it", _ {
		const std::array items{F, O, F, F};
		checkLand(self, decideNavigation(items, 1, true, -1, false), 0, 0);
	});

	it("steps from where an unlisted old name sorts", _ {
		const std::array items{F, F, F};
		checkLand(self, decideNavigation(items, 1, false, 1, false), 1, 0);
		checkLand(self, decideNavigation(items, 1, false, -1, false), 0, 0);
	});

	it("moves one entry whatever the turn's size", _ {
		const std::array items{F, F, F, F, F};
		checkLand(self, decideNavigation(items, 0, true, 3, false), 1, 0);
		checkLand(self, decideNavigation(items, 4, true, -3, false), 3, 0);
	});

	it("gets out of an empty folder", _ {
		const std::array<NavigationItem, 0> items{};
		expect(std::holds_alternative<GetOut>(decideNavigation(items, 0, false, 1, false))).to_be_true();
	});

	it("gets out of a folder holding only the old instrument", _ {
		const std::array items{O};
		expect(std::holds_alternative<GetOut>(decideNavigation(items, 0, true, 1, false))).to_be_true();
	});

	it("lands on a preset in the song when not skipping", _ {
		const std::array items{O, S, F};
		checkLand(self, decideNavigation(items, 0, true, 1, false), 1, 0);
	});

	it("skips presets in the song", _ {
		const std::array items{O, S, S, F};
		checkLand(self, decideNavigation(items, 0, true, 1, true), 3, 0);
	});

	it("skips presets in the song backward", _ {
		const std::array items{F, S, S, O};
		checkLand(self, decideNavigation(items, 3, true, -1, true), 0, 0);
	});

	it("wraps off the end to the start, and off the start to the end", _ {
		const std::array items{F, F, O};
		checkLand(self, decideNavigation(items, 2, true, 1, false), 0, 1);
		const std::array back{O, F, F};
		checkLand(self, decideNavigation(back, 0, true, -1, false), 2, 1);
	});

	it("stops skipping once it has wrapped twice, within main's first read when nothing lies before the name", _ {
		// Main's read holds 1 and 2, both in the song: past its end (one wrap) it starts again at 1, never at the old
		// one, and past its end again (two) it lands on 1.
		const std::array items{O, S, S};
		const auto d = decideNavigation(items, 0, true, 1, true);
		checkLand(self, d, 1, 2);
		expect(std::get<Land>(d).windowWraps).to_equal(2); // both within the read: a pile goes on from them
	});

	it("lands after two wraps backward when the whole folder is in the song", _ {
		const std::array items{S, S, O};
		checkLand(self, decideNavigation(items, 2, true, -1, true), 1, 2);
	});

	it("counts a wrap that reads the folder again from its far end, but not towards main's count for a pile", _ {
		// Nothing past the old one, the rest before it: main reads the folder again from its start, a wrap, and goes
		// on there, where the old one is listed too.
		const std::array items{S, F, O};
		const auto d = decideNavigation(items, 2, true, 1, true);
		checkLand(self, d, 1, 1);
		expect(std::get<Land>(d).windowWraps).to_equal(0);
	});

	it("reads the folder again when the step runs off the far end with entries on the other side", _ {
		// From the old one at 1, on: 2 is in the song, past the end, and 0 lies before the name, so main reads again
		// from the start: 0.
		const std::array items{F, O, S};
		const auto d = decideNavigation(items, 1, true, 1, true);
		checkLand(self, d, 0, 1);
		expect(std::get<Land>(d).windowWraps).to_equal(0);
	});

	// ── A pile of detents, moved from the landed entry as main's moveAgain does ───
	it("moves a pile by all its detents", _ {
		const std::array items{F, F, F, F, F};
		checkLand(self, movePile(items, 0, 3, false, 0), 3, 0);
		checkLand(self, movePile(items, 4, -2, false, 0), 2, 0);
	});

	it("moves a pile across what was main's 20-entry window edge by the whole pile", _ {
		const std::vector<NavigationItem> items(30);
		checkLand(self, movePile(items, 18, 5, false, 0), 23, 0);
	});

	it("wraps a pile past the folder's end to its start, not on by the rest", _ {
		const std::array items{F, F, F, F};
		checkLand(self, movePile(items, 2, 5, false, 0), 0, 1);
		checkLand(self, movePile(items, 1, -5, false, 0), 3, 1);
	});

	it("skips a preset in the song by the whole pile again", _ {
		// From index 0, a pile of 2 lands on 2, which is in the song: main moves on by 2 again, to 4.
		const std::array items{F, F, S, F, F, F};
		checkLand(self, movePile(items, 0, 2, true, 0), 4, 0);
	});

	it("skips presets in the song only until it has wrapped twice", _ {
		// 1, 2, past the end (one wrap), 0, 1, 2, past the end again (two): it stops at 0.
		const std::array items{S, S, S};
		checkLand(self, movePile(items, 0, 1, true, 0), 0, 2);
	});

	it("goes on from the wraps its landing made", _ {
		// From 2, past the end is the second wrap when the landing had wrapped once already, so the pile stops on 0;
		// with none made it skips on to 1.
		const std::array items{S, F, S};
		checkLand(self, movePile(items, 2, 1, true, 1), 0, 2);
		checkLand(self, movePile(items, 2, 1, true, 0), 1, 1);
	});

	it("gets out of an empty folder", _ {
		const std::array<NavigationItem, 0> items{};
		expect(std::holds_alternative<GetOut>(movePile(items, 0, 3, false, 0))).to_be_true();
	});
});

DELUGE_SPEC(navigation_step_spec, navigation_step_group)
