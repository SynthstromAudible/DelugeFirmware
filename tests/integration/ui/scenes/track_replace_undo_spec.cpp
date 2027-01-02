/// @file
/// @brief A replaced track: its own state (colour, default velocity, arranger mute, solo and arm, Track Link) moves to
///        its new instrument record to record, and every output, parked ones too, follows its record.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "io/midi/learned_midi.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/control_write.h"
#include "model/drum/drum.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/learn_mapping.h"
#include "model/edits/preview_scope.h"
#include "model/edits/record_projection.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/track_edits.h"
#include "model/edits/write_recorder.h"
#include "model/fx/chain_params.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/param_held.h"
#include "model/session/output_swaps.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param.h"
#include "playback/playback_handler.h"
#include "plugin/types/param.h"
#include "ports/clip_output.h"
#include "ports/instrument_clip_view.h"
#include "ports/lister.h"
#include "ports/preset_load.h"
#include "ports/track_edits.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/player_block.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "project/mapping_table.h"
#include "project/note.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "project/while_recording.h"
#include "storage/load/instrument_load.h"
#include "storage/preset_acquisition.h"
#include "storage/storage_manager.h"
#include "support/held_gestures.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/preset_load.h"

#include "project/track_kind.h"
#include "support/arranger_rig.h"
#include "support/param_store_digest.h"
#include "support/preset_card.h"
#include "support/song_fixture.h"
#include "support/track_digests.h"
#include "support/transport_ticks.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.gesture;

namespace spec = deluge::ui::scenes::spec;
namespace ar = deluge::ui::test::arranger;
using deluge::project::ClipId;
using deluge::project::TrackId;
using deluge::project::TrackKind;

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

/// @return @p digest without the param lanes keyed by @p clip: an unlisted clip's, which wait in the stores for the
/// redo that lists it again, as any removed clip's do.
std::string without_clip(const std::string& digest, uint32_t clip) {
	std::string kept;
	std::size_t at = 0;
	while (at < digest.size()) {
		const std::size_t owner = digest.find("owner ", at);
		if (owner == std::string::npos) {
			kept += digest.substr(at);
			break;
		}
		const std::size_t end = digest.find(';', owner);
		const std::string_view key =
		    std::string_view{digest}.substr(owner + 6, digest.find(' ', owner + 6) - owner - 6);
		kept += digest.substr(at, owner - at);
		if (!key.ends_with(std::format(".{}", clip))) {
			kept += digest.substr(owner, end + 1 - owner);
		}
		at = end + 1;
	}
	return kept;
}

