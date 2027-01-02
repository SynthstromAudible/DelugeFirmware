/// @file
/// @brief The song's scale mode undoes through the scale change's own records (`edits::ChangeScale`, whose step's pairs
///        hold the key before and after, `ScaleRecord`), not through the undo step: a step carries no scale mode.
///
/// Main's step kept the mode as it was when the step opened and as it was at the step's last update, and its
/// navigation wrote one of them back before the step's records reverted (`origin/main:src/deluge/model/action/
/// action_logger.cpp` `revertAction`). Every writer of the mode outside a song's load or setup is a `change_scale`,
/// whose records restore the key whole, so the step's copy only ever wrote what the record then wrote again. Each
/// example here compares the whole song (rows, notes, scroll, key) at each point of the history with the same point
/// before, for the paths whose rows depend on the mode: a scale change, a note made in the scale, a key (root)
/// change, and an in-key transpose, which rotates the mode.

#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/change_scale.h"
#include "model/edits/scale_change_request.h"
#include "model/song/song.h"
#include "project/clip_address.h"
#include "support/note_edit_rig.h"
#include "support/scale_presets.h"
#include "support/scene_steps.h"

#include <cstdint>
#include <regex>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.profile;

namespace {

namespace ne = deluge::ui::test::note_edit;
using deluge::ui::shell::ButtonId;
using deluge::ui::test::scene_steps::Step;

/// Whether an undo step holds a copy of the song's scale mode.
template <typename A>
constexpr bool kStepHoldsScaleMode = requires(A& step) { step.modeNotes; };

/// @return The song's scale mode, as its bits.
[[nodiscard]] uint16_t mode_bits() {
	return currentSong->project.scale.key.mode.bits();
}

/// @return The current clip's address.
[[nodiscard]] deluge::project::ClipAddress current_clip() {
	return deluge::project::ClipAddress{.clip_id = getCurrentInstrumentClip()->id()};
}

/// @return The song as `ne::model_digest` gives it, less the rows with no notes and the row count: a press on a
///         square with no row makes one, and its undo leaves the empty row behind.
[[nodiscard]] std::string notes_digest() {
	static const std::regex kEmptyRow{R"( \[r[0-9]+ [^\]]*:\])"};
	static const std::regex kRowCount{R"(rows=[0-9]+ )"};
	return std::regex_replace(std::regex_replace(ne::model_digest(), kEmptyRow, ""), kRowCount, "");
}

/// @brief BACK: an undo, as the user presses it.
void undo(ne::TwinRun& run) {
	run.feed({Step::press(ButtonId::Back, true), Step::press(ButtonId::Back, false)});
}

/// @brief SHIFT+BACK: a redo, as the user presses it.
void redo(ne::TwinRun& run) {
	run.feed({Step::press(ButtonId::Shift, true), Step::press(ButtonId::Back, true), Step::press(ButtonId::Back, false),
	          Step::press(ButtonId::Shift, false)});
}

/// @brief A note made on an empty square of pad row @p y, as a pad's press and release make it.
void add_note(ne::TwinRun& run, uint8_t x, uint8_t y) {
	run.feed({Step::pad(x, y, true), Step::pad(x, y, false)});
}

} // namespace

