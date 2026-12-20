/// @file
/// @brief A replaced track: its own state (colour, default velocity, arranger mute, solo and arm, Track Link) moves to
///        its new instrument record to record, and every output, parked ones too, follows its record.

#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "io/midi/learned_midi.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/learn_mapping.h"
#include "model/edits/record_projection.h"
#include "model/edits/track_edits.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/param_held.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "processing/sound/sound_instrument.h"
#include "project/capture_stores.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "project/mapping_table.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/version_capture.h"
#include "storage/storage_manager.h"

#include "support/param_store_digest.h"
#include "support/song_fixture.h"
#include "support/track_digests.h"

#include <cstdint>
#include <optional>
#include <string>
#include <tuple>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace spec = deluge::ui::scenes::spec;
using deluge::project::TrackId;

namespace {

/// @return A blank synth, made as a preset load makes one, with its params held for its first clip.
Instrument* fresh_synth() {
	ParamManagerForTimeline params;
	Instrument* fresh = StorageManager::createNewInstrument(OutputType::SYNTH, &params);
	if (fresh == nullptr) {
		return nullptr;
	}
	static_cast<SoundInstrument*>(fresh)->setupAsBlankSynth(&params, false);
	deluge::bridge::hold_params(*fresh, nullptr, &params, true);
	return fresh;
}

/// @brief Gives @p output a state of its own that is the track's: a colour, a default velocity, muted and armed in the
///        arranger, and Track Link on; marks it edited, so a replace parks it.
void give_track_state(Instrument& output) {
	const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
	output.setColour(40);
	output.setDefaultVelocity(99);
	output.mutedInArrangementMode = true;
	output.armedForRecording = true;
	output.seedDocOutputIdentity();
	if (output.doc() != nullptr) {
		output.writeDoc()->track_link = true;
	}
	output.editedByUser = true;
}

/// @return @p f, its synth playing its clip as a song's own does (the fixture leaves it with no active clip).
spec::SongFixture& with_active_clip(spec::SongFixture& f) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip));
	return f;
}

/// @return The ids of @p song's listed outputs, space-separated, in order.
std::string listed_ids(Song& song) {
	std::string out;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		out += std::to_string(output->id().value_or(0)) + " ";
	}
	return out;
}

/// @return What a replace and its undo must keep: the listed tracks, the clips and their rows, the param stores and
///         @p track's state.
std::string song_digest(Song& song, uint32_t track) {
	return listed_ids(song) + "\n" + spec::clip_rows_digest(song) + "\n" + spec::param_store_digest(song.project) + "\n"
	       + spec::track_state_digest(song, track);
}

/// @brief Puts a note of @p length at @p pos on @p clip's row for @p y_note.
void add_note(Song& song, InstrumentClip& clip, int32_t y_note, int32_t pos, int32_t length) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* with_row =
	    clip.getOrCreateNoteRowForYNote(y_note, setupModelStackWithTimelineCounter(memory, &song, &clip));
	NoteRow* const row = with_row->getNoteRow();
	if (const auto at = row->notes.insertSorted(pos); at.has_value()) {
		row->notes[*at].setLength(length);
		row->notes[*at].setVelocity(64);
	}
}

/// @return @p f's synth track with notes, a state of its own and a learned input, on a root view with no history.
spec::SongFixture& replace_song(spec::SongFixture& f) {
	with_active_clip(f);
	add_note(*f.song, *f.clip, 60, 0, 24);
	add_note(*f.song, *f.clip, 64, 48, 12);
	give_track_state(*f.instrument);
	LearnedMIDI input;
	input.channelOrZone = 5;
	(void)deluge::edits::learnedMappingIn(*f.song, deluge::project::TrackInputTarget{f.instrument->id().value_or(0)},
	                                      input);
	setRootUILowLevel(&arrangerView); // an undo step opens only on a root view
	actionLogger.deleteAllLogs();
	return f;
}

/// @return The undo steps the history holds.
int32_t undo_steps() {
	int32_t steps = 0;
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		++steps;
	}
	return steps;
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

/// @return A MIDI instrument for a replace, on channel @p channel.
Instrument* fresh_midi(int32_t channel) {
	return StorageManager::createNewNonAudioInstrument(OutputType::MIDI_OUT, channel, -1);
}

} // namespace