/// @brief Puts a note of @p length at @p pos on @p clip's row for @p y_note.
void add_note(Song& song, InstrumentClip& clip, int32_t y_note, int32_t pos, int32_t length) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* with_row =
	    clip.getOrCreateNoteRowForYNote(y_note, setupModelStackWithTimelineCounter(memory, &song, &clip));
	NoteRow* const row = with_row->getNoteRow();
	if (const auto at = row->write_notes().insert_sorted(pos); at.has_value()) {
		row->write_notes()[*at] = deluge::project::new_note(row->notes()[*at].pos, length, static_cast<uint8_t>(64));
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
	deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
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

/// @return The redo steps the history holds.
int32_t redo_steps() {
	int32_t steps = 0;
	for (const Action* step = actionLogger.firstAction[AFTER]; step != nullptr; step = step->nextAction) {
		++steps;
	}
	return steps;
}

namespace bind = deluge::ui::scenes::bind;

/// @brief Runs the instrument load's job until nothing is in flight.
void run_out() {
	for (int32_t i = 0; i < 20000 && deluge::storage::load::instrumentLoad.inFlight(); ++i) {
		deluge::storage::load::instrumentLoad.routine();
	}
}

/// @brief A visit to the preset load browser over a synth track on SYNTHS/SYNT000, with a state of its own and one
///        older undo step: the track's own visit from the arranger, or its clip's from the clip's view.
struct Visit {
	spec::SongFixture song = spec::make_synth_song();
	Song* const saved = currentSong;
	inline static bind::FolderListing listing; ///< SYNTHS, as the browser holds it
	bind::PresetLoad& port = deluge::ports::preset_load();
	TrackId track{};

	explicit Visit(bool from_clip) {
		spec::write_load_presets();
		song.instrument->name = "SYNT000";
		song.instrument->dirPath = "SYNTHS";
		song.instrument->mightExistOnCard = true;
		spec::activate(song);
		spec::make_current(song.song);
		with_active_clip(song);
		give_track_state(*song.instrument);
		track = TrackId{song.instrument->id().value_or(0)};
		if (from_clip) {
			deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		}
		else {
			deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		}
		actionLogger.deleteAllLogs();
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::AddInstance add{track, {.clip = std::nullopt, .pos = 0, .length = 96}};
		(void)deluge::edits::apply(ctx, add,
		                           deluge::edits::StepOpening{.type = ActionType::CLIP_INSTANCE_EDIT,
		                                                      .addition = ActionAddition::NOT_ALLOWED});
		deluge::ports::bind_preset_load_instrument(OutputType::SYNTH, song.instrument, from_clip ? song.clip : nullptr);
	}
	~Visit() {
		run_out();
		port.show_listing(nullptr);
		deluge::app::take_down_uis();
		spec::make_current(saved);
	}
	Visit(const Visit&) = delete;
	Visit& operator=(const Visit&) = delete;

	/// @brief Another gesture's step: an instance of the visit's track at @p pos, in a step of a recording's kind,
	///        the one kind besides the visit's own that opens a step while the visit is open. The type stands in for a
	///        take's step: an edit of any other type would fold into the visit's step.
	Error other_step(int32_t pos) {
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		const TrackId on{on_track()->id().value_or(0)};
		deluge::edits::AddInstance add{on, {.clip = std::nullopt, .pos = pos, .length = 96}};
		return deluge::edits::apply(
		    ctx, add, deluge::edits::StepOpening{.type = ActionType::RECORD, .addition = ActionAddition::NOT_ALLOWED});
	}

	/// @return The address of the cutoff of the track the visit is on, in the visit's clip.
	[[nodiscard]] deluge::project::ParamAddress lpf() const {
		return {.owner = deluge::project::OwnerId::instrument(*on_track()->id()),
		        .space = deluge::project::ParamSpace::ENGINE,
		        .id = deluge::plugin::ParamId{deluge::modulation::params::LOCAL_LPF_FREQ},
		        .clip_id = song.clip->id()};
	}

	/// @return The cutoff's value in the visit's clip, if it resolves.
	[[nodiscard]] std::optional<int64_t> lpf_value() const {
		const deluge::project::DocAutoParam* lane =
		    currentSong->project.resolve_param(lpf(), deluge::edits::recorder());
		return lane != nullptr ? std::optional{deluge::project::clip_value(
		                             deluge::project::baseline_for(currentSong->project, lpf()), *lane)}
		                       : std::nullopt;
	}

	/// @brief The visit opens on SYNTHS.
	void open() {
		port.begin();
		bind::Lister& lister = deluge::ports::lister();
		lister.request(bind::ListingSpec{.path = "SYNTHS", .song_instruments = bind::SongInstruments::SYNTH});
		listing = lister.poll() == bind::ListerPoll::Landed ? lister.take() : bind::FolderListing{};
		port.show_listing(&listing);
	}

	/// @return The target of the listed entry @p name (without its extension).
	[[nodiscard]] static bind::LoadTarget at(std::string_view name) {
		bind::LoadTarget target{.name = std::string{name}, .dir = "SYNTHS"};
		for (std::size_t i = 0; i < listing.size(); ++i) {
			const bind::ListingEntry e = *listing.at(i);
			if (e.name == name || e.name == std::string{name} + ".XML") {
				target.entry = bind::LoadEntry{.name = std::string{e.name},
				                               .folder = e.folder,
				                               .maybe_on_card = e.maybe_on_card,
				                               .instrument = e.instrument};
			}
		}
		return target;
	}

	/// @brief The scroll lands on @p name, and its load settles.
	void land(std::string_view name) {
		(void)port.scroll_load(at(name));
		run_out();
		(void)port.take_outcome();
	}

	/// @return The output on the visit's track (its first listed output).
	[[nodiscard]] Output* on_track() const { return currentSong->live.media.first_output; }
};

/// @return Whether the pool holds, for a step, an output named @p name.
bool held_named(std::string_view name) {
	for (const Output* output : currentSong->live.parked.parked()) {
		if (output->name == name && currentSong->live.parked.held(*output)) {
			return true;
		}
	}
	return false;
}

/// @return A MIDI instrument for a replace, on channel @p channel.
Instrument* fresh_midi(int32_t channel) {
	return StorageManager::createNewNonAudioInstrument(OutputType::MIDI_OUT, channel, -1);
}

/// @return @p f's kit with three drums, notes on each row, a state of its own, on a root view with no history.
spec::SongFixture& kit_song(spec::SongFixture& f, int32_t notes_per_row = 3) {
	with_active_clip(f);
	for (int32_t r = 0; r < 3; ++r) {
		Drum* const drum = spec::add_drum<SoundDrum>(f);
		int32_t index = 0;
		NoteRow* const row = f.clip->getNoteRowForDrum(drum, &index);
		for (int32_t n = 0; row != nullptr && n < notes_per_row; ++n) {
			if (const auto at = row->write_notes().insert_sorted((r * 7) + (n * 3)); at.has_value()) {
				row->write_notes()[*at] =
				    deluge::project::new_note(row->notes()[*at].pos, 2, static_cast<uint8_t>(40 + r));
			}
		}
	}
	give_track_state(*f.instrument);
	deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
	actionLogger.deleteAllLogs();
	return f;
}

/// @return The boot song's synth clip, with a second empty session clip on its track after it, and no history.
InstrumentClip* two_clip_synth() {
	auto* const clip = static_cast<InstrumentClip*>(currentSong->live.clips.session_clips[0]);
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	deluge::edits::AddClip copy{TrackId{clip->output->id().value_or(0)}, deluge::model::ClipList::Session, 1,
	                            ClipId{clip->id()}};
	(void)deluge::edits::apply(ctx, copy, nullptr);
	actionLogger.deleteAllLogs();
	return clip;
}

/// @return The session clip at @p index.
InstrumentClip* session_clip_at(int32_t index) {
	return static_cast<InstrumentClip*>(currentSong->live.clips.session_clips[index]);
}

/// @return A blank kit, made as a preset load makes one, with its params held for its first clip.
Instrument* fresh_kit() {
	ParamManagerForTimeline params;
	params.setupUnpatched();
	deluge::model::initGlobalParams(&params);
	Instrument* fresh = StorageManager::createNewInstrument(OutputType::KIT, &params);
	if (fresh == nullptr) {
		return nullptr;
	}
	deluge::bridge::hold_params(*fresh, nullptr, &params, true);
	return fresh;
}

/// @return A blank synth named @p name, listed first in @p song with no clips, in a step of its own.
Instrument* listed_bare_synth(Song& song, std::string_view name) {
	Instrument* bare = fresh_synth();
	if (bare == nullptr) {
		return nullptr;
	}
	bare->name = std::string{name};
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::CreateTrack create{deluge::edits::park_new_output(song, *bare), 0};
	(void)deluge::edits::apply(ctx, create, deluge::edits::kTrackStep);
	return bare;
}

/// @brief The song played for @p ms milliseconds: each millisecond's due ticks, then a render block.
void play_for(int32_t ms) {
	for (int32_t at = 0; at < ms; ++at) {
		deluge::ui::test::run_transport_ticks_until(AudioEngine::audioSampleTimer + 44);
		deluge::players::playBlock(*currentSong);
	}
}

/// @brief The transport as it was, put back at the case's end.
struct Transport {
	uint8_t state = playbackHandler.playbackState;
	~Transport() { playbackHandler.playbackState = state; }
};

} // namespace

