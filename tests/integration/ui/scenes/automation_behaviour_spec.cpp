/// @file
/// @brief The automation view as behaviour: what a pad press writes into a lane (a node at the column's position, the
///        row's value from the range), what a note-editor press does to a note's velocity, which editor each context
///        offers and where each leave goes, and that no seeded gesture walk leaves a lane unsorted, a mode the context
///        does not allow, or an edit that undo and redo do not return to the same lanes.
///
/// The view runs as the scene's root view through the live rig (`am::RootRun`). The expected values come from the
/// grid's rules (column `x` is at `scroll + x * zoom`, a pad row's value is main's, from its row tables) and from the
/// port a pad's write is the same as (`bind::AutomationEdits::write_region`), never from a recorded frame.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/automation_edits.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "project/interpolation.h"
#include "project/param_address.h"
#include "project/param_node.h"
#include "support/automation_rig.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/automation/context.h"
#include "ui/scenes/automation/value_scale.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "ui/scenes/bind/ports/automation_edits.h"

#include "support/automation_steps.h"

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

using namespace deluge::ui::test::automation_steps;

namespace scale = deluge::ui::scenes::automation;
using am::RootRun;
using deluge::ui::scenes::automation::Mode;

namespace {

/// @brief The lanes of the song as `lane_digest` writes them, without the selection and undo fields after them.
std::string lanes_only() {
	const std::string digest = am::lane_digest('P');
	return digest.substr(0, digest.find(" | sel"));
}

/// @brief What is wrong with the lanes of @p text: a node before the one ahead of it or at a negative position.
std::string lane_faults(std::string_view text) {
	std::string faults;
	size_t at = 0;
	while ((at = text.find('[', at)) != std::string_view::npos) {
		const size_t end = text.find(']', at);
		const size_t colon = text.find(':', at);
		if (end == std::string_view::npos || colon == std::string_view::npos || colon > end) {
			break;
		}
		int64_t last = -1;
		size_t p = colon + 1;
		while (p < end) {
			while (p < end && text[p] == ' ') {
				++p;
			}
			const size_t slash = text.find('/', p);
			if (slash == std::string_view::npos || slash >= end) {
				break;
			}
			const int64_t pos = std::stoll(std::string{text.substr(p, slash - p)});
			if (pos < 0 || pos <= last) {
				faults += std::format(" node {} after {} in {}", pos, last, text.substr(at, colon - at));
			}
			last = pos;
			p = text.find(' ', slash);
			if (p == std::string_view::npos || p > end) {
				break;
			}
		}
		at = end + 1;
	}
	return faults;
}

/// @brief The current clip's columns as the song keeps them: where column @p x starts and how long it is, cut at the
/// clip.
struct Columns {
	int32_t scroll = currentSong->persistentView.xScroll[NAVIGATION_CLIP];
	int32_t zoom = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
	int32_t length = getCurrentClip()->loopLength();
	[[nodiscard]] int32_t pos(int32_t x) const { return scroll + x * zoom; }
	[[nodiscard]] bind::LaneRegion square(int32_t x) const {
		return {.pos = pos(x), .length = std::min(length, pos(x + 1)) - pos(x)};
	}
};

using NoteKey = deluge::ui::test::instrument_clip::NoteKey;

/// @brief The current clip's notes as (row, position, length, velocity).
std::vector<NoteKey> notes_now() {
	return deluge::ui::test::instrument_clip::clip_notes();
}

/// @brief The velocity of the note that starts on square @p square, or -1.
int32_t velocity_at(const std::vector<NoteKey>& notes, int32_t square) {
	const int32_t pos = square * static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
	for (const NoteKey& n : notes) {
		if (std::get<1>(n) == pos) {
			return std::get<3>(n);
		}
	}
	return -1;
}

/// @brief The low-pass lane's nodes now.
std::vector<project::ParamNode> lpf_nodes() {
	const std::optional<project::ParamAddress> lane = lpf_address();
	return lane ? am::nodes_of(*lane) : std::vector<project::ParamNode>{};
}

/// @brief The node of the low-pass lane at @p pos, if any.
std::optional<project::ParamNode> node_at(int32_t pos) {
	for (const project::ParamNode& n : lpf_nodes()) {
		if (n.pos == pos) {
			return n;
		}
	}
	return std::nullopt;
}

struct Lcg {
	uint32_t state;
	uint32_t below(uint32_t n) {
		state = state * 1664525u + 1013904223u;
		return (state >> 8) % n;
	}
};

/// @brief The walk's gestures in @p k, none of them taking an undo step back; @p leaves adds BACK and CLIP, which do.
std::vector<Steps> alphabet(K k, bool leaves) {
	std::vector<Steps> out;
	out.push_back(Steps{}.pad(kLpfX, kLpfY));
	out.push_back(Steps{}.pad(kPanX, kPanY));
	out.push_back(to_overview());
	out.push_back(Steps{}.turn(EncoderRole::GoldUpper, 1));
	out.push_back(Steps{}.turn(EncoderRole::Vertical, 1));
	out.push_back(Steps{}.pad(3, 2));
	out.push_back(Steps{}.pad(11, 6));
	// Where the note editor is reachable a second pad is a ramp or a midpoint: those are the examples' own.
	const bool note_editor_reachable = k != K::AUDIO && k != K::ARRANGEMENT && k != K::KIT_AFFECT_ENTIRE;
	if (!note_editor_reachable) {
		out.push_back(range());
	}
	out.push_back(Steps{}.down(7, 4).wait(600).turn(EncoderRole::GoldLower, -2).up(7, 4));
	out.push_back(interpolation_toggle());
	out.push_back(Steps{}.shift_pad(kPadSelectionX, kPadSelectionY));
	out.push_back(Steps{}.turn(EncoderRole::Horizontal, 1));
	out.push_back(Steps{}.turn(EncoderRole::Horizontal, -1));
	out.push_back(Steps{}.hold(ButtonId::YEnc).turn(EncoderRole::Horizontal, 1).release(ButtonId::YEnc));
	out.push_back(Steps{}.turn(EncoderRole::Select, 1));
	out.push_back(Steps{}.turn(EncoderRole::Select, -1));
	if (note_editor_reachable) {
		out.push_back(note_editor(k));
		out.push_back(Steps{}.pad(2, 5));
	}
	if (leaves) {
		out.push_back(Steps{}.tap(ButtonId::Back));
		out.push_back(Steps{}.tap(ButtonId::Clip).idle(600));
	}
	return out;
}

/// @brief The scene's mode is one its context allows.
bool mode_is_allowed() {
	const auto& scene = RootRun::scene();
	return scene.automation_context().allows(scene.mode());
}

/// @name Main's pad rows for a lane that is not a cable's
/// From origin/main:src/deluge/gui/views/automation/editor_layout/mod_controllable.cpp (`nonPatchCable*` tables) and
/// note/velocity.cpp (`padPressValues`, the same rows).
/// @{
constexpr std::array<int32_t, 8> kMainPress{0, 18, 37, 55, 73, 91, 110, 128};
constexpr std::array<int32_t, 8> kMainRowMin{0, 17, 33, 49, 65, 81, 97, 113};
constexpr std::array<int32_t, 8> kMainRowMax{16, 32, 48, 64, 80, 96, 112, 128};
/// @}

/// The knob position main writes for a press on row @p y, or with @p held also down in the column: the row's press
/// value, or the mean of the lower row's minimum and the upper row's maximum shifted down; less the knob offset of 64.
int32_t mains_knob(uint8_t y, std::optional<uint8_t> held) {
	if (!held) {
		return kMainPress[y] - 64;
	}
	return ((kMainRowMin[std::min(y, *held)] + kMainRowMax[std::max(y, *held)]) >> 1) - 64;
}

/// The velocity main's note editor writes for a press on row @p y: the row's press value held to 1..127.
int32_t mains_velocity(uint8_t y) {
	return std::clamp<int32_t>(kMainPress[y], 1, 127);
}

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity)
// clang-format off
describe automation_behaviour_spec_body("scenes/automation behaviour", $ {
	// ---- what a pad writes -----------------------------------------------------------------------------

	it("writes a node at the column's own position for a pad in the param editor", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH));
		run.settle();
		const Columns c;
		for (const int32_t x : {0, 3, 9}) {
			run.feed(Steps{}.pad(static_cast<uint8_t>(x), 4));
			run.settle();
			expect(node_at(c.pos(x)).has_value()).to_be_true();
		}
	});

	it("writes a higher value for a higher pad row, one row a step up the lane", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH));
		run.settle();
		const Columns c;
		for (uint8_t y = 0; y < scale::kRows; ++y) {
			run.feed(Steps{}.pad(y, y));
			run.settle();
		}
		int64_t last = std::numeric_limits<int64_t>::min();
		for (uint8_t y = 0; y < scale::kRows; ++y) {
			const std::optional<project::ParamNode> n = node_at(c.pos(y));
			expect(n.has_value()).to_be_true();
			if (n) {
				expect(n->value).to_be_greater_than(last);
				last = n->value;
			}
		}
	});

	it("writes what the port writes for the row's knob position: a pad's value comes from the row, whatever the lane", _ {
		const Columns c;
		const auto lane_after = [&c](bool through_port, uint8_t y, std::optional<uint8_t> held) {
			RootRun run{K::SYNTH};
			run.feed(editor(K::SYNTH));
			run.settle();
			if (through_port) {
				deluge::gui::shell_host::automation_edits().write_region(
				    *lpf_address(), c.square(3), mains_knob(y, held), project::Interpolation::step());
			}
			else if (held) {
				run.feed(Steps{}.down(3, *held).down(3, y).up(3, y).up(3, *held));
			}
			else {
				run.feed(Steps{}.pad(3, y));
			}
			run.settle();
			return lanes_only();
		};
		for (uint8_t y = 0; y < scale::kRows; ++y) {
			expect(lane_after(false, y, std::nullopt)).to_equal(lane_after(true, y, std::nullopt));
		}
		// Two pads in a column write the mean of the lower row's floor and the upper row's ceiling.
		expect(lane_after(false, 5, uint8_t{2})).to_equal(lane_after(true, 5, uint8_t{2}));
		expect(lane_after(false, 7, uint8_t{0})).to_equal(lane_after(true, 7, uint8_t{0}));
	});

	it("files each pad write as one undo step, and undo then redo returns the lane to each state", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH));
		run.settle();
		const std::string start = lanes_only();
		const int32_t base = ne::undo_steps();
		std::vector<std::string> states{start};
		for (const uint8_t x : {2, 6, 10}) {
			run.feed(Steps{}.pad(x, static_cast<uint8_t>(x % 7)));
			run.settle();
			states.push_back(lanes_only());
			expect(ne::undo_steps()).to_equal(base + static_cast<int32_t>(states.size()) - 1);
		}
		for (size_t i = states.size() - 1; i-- > 0;) {
			actionLogger.undo();
			expect(lanes_only()).to_equal(states[i]);
		}
		for (size_t i = 1; i < states.size(); ++i) {
			actionLogger.redo();
			expect(lanes_only()).to_equal(states[i]);
		}
	});

	it("writes nothing for a pad on an overview: the press selects a param, a second press edits it", _ {
		RootRun run{K::SYNTH};
		run.settle();
		const std::string start = lanes_only();
		expect(RootRun::scene().mode()).to_equal(Mode::Overview);
		run.feed(Steps{}.pad(kLpfX, kLpfY));
		run.settle();
		expect(RootRun::scene().mode()).to_equal(Mode::Param);
		expect(lanes_only()).to_equal(start);
		run.feed(to_overview());
		run.settle();
		expect(RootRun::scene().mode()).to_equal(Mode::Overview);
		expect(lanes_only()).to_equal(start);
	});

	it("toggles the interpolation and the pad selection with SHIFT and their shortcut pads, each back off with a second press", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH));
		run.settle();
		const bool interpolating = RootRun::scene().interpolation();
		run.feed(interpolation_toggle());
		run.settle();
		expect(RootRun::scene().interpolation()).to_equal(!interpolating);
		run.feed(interpolation_toggle());
		run.settle();
		expect(RootRun::scene().interpolation()).to_equal(interpolating);
		const bool selecting = RootRun::scene().pad_selection_mode();
		run.feed(Steps{}.shift_pad(kPadSelectionX, kPadSelectionY));
		run.settle();
		expect(RootRun::scene().pad_selection_mode()).to_equal(!selecting);
		run.feed(Steps{}.shift_pad(kPadSelectionX, kPadSelectionY));
		run.settle();
		expect(RootRun::scene().pad_selection_mode()).to_equal(selecting);
	});

	// ---- the modes each context offers -----------------------------------------------------------------

	it("opens the note editor from a row's velocity shortcut where the context has notes, and nowhere else", _ {
		for (const K k : kContexts) {
			RootRun run{k};
			run.settle();
			run.feed(note_editor(k));
			run.settle();
			const bool allowed = RootRun::scene().automation_context().allows(Mode::Note);
			expect(RootRun::scene().mode() == Mode::Note).to_equal(allowed);
			expect(mode_is_allowed()).to_be_true();
		}
	});

	it("goes back to the overview from the note editor or a param editor with SHIFT and CLIP", _ {
		for (const K k : kContexts) {
			RootRun run{k};
			run.feed(editor(k));
			run.settle();
			run.feed(to_overview());
			run.settle();
			expect(RootRun::scene().mode()).to_equal(Mode::Overview);
		}
	});

	it("leaves for the clip it edits over on CLIP from the overview: the instrument clip, the audio clip, or the arranger", _ {
		const auto left_for = [](K k) {
			RootRun run{k};
			run.feed(to_overview());
			run.settle();
			run.feed(Steps{}.tap(ButtonId::Clip).idle(600));
			run.settle(600);
			return ne::current_ui_letter();
		};
		for (const K k : {K::SYNTH, K::KIT, K::KIT_AFFECT_ENTIRE, K::MIDI, K::CV}) {
			expect(std::string(1, left_for(k))).to_equal("i");
		}
		expect(std::string(1, left_for(K::AUDIO))).to_equal("u");
		expect(std::string(1, left_for(K::ARRANGEMENT))).to_equal("a");
	});

	// ---- the note editor's gestures ---------------------------------------------------------------------

	it("sets a held note's velocity from the row of the pad pressed, and undo restores it", _ {
		RootRun run{K::SYNTH};
		run.feed(note_editor(K::SYNTH));
		run.settle();
		expect(RootRun::scene().mode()).to_equal(Mode::Note);
		const std::vector<NoteKey> before = notes_now();
		const int32_t depth = ne::undo_steps();
		// Square 2 of the first row holds a note; its velocity becomes the pressed row's.
		run.feed(Steps{}.pad(2, 6));
		run.settle();
		const std::vector<NoteKey> after = notes_now();
		expect(after).not_().to_equal(before);
		expect(velocity_at(after, 2)).to_equal(mains_velocity(6));
		expect(ne::undo_steps()).to_equal(depth + 1);
		actionLogger.undo();
		expect(notes_now()).to_equal(before);
		actionLogger.redo();
		expect(notes_now()).to_equal(after);
	});

	it("ramps the velocities of the notes between two held pads from the first's row to the second's", _ {
		RootRun run{K::SYNTH};
		run.feed(note_editor(K::SYNTH));
		run.settle();
		const std::vector<NoteKey> before = notes_now();
		run.feed(Steps{}.down(2, 1).wait(300).down(14, 7).up(14, 7).up(2, 1));
		run.settle();
		const std::vector<NoteKey> after = notes_now();
		// The ends take the two rows' velocities and the note between them is between.
		expect(velocity_at(after, 2)).to_equal(mains_velocity(1));
		expect(velocity_at(after, 14)).to_equal(mains_velocity(7));
		const int32_t mid = velocity_at(after, 3);
		to_be_at_least(expect(mid), velocity_at(after, 2));
		to_be_at_most(expect(mid), velocity_at(after, 14));
		actionLogger.undo();
		expect(notes_now()).to_equal(before);
	});

	// ---- walks -----------------------------------------------------------------------------------------

	it("keeps every lane's nodes ascending from zero and the mode one the context allows under seeded gesture walks", _ {
		for (const K k : kContexts) {
			for (const uint32_t seed : {1u, 2u}) {
				RootRun run{k};
				run.settle();
				const std::vector<Steps> gestures = alphabet(k, true);
				Lcg rng{seed * 31 + static_cast<uint32_t>(k)};
				for (int step = 0; step < 50; ++step) {
					run.feed(gestures[rng.below(static_cast<uint32_t>(gestures.size()))]);
					run.settle();
					expect(lane_faults(lanes_only())).to_equal("");
					if (ne::current_ui_letter() == 't') {
						expect(mode_is_allowed()).to_be_true();
					}
				}
			}
		}
	});

	it("returns the lanes to where a walk began when every step it took is undone, and to where it ended on redo", _ {
		for (const K k : kContexts) {
			RootRun run{k};
			run.settle();
			actionLogger.deleteAllLogs();
			const std::string start = lanes_only();
			const std::vector<Steps> gestures = alphabet(k, false);
			Lcg rng{977u + static_cast<uint32_t>(k)};
			for (int step = 0; step < 40; ++step) {
				run.feed(gestures[rng.below(static_cast<uint32_t>(gestures.size()))]);
				run.settle();
			}
			const std::string end = lanes_only();
			const int32_t steps = ne::undo_steps();
			for (int32_t i = 0; i < steps; ++i) {
				actionLogger.undo();
			}
			expect(lanes_only()).to_equal(start);
			for (int32_t i = 0; i < steps; ++i) {
				actionLogger.redo();
			}
			expect(lanes_only()).to_equal(end);
			actionLogger.deleteAllLogs();
		}
	});
});
// NOLINTEND(readability-function-cognitive-complexity)
// clang-format on

DELUGE_SPEC(automation_behaviour_spec, automation_behaviour_spec_body)