// clang-format off
describe track_replace_undo("a replaced track's state and its undo", ${
	it("a replace hands the track's state over, and the old instrument's record keeps nothing", _ {
		spec::SongFixture made = spec::make_synth_song();
		spec::SongFixture& f = with_active_clip(made);
		const uint32_t old_id = f.instrument->id().value_or(0);
		give_track_state(*f.instrument);
		Instrument* fresh = fresh_synth();
		expect(fresh != nullptr ? 1 : 0).to_equal(1);
		if (fresh == nullptr) {
			return;
		}
		f.song->replaceInstrument(f.instrument, fresh);
		const uint32_t new_id = fresh->id().value_or(0);
		expect(spec::track_state_digest(*f.song, new_id))
		    .to_equal(std::string{fresh->name} + " colour=40 muted=true solo=false armed=true link=true velocity=99 input=255/255");
		const deluge::project::DocOutput* old_record = f.song->project.output_structure.find(old_id);
		expect(old_record != nullptr ? std::tuple{old_record->identity->colour, old_record->arrangement->muted_in_arrangement,
		                                          old_record->arrangement->armed_for_recording, old_record->track_link}
		                             : std::tuple{int16_t{-1}, true, true, true})
		    .to_equal(std::tuple{int16_t{0}, false, false, false});
		spec::make_current(nullptr);
	});

	it("a parked output's restored record reaches its fields", _ {
		spec::SongFixture made = spec::make_synth_song();
		spec::SongFixture& f = with_active_clip(made);
		const uint32_t old_id = f.instrument->id().value_or(0);
		give_track_state(*f.instrument);
		const deluge::project::Shared<deluge::project::DocOutput> before =
		    deluge::project::OutputRecords::live(f.song->project, old_id);
		Instrument* fresh = fresh_synth();
		if (fresh == nullptr) {
			return;
		}
		f.song->replaceInstrument(f.instrument, fresh);
		expect(f.song->live.parked.find(TrackId{old_id}) != nullptr ? 1 : 0).to_equal(1);
		deluge::project::CapturedVersions restored;
		restored.of<deluge::project::OutputRecords>().push_back(
		    {.key = old_id, .before = deluge::project::OutputRecords::live(f.song->project, old_id), .after = before});
		{
			const deluge::project::LaneWriteScope undo{deluge::project::LaneWrite::Undo};
			deluge::edits::Context ctx{*f.song, f.song->project};
			deluge::edits::restore_and_follow(ctx, restored);
		}
		expect(spec::track_state_digest(*f.song, old_id))
		    .to_equal(std::string{f.instrument->name} + " colour=40 muted=true solo=false armed=true link=true velocity=99 input=255/255");
		spec::make_current(nullptr);
	});
	it("a synth track replaced by a MIDI instrument undoes to the synth, its clip and its state, and redoes", _ {
		spec::SongFixture made = spec::make_synth_song();
		spec::SongFixture& f = replace_song(made);
		Instrument* const synth = f.instrument;
		const uint32_t synth_id = synth->id().value_or(0);
		Instrument* midi = fresh_midi(5);
		if (midi == nullptr) {
			return;
		}
		const std::string before = song_digest(*f.song, synth_id);
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::replace_track(ctx, *synth, *midi, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		expect(f.song->live.parked.held(*synth)).to_be_true();
		expect(undo_steps()).to_equal(1);
		const std::string after = song_digest(*f.song, synth_id);
		expect(undo()).to_be_true();
		expect(song_digest(*f.song, synth_id)).to_equal(before);
		expect(redo()).to_be_true();
		expect(song_digest(*f.song, synth_id)).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a MIDI to CV replace keeps the history it found", _ {
		spec::SongFixture made = spec::make_synth_song();
		spec::SongFixture& f = replace_song(made);
		Instrument* const synth = f.instrument;
		const uint32_t synth_id = synth->id().value_or(0);
		const std::string before = song_digest(*f.song, synth_id);
		Instrument* midi = fresh_midi(5);
		if (midi == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::replace_track(ctx, *synth, *midi, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		Instrument* cv = StorageManager::createNewNonAudioInstrument(OutputType::CV, 0, -1);
		if (cv == nullptr) {
			return;
		}
		expect(deluge::edits::replace_track(ctx, *midi, *cv, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		expect(undo_steps()).to_equal(2);
		expect(undo()).to_be_true();
		expect(undo()).to_be_true();
		expect(song_digest(*f.song, synth_id)).to_equal(before);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a replace with no step leaves the song as replaceInstrument did", _ {
		spec::SongFixture stepped_made = spec::make_synth_song();
		spec::SongFixture& stepped = replace_song(stepped_made);
		Instrument* midi = fresh_midi(5);
		if (midi == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*stepped.song, stepped.song->project};
		expect(deluge::edits::replace_track(ctx, *stepped.instrument, *midi, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		const std::string by_step = spec::clip_rows_digest(*stepped.song) + spec::track_state_digest(*stepped.song, midi->id().value_or(0));
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);

		spec::SongFixture plain_made = spec::make_synth_song();
		spec::SongFixture& plain = replace_song(plain_made);
		Instrument* plain_midi = fresh_midi(5);
		if (plain_midi == nullptr) {
			return;
		}
		plain.song->replaceInstrument(plain.instrument, plain_midi);
		expect(spec::clip_rows_digest(*plain.song) + spec::track_state_digest(*plain.song, plain_midi->id().value_or(0))).to_equal(by_step);
		spec::make_current(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(track_replace_undo_spec, track_replace_undo)
