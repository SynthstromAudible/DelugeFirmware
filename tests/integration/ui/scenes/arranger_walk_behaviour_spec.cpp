/// @file
/// @brief Seeded walks of arranger gestures on the arranged song: after every gesture the arrangement keeps its
///        invariants (instances ordered and apart, scroll and zoom and rows inside their bounds, no hold or mode left
///        behind), and undoing every step brings back the song the walk began with, redoing them the song it ended
///        with.

#include "gui/ui/shell_host/arrangement_rows.h"
#include "gui/ui/ui.h"
#include "model/song/song.h"
#include "support/arranger_behaviour.h"
#include "support/arranger_rig.h"
#include "ui/scenes/arranger/arranger_scene.h"

#include <cstddef>
#include <cstdint>
#include <format>
#include <set>
#include <string>
#include <vector>

#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

namespace ab = deluge::ui::test::arranger_behaviour;
namespace ar = deluge::ui::test::arranger;
using ab::Hand;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief A small deterministic generator, so a seed names a walk.
struct Lcg {
	uint32_t state;
	uint32_t next() {
		state = state * 1664525u + 1013904223u;
		return state >> 8;
	}
	/// @return A number in [0, n).
	int32_t below(int32_t n) { return static_cast<int32_t>(next() % static_cast<uint32_t>(n)); }
};

/// @brief One whole gesture, every pad and button it presses let go again by its end.
void gesture(Hand& hand, Lcg& rng) {
	const auto row = static_cast<uint8_t>(rng.below(6));
	const auto column = static_cast<uint8_t>(rng.below(16));
	const auto turn = static_cast<int8_t>(rng.below(5) - 2);
	switch (rng.below(14)) {
	case 0:
		hand.tap(column, row);
		break;
	case 1:
		hand.hold(column, row);
		break;
	case 2: // an instance held and dragged
		hand.down(column, row, ab::kLongMs);
		hand.scroll(turn);
		hand.up(column, row);
		break;
	case 3: // an instance held and resized by a second pad
		hand.down(column, row, ab::kLongMs);
		hand.tap(static_cast<uint8_t>(rng.below(16)), row);
		hand.up(column, row);
		break;
	case 4: // an instance held and cycled
		hand.down(column, row, ab::kLongMs);
		hand.turn(EncoderRole::Select, turn);
		hand.up(column, row);
		break;
	case 5:
		hand.scroll(turn);
		break;
	case 6:
		hand.rows(turn);
		break;
	case 7:
		hand.zoom(turn);
		break;
	case 8:
		hand.shift_time(turn);
		break;
	case 9: // a track held and moved
		hand.down(ab::kAudition, row);
		hand.rows(turn);
		hand.up(ab::kAudition, row);
		break;
	case 10:
		hand.tap(ab::kStatus, row);
		break;
	case 11: // a clone
		hand.press(ButtonId::Shift);
		hand.tap(column, row);
		hand.release(ButtonId::Shift);
		break;
	case 12:
		hand.undo();
		break;
	default:
		hand.redo();
		break;
	}
}

/// @brief Every property the arranger keeps whatever was pressed, checked on the song as it is now.
/// @return The first one broken, empty when none is.
std::string broken_invariant() {
	const int32_t tracks = currentSong->getNumOutputs();
	if (tracks != 6) {
		return std::format("{} tracks", tracks);
	}
	std::set<uint32_t> ids;
	for (const uint32_t id : ab::track_order()) {
		ids.insert(id);
	}
	if (ids.size() != 6) {
		return "track ids are not unique";
	}
	for (int32_t t = 0; t < tracks; ++t) {
		const auto list = ab::insts(t);
		for (size_t i = 0; i < list.size(); ++i) {
			if (list[i].pos < 0) {
				return std::format("track {} has an instance before the start", t);
			}
			if (list[i].length <= 0) {
				return std::format("track {} has an instance of no length", t);
			}
			if (i + 1 < list.size() && list[i].pos + list[i].length > list[i + 1].pos) {
				return std::format("track {} has overlapping instances", t);
			}
		}
	}
	if (ab::x_scroll() < 0) {
		return "the screen is before the start";
	}
	const auto max_zoom = static_cast<int32_t>(deluge::gui::shell_host::arrangement_rows().max_zoom());
	if (ab::x_zoom() < 3 || ab::x_zoom() > max_zoom * 2) {
		return std::format("zoom {} out of bounds", ab::x_zoom());
	}
	// A turn is refused once the scroll has reached the last track or the first row's far end, so a two-detent turn
	// from just inside may run one past.
	if (ab::y_scroll() < -8 || ab::y_scroll() > tracks) {
		return std::format("row scroll {} out of bounds", ab::y_scroll());
	}
	const auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
	if (arranger.held_track().has_value() || arranger.held_instance().has_value()) {
		return "a hold is left";
	}
	if (currentUIMode != UI_MODE_NONE) {
		return std::format("UI mode {:x} is left", static_cast<uint32_t>(currentUIMode));
	}
	return {};
}

} // namespace

// clang-format off
describe arranger_walk_behaviour("scenes/arranger: seeded gesture walks", $ {

	it("keeps the arrangement's invariants through six seeded walks, and undoes and redoes each exactly", _ {
		for (const int seed : {1, 2, 3, 4, 5, 6}) {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.stay_in_arranger = true;
			side.enter();
			Hand hand{side};
			const std::string first = ab::arrangement();
			const std::vector<uint32_t> first_order = ab::track_order();
			Lcg rng{static_cast<uint32_t>(seed) * 7919u};
			for (int step = 0; step < 40; ++step) {
				gesture(hand, rng);
				expect(broken_invariant()).to_equal(std::string{}, std::format("seed {} step {}", seed, step));
			}
			const std::string last = ab::arrangement();
			const std::vector<uint32_t> last_order = ab::track_order();
			int32_t undone = 0;
			while (ar::undo_depth() > 0 && undone < 200) {
				const int32_t depth = ar::undo_depth();
				hand.undo();
				if (ar::undo_depth() == depth) {
					break;
				}
				++undone;
			}
			expect(ar::undo_depth()).to_equal(0, "every step undone");
			expect(ab::arrangement()).to_equal(first);
			expect(ab::track_order()).to_equal(first_order);
			for (int32_t i = 0; i < undone; ++i) {
				hand.redo();
			}
			expect(ab::arrangement()).to_equal(last);
			expect(ab::track_order()).to_equal(last_order);
		}
	});
});
// clang-format on

DELUGE_SPEC(arranger_walk_behaviour_spec, arranger_walk_behaviour)