// clang-format off
describe track_replace_undo("a replaced track's state and its undo", ${
	it("a replace hands the track's state over, and the old instrument's record keeps nothing", _ {
		spec::SongFixture made = spec::make_synth_song();
		spec::SongFixture& f = with_active_clip(made);
		const uint32_t old_id = f.instrument->id().value_or(0);
		give_track_state(*f.instrument);
		Instrument* fresh = fresh_synth();
		expect(fresh).not_().to_be_null();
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
		expect(f.song->live.parked.find(TrackId{old_id})).not_().to_be_null();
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
	it("a kit replaced by a synth undoes to the kit's own clips, rows, notes and state, and redoes", _ {
		spec::SongFixture made = spec::make_kit_song();
		spec::SongFixture& f = kit_song(made);
		Instrument* const kit = f.instrument;
		const uint32_t kit_id = kit->id().value_or(0);
		const uint32_t original_id = f.clip->id();
		Clip* const original = f.clip;
		Instrument* synth = fresh_synth();
		if (synth == nullptr) {
			return;
		}
		const std::string before = song_digest(*f.song, kit_id);
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::replace_track(ctx, *kit, *synth, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		expect(undo_steps()).to_equal(1);
		const std::string after = song_digest(*f.song, kit_id);
		const uint32_t copy_id = f.song->live.clips.session_clips[0]->id();
		expect(copy_id).not_().to_equal(original_id);
		expect(undo()).to_be_true();
		expect(without_clip(song_digest(*f.song, kit_id), copy_id)).to_equal(before);
		expect(f.song->clipForId(original_id)).to_equal(original);
		expect(redo()).to_be_true();
		expect(song_digest(*f.song, kit_id)).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("an arrangement instance of a kit clip plays the copy after a replace, and the original after its undo", _ {
		spec::SongFixture made = spec::make_kit_song();
		spec::SongFixture& f = kit_song(made);
		Instrument* const kit = f.instrument;
		const uint32_t kit_id = kit->id().value_or(0);
		const uint32_t original_id = f.clip->id();
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::AddInstance instance{TrackId{kit_id}, {.clip = ClipId{original_id}, .pos = 0, .length = f.clip->loopLength()}};
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			(void)instance.apply(ctx);
		}
		const auto played = [&](uint32_t track) {
			const deluge::project::Track* record = f.song->project.topology.track(TrackId{track});
			return record != nullptr && record->instances.size() == 1 ? std::to_underlying(record->instances[0].clip) : uint32_t{0};
		};
		expect(played(kit_id)).to_equal(original_id);
		Instrument* synth = fresh_synth();
		if (synth == nullptr) {
			return;
		}
		const std::string before = song_digest(*f.song, kit_id);
		expect(deluge::edits::replace_track(ctx, *kit, *synth, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		const uint32_t synth_id = synth->id().value_or(0);
		const uint32_t copy_id = f.song->live.clips.session_clips[0]->id();
		expect(played(synth_id)).to_equal(copy_id);
		expect(f.song->clipForId(copy_id)->output).to_equal(static_cast<Output*>(synth));
		const std::string after = song_digest(*f.song, kit_id);
		expect(undo()).to_be_true();
		expect(played(kit_id)).to_equal(original_id);
		expect(without_clip(song_digest(*f.song, kit_id), copy_id)).to_equal(before);
		expect(redo()).to_be_true();
		expect(played(synth_id)).to_equal(copy_id);
		expect(song_digest(*f.song, kit_id)).to_equal(after);
		expect(f.song->live.clip_stage.waiting.size()).to_equal(std::size_t{0}); // no clip waits past the redo
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a synth replace undone while the session plays gives the synth its clip back as the active one", _ {
		spec::SongFixture made = spec::make_synth_song();
		spec::SongFixture& f = replace_song(made);
		const Transport saved;
		Instrument* const synth = f.instrument;
		f.clip->activeIfNoSolo = true;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		Instrument* other = fresh_synth();
		if (other == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::replace_track(ctx, *synth, *other, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		expect(f.clip->output).to_equal(static_cast<Output*>(other));
		expect(undo()).to_be_true();
		expect(f.clip->output).to_equal(static_cast<Output*>(synth));
		expect(synth->getActiveClip()).to_equal(static_cast<Clip*>(f.clip));
		expect(f.clip->activeIfNoSolo).to_be_true();
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a playing kit clip plays on through a replace and its undo", _ {
		spec::SongFixture made = spec::make_kit_song();
		spec::SongFixture& f = kit_song(made);
		const Transport saved;
		Clip* const original = f.clip;
		const uint32_t original_id = original->id();
		original->activeIfNoSolo = true;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		original->lastProcessedPos = 30;
		Instrument* synth = fresh_synth();
		if (synth == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::replace_track(ctx, *f.instrument, *synth, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		Clip* const copy = f.song->live.clips.session_clips[0];
		expect(std::pair{copy->activeIfNoSolo, copy->lastProcessedPos}).to_equal(std::pair{true, int32_t{30}});
		expect(undo()).to_be_true();
		Clip* const back = f.song->clipForId(original_id);
		expect(back).to_equal(original);
		expect(std::pair{back->activeIfNoSolo, back->lastProcessedPos}).to_equal(std::pair{true, int32_t{30}});
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a kit replace step counts its originals' notes, and the budget's drop lets go of them", _ {
		spec::SongFixture made = spec::make_kit_song();
		spec::SongFixture& f = kit_song(made, 700);
		Instrument* const kit = f.instrument;
		kit->name = "BUDGET";
		const uint32_t original_id = f.clip->id();
		Instrument* synth = fresh_synth();
		if (synth == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::replace_track(ctx, *kit, *synth, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		const Action* const step = actionLogger.firstAction[BEFORE];
		expect(step).not_().to_be_null();
		if (step == nullptr) {
			return;
		}
		expect(step->memory_bytes()).to_be_greater_than(2000 * sizeof(Note));
		Instrument* midi = fresh_midi(5);
		if (midi == nullptr) {
			return;
		}
		// A later step: the budget never drops the newest
		expect(deluge::edits::replace_track(ctx, *synth, *midi, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		actionLogger.set_budget_for_test(1);
		actionLogger.enforce_budget();
		actionLogger.reset_budget_for_test();
		expect(undo_steps()).to_equal(1);
		expect(held_named("BUDGET")).to_be_false();
		expect(f.song->live.unlisted_clips.holds(deluge::project::ClipId{original_id})).to_be_false();
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a second replace in the run copies nothing", _ {
		spec::SongFixture made = spec::make_kit_song();
		spec::SongFixture& f = kit_song(made);
		Instrument* const kit = f.instrument;
		const uint32_t kit_id = kit->id().value_or(0);
		const TrackId origin{kit_id};
		const std::string before = song_digest(*f.song, kit_id);
		const std::size_t clips = f.song->live.clips.session_clips.size();
		Instrument* first = fresh_synth();
		Instrument* second = fresh_synth();
		if (first == nullptr || second == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::replace_track(ctx, *kit, *first, deluge::edits::preset_run_step(origin))).to_equal(Error::NONE);
		expect(deluge::edits::replace_track(ctx, *first, *second, deluge::edits::preset_run_step(origin))).to_equal(Error::NONE);
		expect(std::pair{undo_steps(), f.song->live.clips.session_clips.size()}).to_equal(std::pair{1, clips});
		const uint32_t copy_id = f.song->live.clips.session_clips[0]->id();
		expect(undo()).to_be_true();
		expect(without_clip(song_digest(*f.song, kit_id), copy_id)).to_equal(before);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("an arranger type change synth to kit is one step, and undo gives the synth back", _ {
		deluge::ui::scenes::spec::write_load_presets();
		ar::Rig rig{ar::SongKind::BOOT};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		const std::string before = ar::model_digest();
		const int32_t steps = undo_steps();
		(void)deluge::ports::track_edits().change_track_type(ar::track(0), TrackKind::KIT);
		ar::settle_loads();
		expect(currentSong->getOutputFromIndex(0)->type).to_equal(OutputType::KIT);
		expect(undo_steps()).to_equal(steps + 1);
		expect(undo()).to_be_true();
		expect(ar::model_digest()).to_equal(before);
	});

	it("a kit type change with no step to record into lists the kit and frees each output once", _ {
		deluge::ui::scenes::spec::write_load_presets();
		ar::Rig rig{ar::SongKind::BOOT};
		deluge::app::take_down_uis(); // no root view: no step opens
		(void)deluge::ports::track_edits().change_track_type(ar::track(0), TrackKind::KIT);
		ar::settle_loads();
		actionLogger.deleteAllLogs();
		AudioEngine::awaitRetired();
		expect(currentSong->getOutputFromIndex(0)->type).to_equal(OutputType::KIT);
	});

	it("three preset steps on one track are one step", _ {
		deluge::ui::scenes::spec::write_load_presets();
		ar::Rig rig{ar::SongKind::BOOT};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		const std::string name = currentSong->getOutputFromIndex(0)->name;
		const int32_t steps = undo_steps();
		for (int32_t i = 0; i < 3; ++i) {
			deluge::ports::track_edits().step_track_preset(ar::track(0), 1);
			ar::settle_loads();
		}
		const std::string last = currentSong->getOutputFromIndex(0)->name;
		expect(last).not_().to_equal(name);
		expect(undo_steps()).to_equal(steps + 1);
		expect(undo()).to_be_true();
		expect(currentSong->getOutputFromIndex(0)->name).to_equal(name);
		expect(redo()).to_be_true();
		expect(currentSong->getOutputFromIndex(0)->name).to_equal(last);
	});

	it("an arranger preset step back to the run's first preset, edited, wakes its instrument, and the run records nothing", _ {
		deluge::ui::scenes::spec::write_load_presets();
		ar::Rig rig{ar::SongKind::BOOT};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		Output* const first = currentSong->getOutputFromIndex(0);
		static_cast<Instrument*>(first)->editedByUser = true; // main keeps only an edited one to scroll back to
		const int32_t steps = undo_steps();
		deluge::ports::track_edits().step_track_preset(ar::track(0), 1);
		ar::settle_loads();
		expect(currentSong->getOutputFromIndex(0)).not_().to_equal(first);
		deluge::ports::track_edits().step_track_preset(ar::track(0), -1);
		ar::settle_loads();
		expect(currentSong->getOutputFromIndex(0)).to_equal(first); // woken, not read off the card again
		expect(undo_steps()).to_equal(steps);
	});

	it("a preset completion after another gesture opened a step records its own", _ {
		deluge::ui::scenes::spec::write_load_presets();
		ar::Rig rig{ar::SongKind::BOOT};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		const int32_t steps = undo_steps();
		deluge::ports::track_edits().step_track_preset(ar::track(0), 1);
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::AddInstance add{ar::track(0), {.clip = std::nullopt, .pos = 0, .length = 96}};
		expect(deluge::edits::apply(ctx, add, deluge::edits::StepOpening{.type = ActionType::CLIP_INSTANCE_EDIT, .addition = ActionAddition::NOT_ALLOWED})).to_equal(Error::NONE);
		ar::settle_loads();
		expect(undo_steps()).to_equal(steps + 2);
	});

	it("a visit that lands three presets and commits is one step; its undo gives the track's own instrument", _ {
		Visit visit{false};
		const std::string before = song_digest(*currentSong, std::to_underlying(visit.track));
		const int32_t steps = undo_steps();
		visit.open();
		visit.land("SYNT001");
		visit.land("SYNT002");
		visit.port.commit(Visit::at("BASS"));
		run_out();
		expect(visit.on_track()->name).to_equal(std::string{"BASS"});
		expect(undo_steps()).to_equal(steps + 1);
		expect(undo()).to_be_true();
		expect(visit.on_track()).to_equal(static_cast<Output*>(visit.song.instrument));
		expect(song_digest(*currentSong, std::to_underlying(visit.track))).to_equal(before);
	});

	it("a visit cancelled after three presets leaves the history as it was and no redo", _ {
		Visit visit{false};
		const std::string before = song_digest(*currentSong, std::to_underlying(visit.track));
		const int32_t steps = undo_steps();
		visit.open();
		for (const std::string_view name : {"SYNT001", "SYNT002", "BASS"}) {
			visit.land(name);
		}
		expect(visit.on_track()->name).to_equal(std::string{"BASS"});
		visit.port.revert(Visit::at("BASS"));
		run_out();
		expect(undo_steps()).to_equal(steps);
		expect(redo_steps()).to_equal(0);
		expect(visit.on_track()).to_equal(static_cast<Output*>(visit.song.instrument));
		expect(song_digest(*currentSong, std::to_underlying(visit.track))).to_equal(before);
		for (const std::string_view name : {"SYNT001", "SYNT002", "BASS"}) {
			expect(held_named(name)).to_be_false();
		}
	});

	it("a visit cancelled after a preset keeps what there was to redo before it", _ {
		Visit visit{false};
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::AddInstance add{visit.track, {.clip = std::nullopt, .pos = 0, .length = 96}};
		expect(deluge::edits::apply(ctx, add, deluge::edits::StepOpening{.type = ActionType::CLIP_INSTANCE_EDIT, .addition = ActionAddition::NOT_ALLOWED})).to_equal(Error::NONE);
		expect(undo()).to_be_true();
		const int32_t steps = undo_steps();
		visit.open();
		visit.land("SYNT001");
		visit.port.revert(Visit::at("SYNT001"));
		run_out();
		expect(undo_steps()).to_equal(steps);
		expect(redo_steps()).to_equal(1);
		expect(visit.on_track()).to_equal(static_cast<Output*>(visit.song.instrument));
	});

	it("a visit that lands nothing records nothing", _ {
		Visit visit{false};
		const int32_t steps = undo_steps();
		visit.open();
		visit.port.revert(Visit::at("SYNT000"));
		run_out();
		expect(undo_steps()).to_equal(steps);
		expect(visit.on_track()).to_equal(static_cast<Output*>(visit.song.instrument));
	});

	it("a preset an older step holds is not woken by a visit, and that step's undo brings it back", _ {
		Visit visit{false};
		Instrument* const held = visit.song.instrument;
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		Instrument* const now = fresh_synth();
		expect(deluge::edits::replace_track(ctx, *held, *now, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		expect(currentSong->live.parked.held(*held)).to_be_true();
		deluge::ports::bind_preset_load_instrument(OutputType::SYNTH, now, nullptr);
		visit.open();
		visit.land("SYNT000");
		expect(visit.on_track()->name).to_equal(std::string{"SYNT000"});
		expect(visit.on_track()).not_().to_equal(static_cast<Output*>(held));
		expect(currentSong->live.parked.held(*held)).to_be_true();
		visit.port.commit(Visit::at("SYNT000"));
		run_out();
		expect(undo()).to_be_true(); // the visit
		expect(undo()).to_be_true(); // the replace
		expect(visit.on_track()).to_equal(static_cast<Output*>(held));
	});

	it("a clip's visit from its view that commits after two presets is one step", _ {
		Visit visit{true};
		const int32_t steps = undo_steps();
		visit.open();
		visit.land("SYNT001");
		visit.port.commit(Visit::at("SYNT002"));
		run_out();
		expect(visit.song.clip->output->name).to_equal(std::string{"SYNT002"});
		expect(undo_steps()).to_equal(steps + 1);
		expect(undo()).to_be_true();
		expect(visit.song.clip->output).to_equal(static_cast<Output*>(visit.song.instrument));
	});

	it("a session rows type change of a clip on a two-clip synth track to a kit moves that clip alone, one step", _ {
		deluge::ui::scenes::spec::write_load_presets();
		ar::Rig rig{ar::SongKind::BOOT};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		InstrumentClip* const clip = two_clip_synth();
		Output* const synth = clip->output;
		const std::string before = ar::model_digest();
		const int32_t steps = undo_steps();
		(void)deluge::model::output_swaps::change_output_type(OutputType::KIT, *clip, false, deluge::storage::PresetConsumer::SessionRowsChangeType, false);
		ar::settle_loads();
		expect(session_clip_at(0)->output->type).to_equal(OutputType::KIT);
		expect(session_clip_at(1)->output).to_equal(synth);
		expect(currentSong->getNumOutputs()).to_equal(2);
		expect(undo_steps()).to_equal(steps + 1);
		expect(actionLogger.revert(BEFORE, false, true)).to_be_true(); // BACK: the arranger's row scroll goes back too
		expect(ar::model_digest()).to_equal(before);
		expect(currentSong->getNumOutputs()).to_equal(1);
	});

	it("a session rows type change of a lone clip to a kit and back plays the copy each time, and undo the original", _ {
		deluge::ui::scenes::spec::write_load_presets();
		ar::Rig rig{ar::SongKind::BOOT};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		for (const OutputType type : {OutputType::KIT, OutputType::SYNTH}) {
			(void)deluge::model::output_swaps::change_output_type(type, *session_clip_at(0), false, deluge::storage::PresetConsumer::SessionRowsChangeType, false);
			ar::settle_loads();
			expect(session_clip_at(0)->output->type).to_equal(type);
			expect(session_clip_at(0)->output->getActiveClip()).to_equal(static_cast<Clip*>(session_clip_at(0)));
		}
		expect(actionLogger.revert(BEFORE, false, true)).to_be_true();
		expect(session_clip_at(0)->output->getActiveClip()).to_equal(static_cast<Clip*>(session_clip_at(0)));
	});

	it("a clip-view preset step of a lone clip replaces its track as a run: two steps, one undo", _ {
		deluge::ui::scenes::spec::write_load_presets();
		ar::Rig rig{ar::SongKind::BOOT};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		const std::string name = currentSong->getOutputFromIndex(0)->name;
		const int32_t steps = undo_steps();
		for (int32_t i = 0; i < 2; ++i) {
			deluge::model::output_swaps::navigate_presets_for_clip(1, *session_clip_at(0), {.ui_idle = true});
			ar::settle_loads();
		}
		expect(currentSong->getOutputFromIndex(0)->name).not_().to_equal(name);
		expect(undo_steps()).to_equal(steps + 1);
		expect(undo()).to_be_true();
		expect(currentSong->getOutputFromIndex(0)->name).to_equal(name);
	});

	it("a new blank instrument from the clip view is one step", _ {
		deluge::ui::scenes::spec::write_load_presets();
		ar::Rig rig{ar::SongKind::BOOT};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		const std::string before = ar::model_digest();
		const int32_t steps = undo_steps();
		InstrumentClip* const clip = session_clip_at(0);
		expect(deluge::ports::create_new_instrument(clip, OutputType::SYNTH, false, {.name = "SYNT099"})).not_().to_equal(static_cast<InstrumentClip*>(nullptr));
		expect(currentSong->getOutputFromIndex(0)->name).to_equal(std::string{"SYNT099"});
		expect(undo_steps()).to_equal(steps + 1);
		expect(undo()).to_be_true();
		expect(ar::model_digest()).to_equal(before);
	});

	it("a new blank kit from the clip view of a synth's lone clip is one step, and undo gives the synth back", _ {
		deluge::ui::scenes::spec::write_load_presets();
		ar::Rig rig{ar::SongKind::BOOT};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		const std::string before = ar::model_digest();
		const int32_t steps = undo_steps();
		expect(deluge::ports::create_new_instrument(session_clip_at(0), OutputType::KIT, false, {.name = "KIT099"})).to_equal(session_clip_at(0));
		expect(currentSong->getOutputFromIndex(0)->type).to_equal(OutputType::KIT);
		expect(session_clip_at(0)->output->type).to_equal(OutputType::KIT);
		expect(session_clip_at(0)->output->getActiveClip()).to_equal(static_cast<Clip*>(session_clip_at(0))); // the copy
		expect(undo_steps()).to_equal(steps + 1);
		expect(undo()).to_be_true();
		expect(ar::model_digest()).to_equal(before);
		expect(session_clip_at(0)->output->getActiveClip()).to_equal(static_cast<Clip*>(session_clip_at(0)));
	});

	it("a preset step back to a new blank synth wakes it, and the run back where it started records nothing", _ {
		deluge::ui::scenes::spec::write_load_presets();
		ar::Rig rig{ar::SongKind::BOOT};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		InstrumentClip* clip = deluge::ports::create_new_instrument(session_clip_at(0), OutputType::SYNTH, false, {.name = "SYNT099"});
		expect(clip).not_().to_equal(static_cast<InstrumentClip*>(nullptr));
		Output* const blank = clip->output;
		const int32_t steps = undo_steps();
		deluge::model::output_swaps::navigate_presets_for_clip(1, *session_clip_at(0), {.ui_idle = true});
		ar::settle_loads();
		expect(currentSong->getOutputFromIndex(0)->name).not_().to_equal(std::string{"SYNT099"});
		expect(currentSong->live.parked.held(*blank)).to_be_true(); // the run's step holds it
		deluge::model::output_swaps::navigate_presets_for_clip(-1, *session_clip_at(0), {.ui_idle = true});
		ar::settle_loads();
		expect(currentSong->getOutputFromIndex(0)).to_equal(blank); // woken, not read again
		expect(undo_steps()).to_equal(steps); // a run back where it started records nothing
	});

	it("a per-clip move that empties its track deletes it in the same step, and undo lists it again with its state", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		Output* const midi = currentSong->getOutputFromIndex(2);
		Output* const cv = currentSong->getOutputFromIndex(3);
		give_track_state(*static_cast<Instrument*>(midi));
		actionLogger.deleteAllLogs();
		auto* const clip = static_cast<InstrumentClip*>(currentSong->getSessionClipWithOutput(midi));
		const std::string before = ar::model_digest();
		const int32_t outputs = currentSong->getNumOutputs();
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		expect(deluge::edits::move_clip_to_output(ctx, *clip, *cv, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		expect(clip->output).to_equal(cv);
		expect(currentSong->getNumOutputs()).to_equal(outputs - 1);
		expect(undo_steps()).to_equal(1);
		expect(undo()).to_be_true();
		expect(ar::model_digest()).to_equal(before);
		expect(clip->output).to_equal(midi);
	});

	it("a MIDI track's channel steps are one step", _ {
		ar::Rig rig{ar::SongKind::ARRANGED};
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		const auto channel = [] { return static_cast<const NonAudioInstrument*>(currentSong->getOutputFromIndex(2))->getChannel(); };
		const int32_t start = channel();
		const int32_t steps = undo_steps();
		for (int32_t i = 0; i < 3; ++i) {
			deluge::ports::track_edits().step_track_preset(ar::track(2), 1);
		}
		expect(channel()).not_().to_equal(start);
		expect(undo_steps()).to_equal(steps + 1);
		expect(undo()).to_be_true();
		expect(channel()).to_equal(start);
	});

	it("a visit from a synth to a synth to a kit undoes to the synth and its clip, and redoes", _ {
		spec::SongFixture made = spec::make_synth_song();
		spec::SongFixture& f = with_active_clip(made);
		give_track_state(*f.instrument);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		const uint32_t track = f.instrument->id().value_or(0);
		const std::string before = song_digest(*f.song, track);
		Instrument* synth = fresh_synth();
		Instrument* kit = fresh_kit();
		if (synth == nullptr || kit == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::PreviewScope visit;
		visit.open(deluge::edits::kTrackStep.type);
		expect(deluge::edits::replace_track(ctx, *f.instrument, *synth, visit.step())).to_equal(Error::NONE);
		expect(deluge::edits::replace_track(ctx, *synth, *kit, visit.step())).to_equal(Error::NONE);
		visit.commit();
		expect(undo_steps()).to_equal(1);
		expect(f.song->live.clips.session_clips.size()).to_equal(std::size_t{1});
		if (f.song->live.clips.session_clips.size() != 1) {
			return;
		}
		const uint32_t copy_id = f.song->live.clips.session_clips[0]->id();
		expect(undo()).to_be_true();
		expect(f.song->live.clips.session_clips.size()).to_equal(std::size_t{1});
		expect(f.song->clipForId(f.clip->id())).to_equal(static_cast<Clip*>(f.clip));
		expect(f.clip->output).to_equal(static_cast<Output*>(f.instrument));
		expect(without_clip(song_digest(*f.song, track), copy_id)).to_equal(before);
		expect(redo()).to_be_true();
		expect(f.song->live.clips.session_clips.size()).to_equal(std::size_t{1});
		if (f.song->live.clips.session_clips.size() == 1) {
			expect(f.song->live.clips.session_clips[0]->output).to_equal(static_cast<Output*>(kit));
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a kit replace on a track with no clips is one step, and keeps the steps before it", _ {
		spec::SongFixture made = spec::make_synth_song();
		with_active_clip(made);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		Instrument* bare = listed_bare_synth(*made.song, "BARE");
		Instrument* kit = fresh_kit();
		if (bare == nullptr || kit == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*made.song, made.song->project};
		expect(deluge::edits::replace_track(ctx, *bare, *kit, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		expect(undo_steps()).to_equal(2);
		expect(undo()).to_be_true();
		expect(made.song->getOutputFromIndex(0)).to_equal(static_cast<Output*>(bare));
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a synth preset run on a track with a clip holds only the device it started from", _ {
		spec::SongFixture made = spec::make_synth_song();
		spec::SongFixture& f = with_active_clip(made);
		give_track_state(*f.instrument);
		f.instrument->name = "ORIGIN";
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		const TrackId origin{f.instrument->id().value_or(0)};
		std::array<Instrument*, 3> run{fresh_synth(), fresh_synth(), fresh_synth()};
		if (run[0] == nullptr || run[1] == nullptr || run[2] == nullptr) {
			return;
		}
		run[0]->name = "RUN1";
		run[1]->name = "RUN2";
		run[2]->name = "RUN3";
		deluge::edits::Context ctx{*f.song, f.song->project};
		Instrument* on = f.instrument;
		for (Instrument* next : run) {
			expect(deluge::edits::replace_track(ctx, *on, *next, deluge::edits::preset_run_step(origin))).to_equal(Error::NONE);
			on = next;
		}
		expect(undo_steps()).to_equal(1);
		expect(std::array{held_named("ORIGIN"), held_named("RUN1"), held_named("RUN2")}).to_equal(std::array{true, false, false});
		expect(undo()).to_be_true();
		expect(f.clip->output).to_equal(static_cast<Output*>(f.instrument));
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a convert to audio of a playing soloed clip undoes to the clip active and soloing", _ {
		spec::SongFixture made = spec::make_synth_song();
		spec::SongFixture& f = with_active_clip(made);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		const Transport saved;
		f.clip->activeIfNoSolo = true;
		f.clip->soloingInSessionMode = true;
		f.song->anyClipsSoloing = true;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		deluge::edits::Context ctx{*f.song, f.song->project};
		const auto audio = deluge::edits::convert_to_audio(ctx, *f.instrument, f.clip, deluge::edits::kTrackStep);
		expect(audio.has_value()).to_be_true();
		expect(undo()).to_be_true();
		expect(std::pair{f.clip->activeIfNoSolo, f.clip->soloingInSessionMode}).to_equal(std::pair{true, true});
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a convert to audio of a track with no clips sets its audio track up", _ {
		spec::SongFixture made = spec::make_synth_song();
		with_active_clip(made);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		Instrument* bare = listed_bare_synth(*made.song, "BARE");
		if (bare == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*made.song, made.song->project};
		const auto audio = deluge::edits::convert_to_audio(ctx, *bare, nullptr, deluge::edits::kTrackStep);
		expect(audio.has_value()).to_be_true();
		if (audio) {
			expect((*audio)->inValidState).to_be_true();
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a playing kit clip's copy plays on after a replace, and the original after its undo", _ {
		spec::SongFixture made = spec::make_kit_song();
		spec::SongFixture& f = kit_song(made);
		const Transport saved;
		Clip* const original = f.clip;
		original->activeIfNoSolo = true;
		spec::make_current(f.song);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip); // the session plays, as from a clip's view
		playbackHandler.playbackState = 0;
		playbackHandler.recording = RecordingMode::OFF;
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		const int32_t started_at = original->lastProcessedPos;
		play_for(40);
		expect(original->lastProcessedPos).not_().to_equal(started_at); // the song plays
		Instrument* synth = fresh_synth();
		if (synth == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::replace_track(ctx, *f.instrument, *synth, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		Clip* const copy = f.song->live.clips.session_clips[0];
		const int32_t copy_at = copy->lastProcessedPos;
		play_for(40);
		expect(synth->getActiveClip()).to_equal(copy);
		expect(f.song->isClipActive(copy)).to_be_true();
		expect(copy->lastProcessedPos).not_().to_equal(copy_at);
		expect(undo()).to_be_true();
		const int32_t original_at = original->lastProcessedPos;
		play_for(40);
		expect(f.instrument->getActiveClip()).to_equal(original);
		expect(f.song->isClipActive(original)).to_be_true();
		expect(original->lastProcessedPos).not_().to_equal(original_at);
		playbackHandler.endPlayback();
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a kit swap keeps a clip armed to solo armed to solo, and its undo too", _ {
		spec::SongFixture made = spec::make_kit_song();
		spec::SongFixture& f = kit_song(made);
		f.clip->armState = ArmState::ON_TO_SOLO;
		Instrument* synth = fresh_synth();
		if (synth == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::replace_track(ctx, *f.instrument, *synth, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		expect(std::to_underlying(f.song->live.clips.session_clips[0]->armState)).to_equal(std::to_underlying(ArmState::ON_TO_SOLO));
		expect(undo()).to_be_true();
		expect(std::to_underlying(f.clip->armState)).to_equal(std::to_underlying(ArmState::ON_TO_SOLO));
		f.clip->armState = ArmState::OFF;
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("hands a replaced clip's launch over and back twice", _ {
		spec::SongFixture made = spec::make_kit_song();
		spec::SongFixture& f = kit_song(made);
		f.clip->armState = ArmState::ON_TO_SOLO;
		f.clip->activeIfNoSolo = true;
		Instrument* synth = fresh_synth();
		expect(synth).not_().to_be_null();
		if (synth == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::replace_track(ctx, *f.instrument, *synth, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		Clip* const copy = f.song->live.clips.session_clips[0];
		for (int round = 0; round < 2; ++round) {
			expect(undo()).to_be_true();
			expect(std::pair{std::to_underlying(f.clip->armState), f.clip->activeIfNoSolo})
			    .to_equal(std::pair{std::to_underlying(ArmState::ON_TO_SOLO), true});
			expect(redo()).to_be_true();
			expect(std::pair{std::to_underlying(copy->armState), copy->activeIfNoSolo})
			    .to_equal(std::pair{std::to_underlying(ArmState::ON_TO_SOLO), true});
		}
		copy->armState = ArmState::OFF;
		f.clip->armState = ArmState::OFF;
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("converts a clip to audio and back with its launch as on next", _ {
		spec::SongFixture made = spec::make_synth_song();
		spec::SongFixture& f = with_active_clip(made);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		const Transport saved;
		f.clip->activeIfNoSolo = true;
		f.clip->soloingInSessionMode = true;
		f.song->anyClipsSoloing = true;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		deluge::edits::Context ctx{*f.song, f.song->project};
		const auto audio = deluge::edits::convert_to_audio(ctx, *f.instrument, f.clip, deluge::edits::kTrackStep);
		expect(audio.has_value()).to_be_true();
		Clip* const converted = f.song->live.clips.session_clips[0];
		// The audio clip starts silent while playing (its solo flag as makeAudioClipFrom left it); the undo gives the
		// original its launch back, and each redo lists the audio clip again silent and unsoloed, as on next
		expect(converted->activeIfNoSolo).to_be_false();
		const std::pair<bool, bool> silent{false, false};
		for (int round = 0; round < 2; ++round) {
			expect(undo()).to_be_true();
			expect(std::pair{f.clip->activeIfNoSolo, f.clip->soloingInSessionMode}).to_equal(std::pair{true, true});
			expect(redo()).to_be_true();
			expect(std::pair{converted->activeIfNoSolo, converted->soloingInSessionMode}).to_equal(silent);
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a step back onto a run's first device after the run broke steps nothing back", _ {
		spec::SongFixture made = spec::make_synth_song();
		spec::SongFixture& f = with_active_clip(made);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		const TrackId origin{f.instrument->id().value_or(0)};
		Instrument* first = fresh_synth();
		Instrument* second = fresh_synth();
		if (first == nullptr || second == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*f.song, f.song->project};
		const deluge::edits::StepOpening opening = deluge::edits::preset_step_on(origin);
		expect(deluge::edits::replace_track(ctx, *f.instrument, *first, opening)).to_equal(Error::NONE);
		const TrackId on_first{first->id().value_or(0)};
		deluge::edits::preset_run_landed(opening, on_first);
		// Another gesture's step, then a completion the run's opening was taken for before it
		const deluge::edits::StepOpening stale = deluge::edits::preset_step_on(on_first);
		deluge::edits::AddInstance add{on_first, {.clip = std::nullopt, .pos = 0, .length = 96}};
		expect(deluge::edits::apply(ctx, add, deluge::edits::StepOpening{.type = ActionType::CLIP_INSTANCE_EDIT, .addition = ActionAddition::NOT_ALLOWED})).to_equal(Error::NONE);
		expect(deluge::edits::replace_track(ctx, *first, *second, stale)).to_equal(Error::NONE);
		const TrackId on_second{second->id().value_or(0)};
		deluge::edits::preset_run_landed(stale, on_second);
		expect(deluge::edits::step_back_to_run_origin(*f.instrument, on_second)).to_be_false();
		expect(f.song->getOutputFromIndex(0)).to_equal(static_cast<Output*>(second));
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("a song's new history starts no run from an old one's", _ {
		spec::SongFixture made = spec::make_synth_song();
		spec::SongFixture& f = with_active_clip(made);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger); // an undo step opens only on a root view
		actionLogger.deleteAllLogs();
		const TrackId origin{f.instrument->id().value_or(0)};
		Instrument* first = fresh_synth();
		if (first == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*f.song, f.song->project};
		const deluge::edits::StepOpening opening = deluge::edits::preset_step_on(origin);
		expect(deluge::edits::replace_track(ctx, *f.instrument, *first, opening)).to_equal(Error::NONE);
		const TrackId on_first{first->id().value_or(0)};
		deluge::edits::preset_run_landed(opening, on_first);
		actionLogger.deleteAllLogs();
		const deluge::edits::StepOpening fresh = deluge::edits::preset_step_on(on_first);
		expect(fresh.run.has_value()).to_be_true();
		if (fresh.run) {
			expect(fresh.run->scope).to_equal(std::to_underlying(on_first));
		}
		spec::make_current(nullptr);
	});

	it("a visit whose cancel is refused stands as its step, on the preset it landed", _ {
		Visit visit{false};
		const int32_t steps = undo_steps();
		visit.open();
		visit.land("SYNT001");
		visit.land("SYNT002");
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		deluge::ui::scenes::spec::hold(deluge::ui::shell::Gesture::Auditioning); // a mode up on another root view: the step stays where it is
		visit.port.revert(Visit::at("SYNT002"));
		run_out();
		deluge::ui::scenes::spec::let_go(deluge::ui::shell::Gesture::Auditioning);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kArranger);
		expect(visit.on_track()->name).to_equal(std::string{"SYNT002"});
		expect(undo_steps()).to_equal(steps + 1);
		expect(undo()).to_be_true();
		expect(visit.on_track()).to_equal(static_cast<Output*>(visit.song.instrument));
	});

	it("folds a knob turned after a landing into the visit's step, which Back takes back with it", _ {
		Visit visit{true};
		const int32_t steps = undo_steps();
		visit.open();
		visit.land("SYNT001");
		expect(visit.on_track()->name).to_equal(std::string{"SYNT001"});
		const std::optional<int64_t> landed = visit.lpf_value();
		expect(landed.has_value()).to_be_true();
		expect(deluge::model::control_write(
		           *currentSong, {.address = visit.lpf(), .value = 40, .source = deluge::model::ControlSource::Knob},
		           {}, deluge::project::WhileRecording::Record))
		    .to_equal(Error::NONE);
		expect(visit.lpf_value()).not_().to_equal(landed);
		expect(undo_steps()).to_equal(steps + 1); // the visit's own step holds the turn
		visit.port.revert(Visit::at("SYNT001"));
		run_out();
		expect(visit.on_track()->name).to_equal(std::string{"SYNT000"});
		expect(undo_steps()).to_equal(steps);
	});

	it("a visit another gesture's step came after stands as its step on Back, on the preset it landed", _ {
		Visit visit{false};
		const int32_t steps = undo_steps();
		visit.open();
		visit.land("SYNT001");
		expect(visit.other_step(384)).to_equal(Error::NONE);
		visit.port.revert(Visit::at("SYNT001"));
		run_out();
		expect(visit.on_track()->name).to_equal(std::string{"SYNT001"});
		expect(undo_steps()).to_equal(steps + 2);
	});

	it("a visit another gesture's step came between two of its landings stands as its steps on Back", _ {
		Visit visit{false};
		const int32_t steps = undo_steps();
		visit.open();
		visit.land("SYNT001");
		expect(visit.other_step(384)).to_equal(Error::NONE);
		visit.land("SYNT002");
		visit.port.revert(Visit::at("SYNT002"));
		run_out();
		expect(visit.on_track()->name).to_equal(std::string{"SYNT002"});
		expect(undo_steps()).to_equal(steps + 3);
	});
});
// clang-format on

DELUGE_SPEC(track_replace_undo_spec, track_replace_undo)
