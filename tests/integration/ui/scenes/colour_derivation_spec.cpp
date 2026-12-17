/// @file
/// @brief A new clip's and row's colour: a hash of the song's colour seed and its key
///        (`project::colour_offset_for`), whatever random draws came before.

#include "definitions_cxx.hpp"
#include "model/edits/reversible_edit.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "support/note_edit_rig.h"
#include "support/session_rig.h"
#include "support/session_song.h"
#include "support/song_load.h"

#include "gui/ui/shell_host/session_edits.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "project/colour_key.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "util/colour_seed.h"
#include "util/synth_noise.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/error.h"
#include "cppspec.hpp"
#include "definitions_cxx.hpp"
#include "model/edits/reversible_edit.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "support/spec_main.h"
#include <expected>
#include <string_view>

namespace ss = deluge::ui::test::session;
namespace ne = deluge::ui::test::note_edit;
namespace spec = deluge::ui::scenes::spec;
namespace project = deluge::project;
using deluge::project::TrackKind;
using deluge::ui::scenes::bind::ClipPlace;

namespace {

/// @brief A new MIDI clip at the top of the session, through the host's session edits; null when refused.
Clip* new_clip() {
	const auto made = deluge::gui::shell_host::session_edits().create_clip(TrackKind::MIDI_OUT, ClipPlace{.row = -1});
	if (!made) {
		return nullptr;
	}
	for (Clip* clip : currentSong->live.clips.session_clips) {
		if (clip->id() == made->clip_id) {
			return clip;
		}
	}
	return nullptr;
}

/// @brief The colour a new clip with @p clip's id takes under @p seed.
int16_t derived(uint32_t seed, const Clip& clip) {
	return project::colour_offset_for(seed, project::ClipColourKey{project::ClipId{clip.id()}},
	                                  project::kClipColourMax);
}

/// @brief The colour a new row with @p key takes under the current song's seed.
int16_t derived_row(const project::ColourKey& key) {
	return project::colour_offset_for(currentSong->colour_seed(), key, project::kRowColourMax);
}

/// @brief The current instrument clip's row for @p pitch, made if it has none.
NoteRow* row_for_pitch(int32_t pitch) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = currentSong->setupModelStackWithCurrentClip(memory);
	return getCurrentInstrumentClip()->getOrCreateNoteRowForYNote(pitch, stack)->getNoteRowAllowNull();
}

/// @brief The colour offsets of @p clip's rows, bottom up.
std::vector<int32_t> row_colours(const InstrumentClip& clip) {
	std::vector<int32_t> out;
	for (const NoteRow& row : clip.noteRows) {
		out.push_back(row.colourOffset());
	}
	return out;
}

/// @brief A song file with one synth clip whose two rows were saved with colours 5 and 9.
constexpr std::string_view kSavedRowsSong = R"(<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.2.0" earliestCompatibleFirmware="4.1.0-alpha" timePerTimerTick="229" timerTickFraction="-1342177280" inputTickMagnitude="2">
	<instruments>
		<sound presetName="SY1" presetFolder="SYNTHS" polyphonic="poly" voicePriority="1" mode="subtractive">
			<osc1 type="square" transpose="0" cents="0" retrigPhase="-1" />
			<osc2 type="square" transpose="0" cents="0" retrigPhase="-1" />
			<unison num="1" detune="8" />
		</sound>
	</instruments>
	<sessionClips>
		<instrumentClip instrumentPresetName="SY1" instrumentPresetFolder="SYNTHS" length="1536" section="0" colourOffset="3">
			<soundParams volume="0x4CCCCCA8" pan="0x00000000" lpfFrequency="0x7FFFFFFF" />
			<noteRows>
				<noteRow y="60" colourOffset="5" />
				<noteRow y="62" colourOffset="9" />
			</noteRows>
		</instrumentClip>
	</sessionClips>
</song>
)";

} // namespace

