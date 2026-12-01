// What the views and undo keep of a clip's row is its address: a held step-edit region stays on its row when the row
// moves, and an undo record of a row reverts that row in its own clip, whatever clip is current.

#include "definitions_cxx.hpp"
#include "gui/views/view.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence_note_row_length.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"

#include "support/song_fixture.h"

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
		view.setActiveModControllableTimelineCounter(f.clip, false);
		NoteRow* held = f.clip->getNoteRowForDrum(second);
		view.setModRegion(0, 24, deluge::bridge::address_of(*f.clip, *held));

		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::MoveNoteRow move{deluge::project::ClipId{f.clip->id()}, *held->row_id(), 0};
		expect(deluge::edits::apply(ctx, move, nullptr)).to_equal(Error::NONE);
		expect(view.stepEditRegionHolds(*f.clip, *f.clip->getNoteRowForDrum(second))).to_be_true();
		expect(view.stepEditRegionHolds(*f.clip, *f.clip->getNoteRowForDrum(first))).to_be_false();

		view.setModRegion();
		view.releaseActiveModControllable();
		spec::make_current(nullptr);
	});

	it("reverts a row's length in the clip it was recorded on while another clip is current", _ {
		spec::SongFixture f = spec::make_kit_song();
		spec::make_current(f.song);
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		(void)spec::add_session_synth(f, "OTHER");
		Clip* other = f.song->live.clips.session_clips[0];
		int32_t place = 0;
		NoteRow* row = f.clip->getNoteRowForDrum(drum, &place);
		// Lengths of the row's own, shorter than the clip's (a row as long as its clip follows the clip's length).
		const int32_t before = f.clip->loopLength() / 2;
		row->setLoopLengthIfIndependent(before);
		ConsequenceNoteRowLength record{*f.clip, place, before};
		row->setLoopLengthIfIndependent(before / 2);
		f.song->setCurrentClip(other);

		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		expect(record.revert(BEFORE, setupModelStackWithSong(memory, f.song))).to_equal(Error::NONE);
		expect(f.clip->getNoteRowForDrum(drum)->loopLengthIfIndependent()).to_equal(before);

		f.song->setCurrentClip(f.clip);
		spec::make_current(nullptr);
	});
});

DELUGE_SPEC(stored_rows_spec, stored_rows)
