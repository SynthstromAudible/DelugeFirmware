/// @file
/// @brief The automation view's lane and note gestures as behaviour: the select encoder walking the params, a lane
///        shifted, cleared, copied and pasted, the clip doubled from the editor, a row rotated and a held note's
///        probability turned in the note editor, and a track's status pad in the arrangement, every edit one undo step
///        whose undo and redo return the song to the same lanes and notes.
///
/// The view runs as the scene's root view through the live rig (`am::RootRun`). Expected values come from
/// `origin/main:src/deluge/gui/views/automation_view.cpp` (`shiftAutomationHorizontally` moves a lane by a square a
/// detent round the clip's length), from the walk the host's facts list for the owner, from the symmetry of an edit
/// and its undo, or from the grid's rules.

#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/instrument.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/song.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_node.h"
#include "support/automation_rig.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"
#include "support/popup_capture.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/automation/context.h"
#include "ui/scenes/bind/ports/automation_facts.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

#include "gui/ui/shell_host/automation_facts.h"
#include "support/automation_steps.h"

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

using namespace deluge::ui::test::automation_steps;

namespace scale = deluge::ui::scenes::automation;
using am::RootRun;
using NoteKey = deluge::ui::test::instrument_clip::NoteKey;

namespace {

/// @brief The low-pass lane's nodes now.
std::vector<project::ParamNode> lpf_nodes() {
	const std::optional<project::ParamAddress> lane = lpf_address();
	return lane ? am::nodes_of(*lane) : std::vector<project::ParamNode>{};
}

/// @brief The positions of the nodes of @p nodes.
std::vector<int32_t> positions(const std::vector<project::ParamNode>& nodes) {
	std::vector<int32_t> out;
	for (const project::ParamNode& n : nodes) {
		out.push_back(static_cast<int32_t>(n.pos));
	}
	return out;
}

/// @brief @p nodes' positions moved @p by ticks round a loop of @p length, ascending.
std::vector<int32_t> shifted(const std::vector<project::ParamNode>& nodes, int32_t by, int32_t length) {
	std::vector<int32_t> out;
	for (const project::ParamNode& n : nodes) {
		out.push_back((((static_cast<int32_t>(n.pos) + by) % length) + length) % length);
	}
	std::ranges::sort(out);
	return out;
}

/// @brief The value the lane @p nodes holds at @p pos: the last node at or before it, the lane's last node before its
///        first.
int64_t value_at(const std::vector<project::ParamNode>& nodes, int32_t pos) {
	int64_t value = nodes.empty() ? 0 : static_cast<int64_t>(nodes.back().value);
	for (const project::ParamNode& n : nodes) {
		if (n.pos > pos) {
			break;
		}
		value = static_cast<int64_t>(n.value);
	}
	return value;
}

/// @brief The param the param editor has selected, if it is open.
std::optional<project::ParamAddress> selected() {
	const auto* editor = std::get_if<scale::ParamEditor>(&RootRun::scene().editor());
	return editor != nullptr ? std::optional{editor->address} : std::nullopt;
}

/// @brief Whether @p a and @p b name the same param.
bool same_param(const std::optional<project::ParamAddress>& a, const std::optional<project::ParamAddress>& b) {
	return a == b;
}

/// @brief The song's undo log emptied of its steps, so a gesture's own count shows.
void forget_undo() {
	actionLogger.deleteAllLogs();
}

/// @brief Undo every step in the log.
void undo_all() {
	const int32_t depth = ne::undo_steps();
	for (int32_t i = 0; i < depth; ++i) {
		actionLogger.undo();
	}
}

/// @brief Redo every step undone.
void redo_all(int32_t depth) {
	for (int32_t i = 0; i < depth; ++i) {
		actionLogger.redo();
	}
}

/// @brief The current clip's notes as (row, position, length, velocity).
std::vector<NoteKey> notes_now() {
	return deluge::ui::test::instrument_clip::clip_notes();
}

/// @brief The probability of each note of the clip's row of pitch @p row, in the order of their positions.
std::vector<int32_t> row_probabilities(int32_t row) {
	std::vector<int32_t> out;
	for (NoteRow& r : getCurrentInstrumentClip()->noteRows) {
		if (r.y() != row) {
			continue;
		}
		for (Note& note : r.write_notes()) {
			out.push_back(note.probability & 127);
		}
	}
	return out;
}

/// @brief Each track's muted flag in the arrangement, in the song's order.
std::vector<bool> arrangement_mutes() {
	std::vector<bool> out;
	for (int32_t i = 0; i < currentSong->getNumOutputs(); ++i) {
		out.push_back(currentSong->getOutputFromIndex(i)->mutedInArrangementMode);
	}
	return out;
}

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity)
// clang-format off
describe automation_gestures_behaviour_spec_body("scenes/automation gestures behaviour", $ {
	// ---- walking the params -----------------------------------------------------------------------------------

	it("walks to the next param of the owner for a select turn and back for the opposite turn", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH));
		run.settle();
		const std::optional<project::ParamAddress> start = selected();
		expect(start.has_value()).to_be_true();
		run.feed(Steps{}.turn(EncoderRole::Select, 1));
		run.settle();
		const std::optional<project::ParamAddress> next = selected();
		expect(next.has_value()).to_be_true();
		expect(same_param(next, start)).to_be_false();
		run.feed(Steps{}.turn(EncoderRole::Select, -1));
		run.settle();
		expect(same_param(selected(), start)).to_be_true();
	});

	it("comes back to the first param after a turn for every param of the owner's walk, and SHIFT moves five places a detent", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH));
		run.settle();
		const std::optional<project::ParamAddress> start = selected();
		const size_t size =
		    deluge::gui::shell_host::automation_facts().walk(RootRun::scene().automation_context().owner).size();
		expect(size).to_be_greater_than(size_t{5});
		for (size_t i = 0; i < size; ++i) {
			run.feed(Steps{}.turn(EncoderRole::Select, 1));
			run.settle();
		}
		expect(same_param(selected(), start)).to_be_true();
		run.feed(Steps{}.hold(ButtonId::Shift).turn(EncoderRole::Select, 1).release(ButtonId::Shift));
		run.settle();
		const std::optional<project::ParamAddress> five_at_once = selected();
		run.feed(Steps{}.hold(ButtonId::Shift).turn(EncoderRole::Select, -1).release(ButtonId::Shift));
		run.settle();
		expect(same_param(selected(), start)).to_be_true();
		for (int i = 0; i < 5; ++i) {
			run.feed(Steps{}.turn(EncoderRole::Select, 1));
			run.settle();
		}
		expect(same_param(selected(), five_at_once)).to_be_true();
	});

	// ---- the lane's own gestures ------------------------------------------------------------------------------

	it("shifts the lane's nodes a square a detent round the clip's length with Y held, and undo and redo restore them", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH));
		run.settle();
		run.feed(Steps{}.pad(2, 3).pad(9, 5).pad(13, 1));
		run.settle();
		const std::vector<project::ParamNode> start = lpf_nodes();
		expect(start.size()).to_be_greater_than(size_t{2});
		const int32_t square = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
		const int32_t length = getCurrentClip()->loopLength();
		forget_undo();
		run.feed(Steps{}.hold(ButtonId::YEnc).turn(EncoderRole::Horizontal, 1).release(ButtonId::YEnc));
		run.settle();
		expect(positions(lpf_nodes())).to_equal(shifted(start, square, length));
		run.feed(Steps{}.hold(ButtonId::YEnc).turn(EncoderRole::Horizontal, -1).turn(EncoderRole::Horizontal, -1)
		             .release(ButtonId::YEnc));
		run.settle();
		expect(positions(lpf_nodes())).to_equal(shifted(start, -square, length));
		const std::vector<project::ParamNode> end = lpf_nodes();
		const int32_t depth = ne::undo_steps();
		expect(depth).to_be_greater_than(0);
		undo_all();
		expect(positions(lpf_nodes())).to_equal(positions(start));
		redo_all(depth);
		expect(positions(lpf_nodes())).to_equal(positions(end));
	});

	it("wraps a shifted node past the clip's end round to its start", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH));
		run.settle();
		const int32_t length = getCurrentClip()->loopLength();
		const int32_t square = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
		// A node on the last column: a square's shift takes the clip's end past its length.
		run.feed(Steps{}.pad(15, 4));
		run.settle();
		const std::vector<project::ParamNode> start = lpf_nodes();
		const std::vector<int32_t> before = positions(start);
		expect(*std::ranges::max_element(before) + square).to_be_greater_than(length - 1);
		run.feed(Steps{}.hold(ButtonId::YEnc).turn(EncoderRole::Horizontal, 1).release(ButtonId::YEnc));
		run.settle();
		const std::vector<int32_t> after = positions(lpf_nodes());
		expect(after).to_equal(shifted(start, square, length));
		for (const int32_t pos : after) {
			to_be_at_least(expect(pos), 0);
			expect(pos).to_be_less_than(length);
		}
	});

	it("clears the selected lane with X and BACK, one undo step bringing its nodes back", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH));
		run.settle();
		run.feed(Steps{}.pad(2, 3).pad(9, 5));
		run.settle();
		const std::vector<project::ParamNode> start = lpf_nodes();
		expect(start.size()).to_be_greater_than(size_t{0});
		forget_undo();
		run.feed(Steps{}.hold(ButtonId::XEnc).tap(ButtonId::Back).release(ButtonId::XEnc));
		run.settle();
		expect(lpf_nodes().size()).to_equal(size_t{0});
		expect(ne::undo_steps()).to_equal(1);
		undo_all();
		expect(positions(lpf_nodes())).to_equal(positions(start));
		redo_all(1);
		expect(lpf_nodes().size()).to_equal(size_t{0});
	});

	it("copies the lane with LEARN and X and pastes it back with SHIFT, LEARN and X, the nodes the same as before", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH));
		run.settle();
		run.feed(Steps{}.pad(2, 3).pad(9, 5));
		run.settle();
		const std::vector<project::ParamNode> start = lpf_nodes();
		run.feed(Steps{}.hold(ButtonId::Learn).tap(ButtonId::XEnc).release(ButtonId::Learn));
		run.settle();
		run.feed(Steps{}.hold(ButtonId::XEnc).tap(ButtonId::Back).release(ButtonId::XEnc));
		run.settle();
		expect(lpf_nodes().size()).to_equal(size_t{0});
		run.feed(Steps{}.hold(ButtonId::Shift).hold(ButtonId::Learn).tap(ButtonId::XEnc).release(ButtonId::Learn)
		             .release(ButtonId::Shift));
		run.settle();
		// The pasted lane holds the same value at every point of the clip, whichever nodes carry it.
		const int32_t length = getCurrentClip()->loopLength();
		const std::vector<project::ParamNode> after = lpf_nodes();
		for (int32_t pos = 0; pos < length; pos += 6) {
			expect(static_cast<int64_t>(value_at(after, pos))).to_equal(static_cast<int64_t>(value_at(start, pos)));
		}
	});

	it("doubles the clip with SHIFT and X once the whole clip is in view, the lane's nodes repeated a length later", _ {
		RootRun run{K::SYNTH};
		run.feed(editor(K::SYNTH));
		run.settle();
		run.feed(Steps{}.pad(2, 3).pad(9, 5));
		run.settle();
		const std::vector<project::ParamNode> start = lpf_nodes();
		const int32_t length = getCurrentClip()->loopLength();
		forget_undo();
		// The first press zooms out until the clip fits; with it already in view the next doubles it.
		for (int i = 0; i < 6 && getCurrentClip()->loopLength() == length; ++i) {
			run.feed(Steps{}.hold(ButtonId::Shift).tap(ButtonId::XEnc).release(ButtonId::Shift));
			run.settle();
		}
		expect(getCurrentClip()->loopLength()).to_equal(2 * length);
		std::vector<int32_t> expected = positions(start);
		for (const int32_t pos : positions(start)) {
			expected.push_back(pos + length);
		}
		expect(positions(lpf_nodes())).to_equal(expected);
		const int32_t depth = ne::undo_steps();
		undo_all();
		expect(getCurrentClip()->loopLength()).to_equal(length);
		expect(positions(lpf_nodes())).to_equal(positions(start));
		redo_all(depth);
		expect(getCurrentClip()->loopLength()).to_equal(2 * length);
	});

	// ---- the note editor ---------------------------------------------------------------------------------------

	it("rotates the selected row's notes a square a detent with Y held in the note editor, undo restoring them", _ {
		RootRun run{K::SYNTH};
		run.feed(note_editor(K::SYNTH));
		run.settle();
		expect(RootRun::scene().mode()).to_equal(scale::Mode::Note);
		const std::vector<NoteKey> start = notes_now();
		const int32_t square = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
		const int32_t length = getCurrentClip()->loopLength();
		const int32_t row = std::get<0>(*std::ranges::find_if(start, [&](const NoteKey& n) {
			return std::get<0>(n) == getCurrentInstrumentClip()->getYNoteFromYDisplay(ne::kNoteRows[0], currentSong);
		}));
		forget_undo();
		run.feed(Steps{}.hold(ButtonId::YEnc).turn(EncoderRole::Horizontal, 1).release(ButtonId::YEnc));
		run.settle();
		std::vector<NoteKey> expected = start;
		for (NoteKey& n : expected) {
			if (std::get<0>(n) == row) {
				std::get<1>(n) = (std::get<1>(n) + square) % length;
			}
		}
		std::ranges::sort(expected);
		expect(notes_now()).to_equal(expected);
		const int32_t depth = ne::undo_steps();
		expect(depth).to_be_greater_than(0);
		undo_all();
		expect(notes_now()).to_equal(start);
		redo_all(depth);
		expect(notes_now()).to_equal(expected);
	});

	it("takes a left select turn on a held note in the note editor as its probability, lowering it a step a detent after the first", _ {
		RootRun run{K::SYNTH};
		run.feed(note_editor(K::SYNTH));
		run.settle();
		const int32_t row = getCurrentInstrumentClip()->getYNoteFromYDisplay(ne::kNoteRows[0], currentSong);
		const std::vector<int32_t> start = row_probabilities(row);
		expect(start.size()).to_be_greater_than(size_t{1});
		// Square 2 of the first row holds its first note; the pad press holds it.
		run.feed(Steps{}.down(2, 3).wait(300));
		run.feed(Steps{}.turn(EncoderRole::Select, -1));
		run.settle();
		expect(row_probabilities(row)).to_equal(start);
		for (int32_t lowered = 1; lowered <= 2; ++lowered) {
			run.feed(Steps{}.turn(EncoderRole::Select, -1));
			run.settle();
			const std::vector<int32_t> now = row_probabilities(row);
			expect(now[0]).to_equal(start[0] - lowered);
			// Only the held note takes it.
			for (size_t i = 1; i < now.size(); ++i) {
				expect(now[i]).to_equal(start[i]);
			}
		}
		run.feed(Steps{}.up(2, 3));
		run.settle();
	});

	// ---- the arrangement -------------------------------------------------------------------------------------

	it("moves the master transpose interval, not the key, with SHIFT and Y_ENC held while the song's vertical encoder turns", _ {
		RootRun run{K::ARRANGEMENT};
		run.settle();
		const int32_t root = currentSong->project.scale.key.root;
		const int32_t interval = currentSong->masterTransposeInterval;
		run.feed(Steps{}.hold(ButtonId::Shift).hold(ButtonId::YEnc).turn(EncoderRole::Vertical, 1)
		             .release(ButtonId::YEnc).release(ButtonId::Shift));
		run.settle();
		expect(currentSong->masterTransposeInterval).to_equal(interval + 1);
		expect(static_cast<int32_t>(currentSong->project.scale.key.root)).to_equal(root);
	});

	it("leaves the master transpose interval alone with Y_ENC held and no SHIFT", _ {
		RootRun run{K::ARRANGEMENT};
		run.settle();
		const int32_t interval = currentSong->masterTransposeInterval;
		run.feed(Steps{}.hold(ButtonId::YEnc).turn(EncoderRole::Vertical, 1).release(ButtonId::YEnc));
		run.settle();
		expect(currentSong->masterTransposeInterval).to_equal(interval);
	});

	it("says why the arrangement's lanes transposed nothing when no clip is in a scale", _ {
		RootRun run{K::ARRANGEMENT};
		run.settle();
		for (Clip* clip : currentSong->live.clips.session_clips) {
			if (clip->type == ClipType::INSTRUMENT) {
				{
					const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
					static_cast<InstrumentClip*>(clip)->set_in_scale_mode(false);
				}
			}
		}
		deluge::ui::scenes::spec::PopupCapture popups;
		run.feed(Steps{}.hold(ButtonId::YEnc).turn(EncoderRole::Vertical, 1).release(ButtonId::YEnc));
		run.settle();
		expect(popups.last_popup()).to_equal(std::string{"Can't Transpose: No Scale Mode Clips"});
	});

	it("mutes the track of a status pad in the arrangement's params and unmutes it on the next press, no other track", _ {
		RootRun run{K::ARRANGEMENT};
		run.settle();
		const std::vector<bool> start = arrangement_mutes();
		int32_t toggled_rows = 0;
		for (uint8_t y = 0; y < 8; ++y) {
			run.feed(Steps{}.pad(kMute, y));
			run.settle();
			const std::vector<bool> now = arrangement_mutes();
			int32_t changed = 0;
			for (size_t i = 0; i < now.size(); ++i) {
				changed += now[i] != start[i] ? 1 : 0;
			}
			to_be_at_most(expect(changed), 1);
			toggled_rows += changed;
			run.feed(Steps{}.pad(kMute, y));
			run.settle();
			expect(arrangement_mutes()).to_equal(start);
		}
		to_be_at_least(expect(toggled_rows), 1);
	});
});
// NOLINTEND(readability-function-cognitive-complexity)
// clang-format on

DELUGE_SPEC(automation_gestures_behaviour_spec, automation_gestures_behaviour_spec_body)