// clang-format off
describe scale_mode_undo("the scale mode undoes through the scale change's own record", $ {
	it("is not held by the undo step", _ {
		expect(kStepHoldsScaleMode<Action>).to_equal(false);
	});

	// No navigation: what brings the mode back is the change's records alone, and the scroll the change moved with its
	// rows comes back with them.
	it("comes back with a scale change undone and redone without navigation", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const uint16_t before_mode = mode_bits();
		const std::string before = notes_digest();
		expect(deluge::edits::change_scale(*currentSong, deluge::edits::scale::SetPresetScale{
		                                                     .scale = deluge::test::preset("pentatonicMinor")}))
		    .to_equal(Error::NONE);
		const uint16_t changed_mode = mode_bits();
		const std::string changed = notes_digest();
		expect(changed_mode).not_().to_equal(before_mode, "the change moved the mode");

		expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		expect(mode_bits()).to_equal(before_mode);
		expect(notes_digest()).to_equal(before);
		expect(actionLogger.revert(AFTER, false, false)).to_equal(true);
		expect(mode_bits()).to_equal(changed_mode);
		expect(notes_digest()).to_equal(changed);
	});

	it("brings back a note made in a scale, and the scale before it, undone and redone in turn", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::string start = notes_digest();
		const uint16_t start_mode = mode_bits();
		expect(deluge::edits::change_scale(*currentSong, deluge::edits::scale::SetPresetScale{
		                                                     .scale = deluge::test::preset("pentatonicMinor")}))
		    .to_equal(Error::NONE);
		const std::string scaled = notes_digest();
		const uint16_t scaled_mode = mode_bits();
		add_note(run, 10, 2);
		const std::string noted = notes_digest();
		expect(noted).not_().to_equal(scaled, "the press made a note");

		undo(run);
		expect(notes_digest()).to_equal(scaled, "the note undone, in the scale");
		expect(mode_bits()).to_equal(scaled_mode);
		undo(run);
		expect(notes_digest()).to_equal(start, "the scale undone");
		expect(mode_bits()).to_equal(start_mode);
		redo(run);
		expect(notes_digest()).to_equal(scaled, "the scale redone");
		expect(mode_bits()).to_equal(scaled_mode);
		redo(run);
		expect(notes_digest()).to_equal(noted, "the note redone");
		expect(mode_bits()).to_equal(scaled_mode);
	});

	it("brings back notes made on either side of a key change, undone and redone in turn", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::string start = notes_digest();
		add_note(run, 10, 2);
		const std::string first = notes_digest();
		expect(deluge::edits::change_scale(*currentSong, deluge::edits::scale::ChangeRoot{
		                                                     .root = 2, .clip_keeping_scroll = current_clip()}))
		    .to_equal(Error::NONE);
		const std::string rooted = notes_digest();
		add_note(run, 12, 4);
		const std::string second = notes_digest();

		undo(run);
		expect(notes_digest()).to_equal(rooted);
		undo(run);
		expect(notes_digest()).to_equal(first);
		undo(run);
		expect(notes_digest()).to_equal(start);
		redo(run);
		redo(run);
		expect(notes_digest()).to_equal(rooted);
		redo(run);
		expect(notes_digest()).to_equal(second);
	});

	// An in-key transpose rotates the mode with the notes (the MIDI transpose's path, `edits::scale::Transpose`).
	it("comes back with an in-key transpose undone and redone, interleaved with a note", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const std::string start = notes_digest();
		const uint16_t start_mode = mode_bits();
		expect(deluge::edits::change_scale(*currentSong,
		                                   deluge::edits::scale::Transpose{.amount = 2, .chromatic = false}))
		    .to_equal(Error::NONE);
		const std::string transposed = notes_digest();
		const uint16_t transposed_mode = mode_bits();
		expect(transposed_mode).not_().to_equal(start_mode, "the transpose rotated the mode");

		undo(run);
		expect(notes_digest()).to_equal(start);
		expect(mode_bits()).to_equal(start_mode);
		redo(run);
		expect(notes_digest()).to_equal(transposed);
		expect(mode_bits()).to_equal(transposed_mode);
		add_note(run, 9, 3);
		const std::string noted = notes_digest();
		undo(run);
		undo(run);
		expect(notes_digest()).to_equal(start);
		expect(mode_bits()).to_equal(start_mode);
		redo(run);
		redo(run);
		expect(notes_digest()).to_equal(noted);
		expect(mode_bits()).to_equal(transposed_mode);
	});
});
// clang-format on

DELUGE_SPEC(scale_mode_undo_spec, scale_mode_undo)
