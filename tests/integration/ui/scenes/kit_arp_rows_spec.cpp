// The kit arpeggiator's held notes stay on their drums while the clip's rows change: a row inserted above them, a
// row moved, a row's drum changed and a row removed.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/drum/drum.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/arpeggiator.h"
#include "ports/session_root.h"
#include "processing/sound/sound_drum.h"

#include "project/topology/ids.h"
#include "support/song_fixture.h"

#include "ui/scenes/root_kinds.h"
#include "util/misc.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.serialization.value;

using namespace deluge::ui::scenes;
using deluge::serialization::Value;

namespace {

/// Reaches an output's active clip, which the kit's arpeggiator plays from.
struct OutputPeek : ::Output {
	static Clip*& active_clip(Output& output) { return output.*(&OutputPeek::activeClip); }
};

/// Makes @p clip @p kit's active clip for its scope, and none again after, whether or not a check failed.
struct ActiveClip {
	ActiveClip(Kit& kit, InstrumentClip& clip) : kit_{kit} { OutputPeek::active_clip(kit_) = &clip; }
	~ActiveClip() { OutputPeek::active_clip(kit_) = nullptr; }
	ActiveClip(const ActiveClip&) = delete;
	ActiveClip& operator=(const ActiveClip&) = delete;

private:
	Kit& kit_;
};

/// The drums the arpeggiator's played order names, in that order, once it has caught up with the clip's rows.
std::vector<Drum*> played_drums(Kit& kit, InstrumentClip& clip) {
	kit.rederive_arp();
	std::vector<Drum*> drums;
	for (const ArpJustNoteCode& played : kit.arpeggiator.notesAsPlayed) {
		drums.push_back(played.noteCode >= 0 && played.noteCode < std::ssize(clip.noteRows)
		                    ? clip.noteRows[played.noteCode].drum
							: nullptr);
	}
	return drums;
}

/// The drums the arpeggiator's held notes name, in the order it steps up through them.
std::vector<Drum*> stepped_drums(Kit& kit, InstrumentClip& clip) {
	kit.rederive_arp();
	std::vector<Drum*> drums;
	for (const ArpNote& note : kit.arpeggiator.notes) {
		const int32_t code = note.inputCharacteristics[util::to_underlying(MIDICharacteristic::Note)];
		drums.push_back(code >= 0 && code < std::ssize(clip.noteRows) ? clip.noteRows[code].drum : nullptr);
	}
	return drums;
}

/// The drums @p kit's arpeggiator will play for the notes it holds, in address order, once it has caught up with the
/// clip's rows as its next use does.
std::vector<Drum*> held_drums(Kit& kit, InstrumentClip& clip) {
	kit.rederive_arp();
	std::vector<Drum*> drums;
	for (const ArpNote& note : kit.arpeggiator.notes) {
		const int32_t code = note.inputCharacteristics[util::to_underlying(MIDICharacteristic::Note)];
		drums.push_back(code >= 0 && code < std::ssize(clip.noteRows) ? clip.noteRows[code].drum : nullptr);
	}
	std::ranges::sort(drums);
	return drums;
}

/// Plays @p drum's lane through @p kit's arpeggiator, as a pad does, so the arpeggiator holds its note.
void hold(Song& song, Kit& kit, InstrumentClip& clip, Drum* drum) {
	const int16_t mpe[kNumExpressionDimensions]{};
	kit.note_on_pre_arp(song, clip, *drum->lane(), 64, mpe);
}

/// A sound drum on @p f's kit that holds note tails, as a saw does, so the kit's arpeggiator takes its notes.
SoundDrum* add_saw(spec::SongFixture& f) {
	SoundDrum* drum = spec::add_drum<SoundDrum>(f);
	deluge::edits::settingFor(*drum, "osc1/type", Value::make_text("saw"));
	return drum;
}

std::vector<Drum*> sorted(std::vector<Drum*> drums) {
	std::ranges::sort(drums);
	return drums;
}

deluge::project::NoteRowId row_of(InstrumentClip& clip, Drum* drum) {
	return *clip.getNoteRowForDrum(drum)->row_id();
}

/// Applies @p edit as its own undo step, then undoes and redoes it: what the held notes play after each.
struct UndoRedo {
	Error applied{Error::NONE};
	std::vector<Drum*> after_undo;
	std::vector<Drum*> after_redo;
};

UndoRedo undo_redo(Kit& kit, InstrumentClip& clip, deluge::edits::Context& ctx, deluge::edits::ReversibleEdit& edit) {
	UndoRedo result;
	result.applied = deluge::edits::apply(
	    ctx, edit, deluge::edits::StepOpening{ActionType::KIT_ROW_EDIT, ActionAddition::NOT_ALLOWED});
	(void)actionLogger.revert(BEFORE, false, false);
	result.after_undo = held_drums(kit, clip);
	(void)actionLogger.revert(AFTER, false, false);
	result.after_redo = held_drums(kit, clip);
	return result;
}

} // namespace