// clang-format off
describe colour_derivation("a new clip's and row's colour from the song's seed and its key", $ {
	it("colours a new session clip by its id", _ {
		ss::Rig rig{ss::SongKind::Boot};
		Clip* clip = new_clip();
		expect(clip).not_().to_equal(nullptr);
		expect(clip->colourOffset()).to_equal(derived(currentSong->colour_seed(), *clip));
	});

	it("ignores draws from the audio noise between gestures", _ {
		ss::Rig rig{ss::SongKind::Boot};
		for (int i = 0; i < 1000; ++i) {
			(void)deluge::synth_noise.next();
		}
		Clip* clip = new_clip();
		expect(clip).not_().to_equal(nullptr);
		expect(clip->colourOffset()).to_equal(derived(currentSong->colour_seed(), *clip));
	});

	it("follows a pinned seed", _ {
		ss::Rig rig{ss::SongKind::Boot};
		const uint32_t before = currentSong->colour_seed();
		deluge_seed_colours(7);
		Clip* clip = new_clip();
		deluge::pin_colour_seed(std::nullopt);
		currentSong->set_colour_seed(before);
		expect(clip).not_().to_equal(nullptr);
		expect(clip->colourOffset()).to_equal(derived(7, *clip));
	});

	it("colours a new melodic row by its clip and pitch", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		NoteRow* row = row_for_pitch(100);
		expect(row).not_().to_be_null("the new row");
		const project::ClipId clip{getCurrentInstrumentClip()->id()};
		expect(static_cast<int32_t>(row->colourOffset()))
		    .to_equal(static_cast<int32_t>(derived_row(project::PitchRowColourKey{.clip = clip, .y = 100})));
	});

	it("gives a re-created melodic row its old colour", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		InstrumentClip* clip = getCurrentInstrumentClip();
		const int32_t first = row_for_pitch(100)->colourOffset();
		int32_t index = 0;
		(void)clip->getNoteRowForYNote(100, &index);
		(void)clip->detachNoteRowAtIndex(index);
		expect(static_cast<int32_t>(row_for_pitch(100)->colourOffset())).to_equal(first);
	});

	it("colours a new kit row by its row id", _ {
		ne::Rig rig{ne::SongKind::KIT};
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = currentSong->setupModelStackWithCurrentClip(memory);
		NoteRow* row = getCurrentInstrumentClip()->createNewNoteRowForKit(stack, false, nullptr);
		expect(row).not_().to_be_null("the new kit row");
		const std::optional<project::NoteRowId> id = row->row_id();
		expect(id.has_value()).to_be_true("the row's id");
		expect(static_cast<int32_t>(row->colourOffset()))
		    .to_equal(static_cast<int32_t>(derived_row(project::KitRowColourKey{id.value_or(project::NoteRowId{})})));
	});

	it("colours a kit row an Edit adds, as the add-drum gesture does for a MIDI or gate drum", _ {
		ne::Rig rig{ne::SongKind::KIT};
		InstrumentClip* clip = getCurrentInstrumentClip();
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::AddNoteRow add{project::ClipId{clip->id()}, static_cast<int32_t>(std::ssize(clip->noteRows)),
		                              std::nullopt};
		expect(deluge::edits::apply(ctx, add, nullptr)).to_equal(Error::NONE);
		const std::optional<project::NoteRowId> id = add.id();
		expect(id.has_value()).to_be_true("the added row's id");
		const NoteRow* row = nullptr;
		for (const NoteRow& r : clip->noteRows) {
			if (r.row_id() == id) {
				row = &r;
			}
		}
		expect(row).not_().to_be_null("the added row");
		if (row == nullptr || !id) {
			return;
		}
		expect(static_cast<int32_t>(row->colourOffset()))
		    .to_equal(static_cast<int32_t>(derived_row(project::KitRowColourKey{*id})));
	});

	it("gives a melodic row an undo makes again its old colour", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		InstrumentClip* clip = getCurrentInstrumentClip();
		NoteRow* made = row_for_pitch(100);
		const int32_t first = made->colourOffset();
		const std::optional<project::NoteRowId> id = made->row_id();
		expect(id.has_value()).to_be_true("the row's id");
		int32_t index = 0;
		(void)clip->getNoteRowForYNote(100, &index);
		(void)clip->detachNoteRowAtIndex(index);
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::SetRowNotes undo{project::NoteRowAddress{.clip = project::ClipId{clip->id()},
		                                                        .row = id.value_or(project::NoteRowId{})},
		                                100, false, NoteVector{}, std::nullopt, 0};
		expect(deluge::edits::apply(ctx, undo, nullptr)).to_equal(Error::NONE);
		const NoteRow* again = clip->getNoteRowForYNote(100);
		expect(again).not_().to_be_null("the row made again");
		if (again != nullptr) {
			expect(static_cast<int32_t>(again->colourOffset())).to_equal(first);
		}
	});

	it("colours rows a scale change makes", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		NoteRow* row = getCurrentInstrumentClip()->getNoteRowFromId(101);
		expect(row).not_().to_be_null("the made row");
		const project::ClipId clip{getCurrentInstrumentClip()->id()};
		expect(static_cast<int32_t>(row->colourOffset()))
		    .to_equal(static_cast<int32_t>(derived_row(project::PitchRowColourKey{.clip = clip, .y = 101})));
	});

	it("keeps a loaded song's saved colours", _ {
		Song* song = spec::load_song(kSavedRowsSong);
		expect(song).not_().to_be_null("the loaded song");
		if (song == nullptr) {
			return;
		}
		Clip* clip = song->live.clips.session_clips.empty() ? nullptr : song->live.clips.session_clips[0];
		expect(clip).not_().to_be_null("the loaded clip");
		if (clip == nullptr) {
			return;
		}
		expect(static_cast<int32_t>(clip->colourOffset())).to_equal(3);
		expect(row_colours(*static_cast<InstrumentClip*>(clip))).to_equal(std::vector<int32_t>{5, 9});
	});

	it("keeps a cloned clip's row colours", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		InstrumentClip* source = getCurrentInstrumentClip();
		const std::vector<int32_t> before = row_colours(*source);
		const auto made = deluge::gui::shell_host::session_edits().clone_clip(
		    project::ClipAddress{.clip_id = source->id()}, ClipPlace{.row = 1});
		expect(made.has_value()).to_be_true("the clone");
		Clip* clone = nullptr;
		for (Clip* c : currentSong->live.clips.session_clips) {
			if (made && c->id() == made->clip_id) {
				clone = c;
			}
		}
		expect(clone).not_().to_be_null("the clone in the session");
		if (clone == nullptr) {
			return;
		}
		expect(row_colours(*static_cast<InstrumentClip*>(clone))).to_equal(before);
	});
});
// clang-format on

DELUGE_SPEC(colour_derivation_spec, colour_derivation)
