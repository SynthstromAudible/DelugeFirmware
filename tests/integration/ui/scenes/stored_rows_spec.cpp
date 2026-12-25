// What the views and undo keep of a clip's row is its address: a held step-edit region stays on its row when the row
// moves, and an undo record of a row reverts that row in its own clip, whatever clip is current.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_note_row_length.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "processing/sound/sound_drum.h"

#include "project/note_address.h"
#include "project/topology/ids.h"
#include "support/song_fixture.h"

#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;

// clang-format off
describe stored_rows("rows kept by address", ${
	it("holds a step-edit region on its row after the row moves", _ {
		spec::SongFixture f = spec::make_kit_song();
		spec::make_current(f.song);
		SoundDrum* first = spec::add_drum<SoundDrum>(f);
		SoundDrum* second = spec::add_drum<SoundDrum>(f);
		f.clip->affectEntire = false;
		deluge::gui::shell_host::focus_knobs_on(f.clip, false);
		NoteRow* held = f.clip->getNoteRowForDrum(second);
		deluge::gui::shell_host::set_mod_region(0, 24, deluge::bridge::address_of(*f.clip, *held));

		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::MoveNoteRow move{deluge::project::ClipId{f.clip->id()}, *held->row_id(), 0};
		expect(deluge::edits::apply(ctx, move, nullptr)).to_equal(Error::NONE);
		expect(deluge::gui::shell_host::step_edit_region_holds(*f.clip, *f.clip->getNoteRowForDrum(second))).to_be_true();
		expect(deluge::gui::shell_host::step_edit_region_holds(*f.clip, *f.clip->getNoteRowForDrum(first))).to_be_false();

		deluge::gui::shell_host::set_mod_region();
		deluge::gui::shell_host::release_knobs();
		spec::make_current(nullptr);
	});

	it("reverts a row's length in the clip it was recorded on while another clip is current", _ {
		spec::SongFixture f = spec::make_kit_song();
		spec::make_current(f.song);
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		(void)spec::add_session_synth(f, "OTHER");
		Clip* other = f.song->live.clips.session_clips[0];
		NoteRow* row = f.clip->getNoteRowForDrum(drum);
		// Lengths of the row's own, shorter than the clip's (a row as long as its clip follows the clip's length).
		const int32_t before = f.clip->loopLength() / 2;
		row->setLoopLengthIfIndependent(before);
		const std::optional<deluge::project::NoteRowAddress> address = deluge::bridge::address_of(*f.clip, *row);
		expect(address.has_value()).to_equal(true);
		if (!address) {
			return;
		}
		changeRootUI(&sessionView);
		actionLogger.deleteAllLogs();
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetNoteRowLength shorter{*address, before / 2};
		expect(deluge::edits::apply(ctx, shorter,
		                            deluge::edits::StepOpening{.type = ActionType::NOTEROW_LENGTH_EDIT,
		                                                       .addition = ActionAddition::NOT_ALLOWED}))
		    .to_equal(Error::NONE);
		expect(f.clip->getNoteRowForDrum(drum)->loopLengthIfIndependent()).to_equal(before / 2);
		f.song->setCurrentClip(other);

		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.clip->getNoteRowForDrum(drum)->loopLengthIfIndependent()).to_equal(before);

		actionLogger.deleteAllLogs();
		f.song->setCurrentClip(f.clip);
		spec::make_current(nullptr);
	});
});

DELUGE_SPEC(stored_rows_spec, stored_rows)