// clang-format off
describe kit_arp_rows("the kit arpeggiator's held notes across row changes", ${
	it("holds a note on each drum it is given", _ {
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* a = add_saw(f);
		SoundDrum* b = add_saw(f);
		auto* kit = static_cast<Kit*>(f.instrument);
		InstrumentClip& clip = *f.clip;
		const ActiveClip active{*kit, clip};
		hold(*f.song, *kit, clip, a);
		hold(*f.song, *kit, clip, b);
		expect(held_drums(*kit, clip)).to_equal(sorted({a, b}));
	});

	it("keeps each held note on its drum as rows are inserted, moved, changed and removed", _ {
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* a = add_saw(f);
		SoundDrum* b = add_saw(f);
		SoundDrum* c = add_saw(f);
		auto* kit = static_cast<Kit*>(f.instrument);
		InstrumentClip& clip = *f.clip;
		const ActiveClip active{*kit, clip};
		hold(*f.song, *kit, clip, a);
		hold(*f.song, *kit, clip, b);
		expect(held_drums(*kit, clip)).to_equal(sorted({a, b}));

		deluge::edits::Context ctx{*f.song, f.song->project};
		const deluge::project::ClipId clip_id{clip.id()};
		deluge::edits::AddNoteRow insert{clip_id, 0, std::nullopt};
		expect(deluge::edits::apply(ctx, insert, nullptr)).to_equal(Error::NONE);
		expect(held_drums(*kit, clip)).to_equal(sorted({a, b}));

		deluge::edits::MoveNoteRow move{clip_id, row_of(clip, b), 0};
		expect(deluge::edits::apply(ctx, move, nullptr)).to_equal(Error::NONE);
		expect(held_drums(*kit, clip)).to_equal(sorted({a, b}));

		// a's row plays c now: the note held for a has no row to play, and ends
		deluge::edits::SetNoteRowKitRow flip{clip_id, row_of(clip, a), deluge::project::KitRowId{*c->id()}};
		expect(deluge::edits::apply(ctx, flip, nullptr)).to_equal(Error::NONE);
		expect(held_drums(*kit, clip)).to_equal(sorted({b}));

		deluge::edits::RemoveNoteRow remove{clip_id, row_of(clip, b)};
		expect(deluge::edits::apply(ctx, remove, nullptr)).to_equal(Error::NONE);
		expect(held_drums(*kit, clip)).to_equal(std::vector<Drum*>{});
	});

	it("keeps the played order and steps through the rows in their new order after a move", _ {
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* a = add_saw(f);
		SoundDrum* b = add_saw(f);
		SoundDrum* c = add_saw(f);
		auto* kit = static_cast<Kit*>(f.instrument);
		InstrumentClip& clip = *f.clip;
		const ActiveClip active{*kit, clip};
		hold(*f.song, *kit, clip, c);
		hold(*f.song, *kit, clip, a);
		hold(*f.song, *kit, clip, b);
		expect(stepped_drums(*kit, clip)).to_equal(std::vector<Drum*>{a, b, c});

		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::MoveNoteRow move{deluge::project::ClipId{clip.id()}, row_of(clip, c), 0};
		expect(deluge::edits::apply(ctx, move, nullptr)).to_equal(Error::NONE);
		expect(stepped_drums(*kit, clip)).to_equal(std::vector<Drum*>{c, a, b});
		expect(played_drums(*kit, clip)).to_equal(std::vector<Drum*>{c, a, b});
	});

	it("keeps each held note on its drum as row changes are undone and redone", _ {
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* a = add_saw(f);
		SoundDrum* b = add_saw(f);
		auto* kit = static_cast<Kit*>(f.instrument);
		InstrumentClip& clip = *f.clip;
		const ActiveClip active{*kit, clip};
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // an undo step opens only with a view as the current UI
		actionLogger.deleteAllLogs();
		hold(*f.song, *kit, clip, a);
		hold(*f.song, *kit, clip, b);
		const std::vector<Drum*> both = sorted({a, b});

		deluge::edits::Context ctx{*f.song, f.song->project};
		const deluge::project::ClipId clip_id{clip.id()};
		deluge::edits::AddNoteRow insert{clip_id, 0, std::nullopt};
		const UndoRedo inserted = undo_redo(*kit, clip, ctx, insert);
		expect(inserted.applied).to_equal(Error::NONE);
		expect(inserted.after_undo).to_equal(both);
		expect(inserted.after_redo).to_equal(both);

		deluge::edits::MoveNoteRow move{clip_id, row_of(clip, b), 0};
		const UndoRedo moved = undo_redo(*kit, clip, ctx, move);
		expect(moved.applied).to_equal(Error::NONE);
		expect(moved.after_undo).to_equal(both);
		expect(moved.after_redo).to_equal(both);

		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});
});

DELUGE_SPEC(kit_arp_rows_spec, kit_arp_rows)
