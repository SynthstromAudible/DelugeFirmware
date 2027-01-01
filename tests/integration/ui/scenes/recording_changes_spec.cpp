// The changes the render makes to a recording take, on the channel: noted in a fixed table, then recorded by id into
// the take's RECORD step where no gesture holds one, as exact inverses; a note that waits for its row is made then.

#include "app/hosts.h"
#include "base/error.h"
#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/step_owner.h"
#include "model/channel/instance_copy.h"
#include "model/channel/recording_changes.h"
#include "model/channel/take_repeats.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/clear_clip.h"
#include "model/edits/clip_length.h"
#include "model/edits/edit.h"
#include "model/edits/record_note.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/take_edits.h"
#include "model/edits/take_writes.h"
#include "model/fx/chain_params.h"
#include "model/instrument/melodic_instrument.h"
#include "model/model_stack.h"
#include "model/note/ahead_repeat.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/note/row_publication.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/setting_projection.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/instance_list.h"
#include "model/topology/render_instances.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/record_events.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "playback/recording_pass.h"
#include "ports/session_root.h"
#include "ports/undo_navigation.h"
#include "ports/undo_record.h"
#include "processing/players/clip_player.h"
#include "processing/players/played_row.h"
#include "processing/sound/sound_drum.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/doc_audio_clip.h"
#include "project/iterance.h"
#include "support/menu_over_root_up.h"
#include "util/render_model_writes.h"

#include "project/lane_write_scope.h"
#include "project/note_address.h"
#include "project/note_probability.h"
#include "project/topology/ids.h"
#include "storage/audio/audio_file.h"
#include "support/live_notes.h"
#include "support/pattern_card.h"
#include "support/resident_sample.h"
#include "support/row_playing.h"
#include "support/song_fixture.h"
#include "support/song_load.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::channel::RecordingChange;
using Kind = deluge::channel::RecordingChange::Kind;
using deluge::playback::RecordingPass;
using deluge::project::ClipId;
using deluge::project::NoteRowAddress;
using deluge::project::TakeKey;
using deluge::project::TakeKind;
using deluge::project::TakeMark;

namespace {

ClipId id_of(const Clip& clip) {
	return ClipId{clip.id()};
}

NoteRowAddress row_address(spec::SongFixture& f, int32_t y) {
	NoteRow* row = f.clip->getNoteRowForYNote(y);
	return row != nullptr ? deluge::bridge::address_of(*f.clip, *row).value_or(NoteRowAddress{}) : NoteRowAddress{};
}

std::size_t notes_at(spec::SongFixture& f, int32_t y) {
	NoteRow* row = f.clip->getNoteRowForYNote(y);
	return row != nullptr ? row->notes().size() : 0;
}

/// The records in the newest step.
std::size_t records_in_newest_step() {
	std::size_t count = 0;
	const Action* step = actionLogger.firstAction[BEFORE];
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		count++;
	}
	return count;
}

/// A note at @p pos of @p length.
Note note_of(int32_t pos, int32_t length, uint8_t velocity = 80) {
	Note note;
	note.pos = pos;
	note.length = length;
	note.velocity = velocity;
	return note;
}

/// A take's sample, as the recorder leaves it.
constexpr const char* kTake = "SAMPLES/RECORD/REC001.WAV";

/// An audio clip's sample record and name: the path, start, end and attack, and the clip's name.
using SampleRecord = std::tuple<std::string, uint64_t, uint64_t, int32_t, std::string>;

/// The record seed_before() leaves.
const SampleRecord kBefore{std::string{}, 0, 100, 0, std::string{"before"}};

/// @p clip's sample record and name.
SampleRecord sample_record(AudioClip& clip) {
	const deluge::project::DocAudioClip& d = *clip.doc();
	return {d.file_path, d.start_pos, d.end_pos, clip.attack(), clip.name};
}

/// @p clip's record as before a take: no sample, an end and attack of its own, named "before".
void seed_before(AudioClip& clip) {
	const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh};
	clip.setSampleFilePath("");
	clip.setSampleStartPos(0);
	clip.setSampleEndPos(100);
	clip.setAttack(0);
	clip.setName("before");
}

/// A take of @p clip finished on the render tier: its holder has the sample at @p path and its window, as the finish
/// leaves it, and the finish is noted.
void finish_take(AudioClip& clip, const char* path, uint64_t start, uint64_t end, bool pre_margin, bool record) {
	clip.sampleHolder.filePath = path;
	clip.sampleHolder.startPos = start;
	clip.sampleHolder.endPos = end;
	deluge::channel::note_audio_take_finished(clip, pre_margin, record);
}

/// The render's extend of @p clip's take to @p length, as its loop end makes it: the render's own length, and the
/// extend noted for the drain.
void render_extend(Clip& clip, int32_t length) {
	deluge::memory::noteRenderBlock(true);
	clip.extend_playback(length);
	deluge::channel::note_recording_change(
	    {.kind = Kind::CLIP_EXTENDED, .clip = id_of(clip), .new_length = static_cast<uint32_t>(length)});
	deluge::memory::noteRenderBlock(false);
}

/// @return @p clip's loop length as the render reads it, at the top of a block: the song's changes taken first, as
///         the render takes them (its view of the clip with them).
int32_t render_length(const Clip& clip) {
	currentSong->live.rows.settle(*currentSong);
	deluge::memory::noteRenderBlock(true);
	const int32_t length = clip.loopLength();
	deluge::memory::noteRenderBlock(false);
	return length;
}

/// The record pairs among @p step's records.
std::vector<const deluge::edits::RecordPairs*> pairs_in(const Action* step) {
	std::vector<const deluge::edits::RecordPairs*> found;
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		if (const auto* record =
		        dynamic_cast<const deluge::edits::RecordPairs*>(static_cast<const ConsequenceEdit*>(c)->inverse())) {
			found.push_back(record);
		}
	}
	return found;
}

/// How many pairs of store @p S @p step's records hold.
template <class S>
std::size_t pairs_count(const Action* step) {
	std::size_t count = 0;
	for (const auto* record : pairs_in(step)) {
		count += record->pairs().template of<S>().size();
	}
	return count;
}

/// A clean history and an empty channel for each case, with a view the root UI.
/// An arrangement take of @p clip from the arrangement's start, recording on the render: its instance open in its
/// output's copy, the clip @p length long, the arranger zoomed to 96 ticks a square.
/// @return 0, or which step of the setup failed.
int32_t begin_take_of(::Song& song, Clip& clip, int32_t length) {
	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, &song, &clip);
	clip.setLoopLength(length);
	song.persistentView.xZoom[NAVIGATION_ARRANGEMENT] = 96;
	Output& output = *clip.output;
	(void)output.setActiveClip(stack, PgmChangeSend::NEVER);
	if (output.getActiveClip() != &clip) {
		return 1;
	}
	if (!deluge::channel::arm_instance_copy(output)) {
		return 2;
	}
	if (!deluge::channel::begin_take_instance(output, clip, 0, length, true)) {
		return 3;
	}
	playbackHandler.recording = RecordingMode::ARRANGEMENT;
	output.recordingInArrangement = true;
	return clip.beginLinearRecording(stack, 0) == Error::NONE ? 0 : 4;
}

/// @brief begin_take_of() for @p f's clip, with a note at 0 (and near its end, @p late_note).
int32_t begin_arrangement_take(spec::SongFixture& f, int32_t length, ModelStackWithTimelineCounter* /*stack*/,
                               bool late_note = true) {
	spec::add_note(f.clip, 60, 0, 12);
	if (late_note) {
		spec::add_note(f.clip, 60, length - 172, 12);
	}
	return begin_take_of(*f.song, *f.clip, length);
}

/// @brief The arrangement take on @p output ends: its copy is released and its added ids forgotten.
void end_take_on(::Song& song, Output& output) {
	playbackHandler.recording = RecordingMode::OFF;
	output.recordingInArrangement = false;
	deluge::channel::end_take_instances(output);
	deluge::channel::commit_instance_copies(song);
	deluge::channel::forget_take_added(output);
}

/// The arrangement take on @p f's output ends: recording stops and the take's copy goes.
void end_arrangement_take(spec::SongFixture& f) {
	end_take_on(*f.song, *f.clip->output);
}

/// A row's notes as (position, length, velocity), for comparing rows by value.
using RowNotes = std::vector<std::tuple<int32_t, int32_t, int32_t>>;

/// @return The positions of @p clip's row at @p y's notes, in row order; none if it has no such row.
std::vector<int32_t> row_positions(InstrumentClip& clip, int32_t y) {
	std::vector<int32_t> positions;
	if (const NoteRow* row = clip.getNoteRowForYNote(y); row != nullptr) {
		for (const Note& note : row->notes()) {
			positions.push_back(note.pos);
		}
	}
	return positions;
}

/// @return @p clip's row at @p y's notes, or none if it has no such row.
RowNotes row_notes(InstrumentClip& clip, int32_t y) {
	RowNotes notes;
	if (const NoteRow* row = clip.getNoteRowForYNote(y); row != nullptr) {
		for (const Note& note : row->notes()) {
			notes.emplace_back(note.pos, note.length, note.velocity);
		}
	}
	return notes;
}

/// An arrangement take of @p f's clip, made as the render's clone is (arrangement-only, its source the clip, handed
/// in), recording into the arrangement as a session clip's take does: its output plays it. The take holds no repeat
/// ahead yet.
/// @return The take, or null if a step failed.
InstrumentClip* take_of(spec::SongFixture& f) {
	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
	{
		const deluge::project::LaneWriteScope fresh{deluge::project::LaneWrite::Fresh}; // the clone's own lanes
		if (f.clip->clone(stack, true) != Error::NONE) {
			return nullptr;
		}
	}
	auto* take = static_cast<InstrumentClip*>(stack->getTimelineCounter());
	take->setSection(255);
	if (!deluge::channel::note_made_clip(*take, deluge::model::ClipList::ArrangementOnly, 0,
	                                     deluge::channel::MadeKind::TAKE)) {
		return nullptr;
	}
	deluge::channel::hand_in_made_clips(*f.song);
	take->repeats.source.store(f.clip, std::memory_order_release);
	take->beingRecordedFromClip = f.clip;
	(void)take->output->setActiveClip(stack, PgmChangeSend::NEVER);
	playbackHandler.recording =
	    RecordingMode::ARRANGEMENT; // a session clip's take: its output records no clip of its own
	return take;
}

/// @brief Plays @p take's row at y 60 on the render from @p pos, its loop end: the row grows there.
void grow_at_loop_end(spec::SongFixture& f, InstrumentClip& take, int32_t pos) {
	NoteRow& row = *take.getNoteRowForYNote(60);
	deluge::ui::scenes::spec::row_playing::player_of(take, row).set_pos(pos);
	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, &take);
	ModelStackWithNoteRow* rowStack = take.getNoteRowForYNote(60, stack);
	deluge::memory::noteRenderBlock(true);
	deluge::players::PendingNoteOnList pending{};
	(void)take.player().play_row(*rowStack, row, 0, pending);
	deluge::memory::noteRenderBlock(false);
}

/// @return A clone of @p f's clip as take_of() makes one, but recorded from nothing: the drain leaves it alone, so it
///         grows only as append_as_before() grows it. Null if a step failed.
InstrumentClip* reference_of(spec::SongFixture& f) {
	InstrumentClip* reference = take_of(f);
	if (reference != nullptr) {
		reference->beingRecordedFromClip = nullptr;
		reference->repeats.source.store(nullptr, std::memory_order_relaxed);
	}
	return reference;
}

/// @p take's loop end, on the render.
void render_loop_end(spec::SongFixture& f, InstrumentClip& take) {
	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, &take);
	take.lastProcessedPos = take.loopLength();
	f.song->live.rows.settle(
	    *f.song); // the block's top: the render takes the song's changes, the take's view with them
	deluge::memory::noteRenderBlock(true);
	take.Clip::processCurrentPos(stack, 0); // the clip's own part: the loop end, no row played
	deluge::memory::noteRenderBlock(false);
}

/// @p reference grows by one repeat of @p f's clip at its loop end, as the render grew a take before the drain wrote
/// its repeats ahead.
void append_as_before(spec::SongFixture& f, InstrumentClip& reference) {
	alignas(ModelStackWithTimelineCounter) char thisMemory[MODEL_STACK_MAX_SIZE];
	alignas(ModelStackWithTimelineCounter) char otherMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* thisStack = setupModelStackWithTimelineCounter(thisMemory, f.song, &reference);
	ModelStackWithTimelineCounter* otherStack = setupModelStackWithTimelineCounter(otherMemory, f.song, f.clip);
	(void)reference.appendClip(thisStack, otherStack);
}

/// Recording stops: the take is no longer recorded from its source.
void stop_recording(InstrumentClip& take) {
	playbackHandler.recording = RecordingMode::OFF;
	take.output->recordingInArrangement = false;
	take.beingRecordedFromClip = nullptr;
}

/// @return The rows of a take of a pingpong source after its end lands at 150 (a quantized 192), with the drain's
///         repeat ahead (@p ahead) or with none.
RowNotes ended_pingpong_take(bool ahead) {
	spec::SongFixture f = spec::make_synth_song();
	deluge::channel::forget_recording_changes_of(*f.song);
	f.clip->setLoopLength(192);
	f.clip->sequenceDirectionMode = SequenceDirection::PINGPONG;
	spec::add_note(f.clip, 60, 0, 12);
	spec::add_note(f.clip, 60, 180, 30);
	f.song->persistentView.xZoom[NAVIGATION_ARRANGEMENT] = 96;
	InstrumentClip* take = take_of(f);
	if (take == nullptr) {
		return {};
	}
	Output& output = *take->output;
	output.recordingInArrangement = true; // the end an output recording into the arrangement reaches
	(void)deluge::channel::arm_instance_copy(output);
	(void)deluge::channel::begin_take_instance(output, *take, 0, 192, true);
	if (ahead) {
		deluge::channel::top_up_take_repeats(*f.song);
	}
	output.endAnyArrangementRecording(f.song, 150, 0); // off the render: lands at once
	RowNotes notes = row_notes(*take, 60);
	stop_recording(*take);
	end_take_on(*f.song, output);
	deluge::channel::forget_recording_changes_of(*f.song);
	return notes;
}

void fresh(const Song& song) {
	deluge::channel::forget_recording_changes_of(song);
	deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
	actionLogger.deleteAllLogs();
}

} // namespace

// clang-format off
describe recording_changes("a take's changes the render made, recorded at the drain", ${
	it("lengthens a linear recording on the render with no record write, and lands it at the drain as the take's pair", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		const int32_t length = f.clip->loopLength();
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		const uint32_t writes = deluge::render_record_writes();
		playbackHandler.recording = RecordingMode::NORMAL;
		deluge::memory::noteRenderBlock(true);
		f.clip->originalLength = length; // as the session's linear recording begins it
		f.clip->lastProcessedPos = length; // the loop end, as the render reaches it
		f.clip->repeatCount = 0;
		f.clip->processCurrentPos(stack, 0);
		deluge::memory::noteRenderBlock(false);
		playbackHandler.recording = RecordingMode::OFF;
		expect(deluge::render_record_writes()).to_equal(writes);
		expect(render_length(*f.clip)).to_equal(length * 2);
		expect(f.clip->loopLength()).to_equal(length);
		deluge::channel::record_recording_changes(*f.song);
		expect(f.clip->loopLength()).to_equal(length * 2);
		expect(pairs_count<deluge::project::ClipFieldRecords>(actionLogger.firstAction[BEFORE])).to_equal(1UZ);
		expect(records_in_newest_step()).to_equal(pairs_in(actionLogger.firstAction[BEFORE]).size());
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.clip->loopLength()).to_equal(length);
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(f.clip->loopLength()).to_equal(length * 2);
		fresh(*f.song);
	});

	it("hears an undo during a linear recording at once", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		const int32_t length = f.clip->loopLength();
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		render_extend(*f.clip, length * 2);
		deluge::channel::record_recording_changes(*f.song);
		render_extend(*f.clip, length * 3); // the next loop end, not yet drained
		expect(render_length(*f.clip)).to_equal(length * 3);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.clip->loopLength()).to_equal(length);
		expect(render_length(*f.clip)).to_equal(length);
		fresh(*f.song);
	});

	it("drops an extend a length change overtook before the drain", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		const int32_t length = f.clip->loopLength();
		render_extend(*f.clip, length * 2);
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::set_recorded_length(ctx, id_of(*f.clip), length + length / 2)).to_equal(Error::NONE);
		expect(render_length(*f.clip)).to_equal(length + length / 2);
		deluge::channel::record_recording_changes(*f.song);
		expect(f.clip->loopLength()).to_equal(length + length / 2);
		expect(actionLogger.history_broken()).to_be_false();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.clip->loopLength()).to_equal(length);
		fresh(*f.song);
	});

	it("lands an extend's length as the take's pair, which a stop later in the step folds into", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		const int32_t length = f.clip->loopLength();
		render_extend(*f.clip, length * 2);
		deluge::channel::record_recording_changes(*f.song);
		expect(f.clip->loopLength()).to_equal(length * 2);
		expect(pairs_count<deluge::project::ClipFieldRecords>(actionLogger.firstAction[BEFORE])).to_equal(1UZ);
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::set_recorded_length(ctx, id_of(*f.clip), length + length / 2)).to_equal(Error::NONE);
		expect(records_in_newest_step()).to_equal(std::size_t{1});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.clip->loopLength()).to_equal(length);
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(f.clip->loopLength()).to_equal(length + length / 2);
		fresh(*f.song);
	});

	it("undoes and redoes a take's notes, its extend and an instant stop's trim, all in the take's step", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		fresh(*f.song);
		const int32_t length = f.clip->loopLength();
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		render_extend(*f.clip, length * 2);
		deluge::channel::record_recording_changes(*f.song);
		const NoteRowAddress row = row_address(f, 60);
		deluge::edits::Context ctx{*f.song, f.song->project};
		const auto record_at = [&](int32_t pos) { return spec::record_live_note(*f.song, *f.clip, 60, pos); };
		expect(record_at(length + length / 16)).not_().to_equal(0);
		expect(record_at(length + length / 4)).not_().to_equal(0);
		expect(notes_at(f, 60)).to_equal(std::size_t{3});
		// The instant stop: the take's length cut short, its last note with it
		const uint32_t trimmed = length + length / 8;
		expect(deluge::edits::set_recorded_length(ctx, id_of(*f.clip), trimmed)).to_equal(Error::NONE);
		expect(f.clip->loopLength()).to_equal(static_cast<int32_t>(trimmed));
		expect(notes_at(f, 60)).to_equal(std::size_t{2});
		f.song->live.rows.settle(*f.song); // the block's top: the render takes the trim's view
		const uint32_t allocations = deluge::render_model_allocations();
		deluge::memory::noteRenderBlock(true);
		f.clip->finishLinearRecording(stack, nullptr, 0);
		deluge::memory::noteRenderBlock(false);
		expect(deluge::render_model_allocations()).to_equal(allocations);
		deluge::channel::record_recording_changes(*f.song);
		expect(actionLogger.firstAction[BEFORE]->nextAction).to_be_null(); // the take's one step
		for (int32_t pass = 0; pass < 2; pass++) {
			expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
			expect(f.clip->loopLength()).to_equal(length);
			expect(notes_at(f, 60)).to_equal(std::size_t{1});
			if (pass == 0) {
				expect(actionLogger.revert(AFTER, false, false)).to_be_true();
				expect(f.clip->loopLength()).to_equal(static_cast<int32_t>(trimmed));
				expect(notes_at(f, 60)).to_equal(std::size_t{2});
			}
		}
		fresh(*f.song);
	});

	it("folds a held note's lengthen into the take's pair on its row", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 48, 12);
		fresh(*f.song);
		expect(spec::record_live_note(*f.song, *f.clip, 60, 0)).not_().to_equal(0);
		// The lengthen, a frame of the take's as the drain writes it
		deluge::edits::record_take_writes(*f.song, actionLogger.firstAction[BEFORE],
		                                  [&] { f.clip->getNoteRowForYNote(60)->write_notes()[0].length = 24; });
		expect(records_in_newest_step()).to_equal(std::size_t{1});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(notes_at(f, 60)).to_equal(std::size_t{1});
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(f.clip->getNoteRowForYNote(60)->notes()[0].length).to_equal(24);
		fresh(*f.song);
	});

	it("lands a take's early notes at the drain as its pair, with no render write", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 48, 12);
		fresh(*f.song);
		auto& melodic = *static_cast<MelodicInstrument*>(f.clip->output);
		melodic.earlyNotes[60] = {.velocity = 90, .still_active = true};
		melodic.earlyNotes[64] = {.velocity = 80, .still_active = true};
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		const uint32_t writes = deluge::render_record_writes();
		deluge::memory::noteRenderBlock(true);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		deluge::memory::noteRenderBlock(false);
		expect(deluge::render_record_writes()).to_equal(writes);
		expect(notes_at(f, 60)).to_equal(1UZ);
		deluge::channel::record_recording_changes(*f.song);
		expect(notes_at(f, 60)).to_equal(2UZ);
		expect(notes_at(f, 64)).to_equal(1UZ);
		const Action* take = actionLogger.firstAction[BEFORE];
		expect(take != nullptr ? take->nextAction : nullptr).to_be_null();
		expect(records_in_newest_step()).to_equal(pairs_in(take).size());
		expect(pairs_count<deluge::project::NoteRowRecords>(take)).to_equal(2UZ);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(notes_at(f, 60)).to_equal(1UZ);
		expect(notes_at(f, 64)).to_equal(0UZ);
		expect(f.clip->getNoteRowForYNote(64)).not_().to_be_null(); // a row a note made is kept
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(notes_at(f, 60)).to_equal(2UZ);
		expect(notes_at(f, 64)).to_equal(1UZ);
		fresh(*f.song);
	});

	it("keeps a struck early note from playing twice", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 48, 12);
		fresh(*f.song);
		auto& melodic = *static_cast<MelodicInstrument*>(f.clip->output);
		melodic.earlyNotes[60] = {.velocity = 90, .still_active = false};
		melodic.earlyNotes[64] = {.velocity = 80, .still_active = false};
		f.song->live.rows.settle(*f.song); // the render plays the rows as published
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		playbackHandler.recording = RecordingMode::NORMAL; // as a launch begins one: the song records
		deluge::memory::noteRenderBlock(true);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		deluge::memory::noteRenderBlock(false);
		playbackHandler.recording = RecordingMode::OFF;
		expect(deluge::ui::scenes::spec::row_playing::player_of(*f.clip, *f.clip->getNoteRowForYNote(60)).ignore_note_ons_before()).to_equal(1U);
		deluge::channel::record_recording_changes(*f.song);
		expect(deluge::ui::scenes::spec::row_playing::player_of(*f.clip, *f.clip->getNoteRowForYNote(64)).ignore_note_ons_before()).to_equal(1U);
		fresh(*f.song);
	});

	it("lands an early note on a row no record holds at the drain, with no render write", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 48, 12);
		fresh(*f.song);
		NoteRow& row = *f.clip->getNoteRowForYNote(60);
		row.bindDocNoteRow(nullptr); // as between a row's insert and its bind
		auto& melodic = *static_cast<MelodicInstrument*>(f.clip->output);
		melodic.earlyNotes[60] = {.velocity = 90, .still_active = true};
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		const std::size_t before = row.notes().size();
		deluge::memory::noteRenderBlock(true);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		deluge::memory::noteRenderBlock(false);
		expect(row.notes().size()).to_equal(before);
		deluge::channel::record_recording_changes(*f.song);
		expect(row.notes().size()).to_equal(before + 1);
		expect(row.notes()[0].pos).to_equal(0);
		expect(row.notes()[0].velocity).to_equal(90);
		fresh(*f.song);
	});

	it("lands an early note on a kit row no record holds at the drain, with no render write", _ {
		spec::SongFixture f = spec::make_kit_song();
		(void)spec::add_drum<SoundDrum>(f);
		fresh(*f.song);
		expect(f.clip->noteRows.empty()).to_be_false();
		if (f.clip->noteRows.empty()) {
			return;
		}
		NoteRow& row = f.clip->noteRows[0];
		expect(row.drum).not_().to_be_null();
		row.bindDocNoteRow(nullptr); // as between a row's insert and its bind
		row.drum->earlyNoteVelocity = 90;
		row.drum->earlyNoteStillActive = true;
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		const std::size_t before = row.notes().size();
		f.song->live.rows.settle(*f.song); // the drum's row reaches the render with its pass's batch
		deluge::memory::noteRenderBlock(true);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		deluge::memory::noteRenderBlock(false);
		expect(row.notes().size()).to_equal(before);
		deluge::channel::record_recording_changes(*f.song);
		expect(f.clip->noteRows[0].notes().size()).to_equal(before + 1);
		fresh(*f.song);
	});

	it("lands a take's early note on a kit row the render plays as published in its drum's row", _ {
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		fresh(*f.song);
		f.song->live.rows.settle(*f.song); // the drum's row reaches the render, its player holding its record
		drum->earlyNoteVelocity = 90;
		drum->earlyNoteStillActive = true;
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		const std::size_t before = f.clip->noteRows[0].notes().size();
		const uint32_t writes = deluge::render_record_writes();
		deluge::memory::noteRenderBlock(true);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		deluge::memory::noteRenderBlock(false);
		expect(deluge::render_record_writes()).to_equal(writes);
		deluge::channel::record_recording_changes(*f.song);
		const NoteRow& row = *f.clip->getNoteRowForDrum(drum);
		expect(row.notes().size()).to_equal(before + 1);
		expect(row.notes()[0].velocity).to_equal(90);
		fresh(*f.song);
	});

	it("drops an early kit note whose drum's row went before the drain, breaking no history", _ {
		spec::SongFixture f = spec::make_kit_song();
		(void)spec::add_drum<SoundDrum>(f);
		fresh(*f.song);
		NoteRow& row = f.clip->noteRows[0];
		row.bindDocNoteRow(nullptr); // as between a row's insert and its bind: the note waits on its drum's row
		row.drum->earlyNoteVelocity = 90;
		row.drum->earlyNoteStillActive = true;
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		f.song->live.rows.settle(*f.song);
		deluge::memory::noteRenderBlock(true);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		deluge::memory::noteRenderBlock(false);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			const AudioExcludedSection held;
			f.clip->deleteNoteRow(stack, 0);
		}
		deluge::channel::record_recording_changes(*f.song);
		expect(actionLogger.history_broken()).to_be_false();
		fresh(*f.song);
	});

	it("counts a report the full table cannot hold, and the render writes nothing instead", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 48, 12);
		fresh(*f.song);
		const int32_t length = f.clip->loopLength();
		const uint32_t lost = deluge::channel::recording_changes_lost();
		for (std::size_t n = 0; n < deluge::channel::kRecordingChanges; n++) {
			deluge::channel::note_recording_change({.kind = Kind::TAKE_FINISHED, .clip = id_of(*f.clip)});
		}
		expect(deluge::channel::recording_changes_lost()).to_equal(lost);
		const uint32_t writes = deluge::render_record_writes();
		render_extend(*f.clip, length * 2);
		expect(deluge::channel::recording_changes_lost()).to_equal(lost + 1);
		expect(deluge::render_record_writes()).to_equal(writes);
		deluge::channel::record_recording_changes(*f.song);
		expect(actionLogger.history_broken()).to_be_true();
		expect(f.clip->loopLength()).to_equal(length * 2); // the finishes land the length the lost extend reached
		fresh(*f.song);
	});

	it("drains on after a change that throws, breaking the history once", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		const int32_t length = f.clip->loopLength();
		render_extend(*f.clip, length * 2);
		deluge::channel::throw_at_next_change_for_test();
		deluge::channel::record_take(*f.song);
		expect(actionLogger.history_broken()).to_be_true();
		render_extend(*f.clip, length * 3);
		deluge::channel::record_take(*f.song);
		expect(f.clip->loopLength()).to_equal(length * 3);
		fresh(*f.song);
	});

	it("keeps one report of a clip's extends, its newest length", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		const int32_t length = f.clip->loopLength();
		const uint32_t lost = deluge::channel::recording_changes_lost();
		for (int32_t n = 2; n < static_cast<int32_t>(2 * deluge::channel::kRecordingChanges); n++) {
			render_extend(*f.clip, length * n);
		}
		expect(deluge::channel::recording_changes_lost()).to_equal(lost);
		deluge::channel::record_recording_changes(*f.song);
		expect(f.clip->loopLength()).to_equal(length * static_cast<int32_t>(2 * deluge::channel::kRecordingChanges - 1));
		expect(actionLogger.history_broken()).to_be_false();
		fresh(*f.song);
	});

	it("keeps room for a take's finish when early notes fill the table", _ {
		spec::SongFixture f = spec::make_synth_song();
		const int32_t length = f.clip->loopLength();
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, length, 12); // past the end: the finish trims it
		fresh(*f.song);
		const uint32_t lost = deluge::channel::recording_changes_lost();
		for (std::size_t n = 0; n < deluge::channel::kRecordingChanges; n++) {
			deluge::channel::note_recording_change({.kind = Kind::NOTE_ADDED, .clip = id_of(*f.clip), .row = row_address(f, 60).row, .after = note_of(0, 1)});
		}
		deluge::channel::note_recording_change({.kind = Kind::TAKE_FINISHED, .clip = id_of(*f.clip)});
		expect(deluge::channel::recording_changes_lost()).to_equal(lost + deluge::channel::kKeptRoom);
		deluge::channel::record_recording_changes(*f.song);
		expect(notes_at(f, 60)).to_equal(1UZ);
		fresh(*f.song);
	});

	it("lands the render's length at a finish whose extend was lost", _ {
		spec::SongFixture f = spec::make_synth_song();
		const int32_t length = f.clip->loopLength();
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, length + 24, 12); // recorded past the record's length, inside the render's
		fresh(*f.song);
		deluge::memory::noteRenderBlock(true);
		f.clip->extend_playback(length * 2); // its report lost
		deluge::memory::noteRenderBlock(false);
		deluge::channel::note_recording_change({.kind = Kind::TAKE_FINISHED, .clip = id_of(*f.clip)});
		deluge::channel::record_recording_changes(*f.song);
		expect(f.clip->loopLength()).to_equal(length * 2);
		expect(notes_at(f, 60)).to_equal(2UZ);
		expect(render_length(*f.clip)).to_equal(length * 2); // the take of the landed length's view
		expect(f.clip->playback_length()).to_equal(0);
		fresh(*f.song);
	});

	it("plays the record's length again when an aborted take's reports are forgotten", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		const int32_t length = f.clip->loopLength();
		render_extend(*f.clip, length * 2);
		deluge::channel::forget_recording_changes(id_of(*f.clip));
		expect(render_length(*f.clip)).to_equal(length);
		fresh(*f.song);
	});

	it("lands a finish made on the interaction tier at once, before a later length write", _ {
		spec::SongFixture f = spec::make_synth_song();
		const int32_t length = f.clip->loopLength();
		fresh(*f.song);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		expect(spec::record_live_note(*f.song, *f.clip, 60, 0)).not_().to_equal(0);
		static_cast<void>(spec::record_live_note(*f.song, *f.clip, 60, length)); // quantized to the end
		f.clip->finishLinearRecording(stack, nullptr, 0); // a tempoless finish, off the render
		expect(notes_at(f, 60)).to_equal(1UZ);
		f.clip->setLoopLength(length * 2); // the tempoless length, before any drain
		deluge::channel::record_recording_changes(*f.song);
		expect(notes_at(f, 60)).to_equal(1UZ);
		fresh(*f.song);
	});

	it("finishes a session take through a launch, the render writing no note row, only the overdub's copied basics", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const int32_t length = f.clip->loopLength();
		fresh(*f.song);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		expect(spec::record_live_note(*f.song, *f.clip, 60, 0)).not_().to_equal(0);
		static_cast<void>(spec::record_live_note(*f.song, *f.clip, 60, length)); // quantized to the end
		ClipArray& clips = f.song->live.clips.session_clips;
		Clip* overdub = f.song->createPendingNextOverdubBelowClip(f.clip, clips.getIndexForClip(f.clip), OverDubType::ContinuousLayering);
		expect(overdub).not_().to_be_null();
		f.clip->armState = ArmState::ON_NORMAL;
		f.clip->lastProcessedPos = length;
		const uint32_t rows = deluge::render_model_writes(deluge::ModelWriteSite::NOTE_ROW);
		const uint32_t basics = deluge::render_model_writes(deluge::ModelWriteSite::CLIP_BASICS);
		deluge::memory::noteRenderBlock(true);
		::session.doLaunch(false); // the take ends, the overdub begins
		deluge::memory::noteRenderBlock(false);
		expect(deluge::render_model_writes(deluge::ModelWriteSite::NOTE_ROW)).to_equal(rows);
		expect(deluge::render_model_writes(deluge::ModelWriteSite::CLIP_BASICS)).to_equal(basics + 1); // the overdub's, which no step holds
		expect(notes_at(f, 60)).to_equal(2UZ);
		deluge::channel::record_take(*f.song);
		expect(notes_at(f, 60)).to_equal(1UZ);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("skips the reports of a clip that went", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 48, 12);
		fresh(*f.song);
		const ClipId id = id_of(*f.clip);
		render_extend(*f.clip, f.clip->loopLength() * 2);
		deluge::channel::note_recording_change({.kind = Kind::NOTE_ADDED, .clip = id, .row = row_address(f, 60).row, .row_defaults = true, .after = note_of(0, 1)});
		deluge::channel::note_recording_change({.kind = Kind::NOTE_DEFERRED, .clip = id, .y = 64, .record = true, .row_defaults = true, .after = note_of(0, 1)});
		ClipArray& clips = f.song->live.clips.session_clips;
		clips.erase(clips.begin() + clips.getIndexForClip(f.clip));
		f.song->deleteClipObject(f.clip, false, InstrumentRemoval::NONE);
		deluge::channel::record_recording_changes(*f.song);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		expect(actionLogger.history_broken()).to_be_false();
		fresh(*f.song);
	});

	it("finishes a take on the render with no record write, its trim, move-out and lengthen landing at the drain in the take's step", _ {
		spec::SongFixture f = spec::make_synth_song();
		const int32_t length = f.clip->loopLength();
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 64, 0, 12);
		fresh(*f.song);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		expect(spec::record_live_note(*f.song, *f.clip, 60, length - 24)).not_().to_equal(0);
		static_cast<void>(spec::record_live_note(*f.song, *f.clip, 64, length)); // quantized to the end: no distance
		expect(notes_at(f, 64)).to_equal(2UZ);
		ClipArray& clips = f.song->live.clips.session_clips;
		auto* next = static_cast<InstrumentClip*>(f.song->createPendingNextOverdubBelowClip(f.clip, clips.getIndexForClip(f.clip), OverDubType::ContinuousLayering));
		expect(next).not_().to_be_null();
		if (next == nullptr) {
			return;
		}
		auto& melodic = *static_cast<MelodicInstrument*>(f.clip->output);
		melodic.notesAuditioned[60] = {.velocity = 90, .still_active = true}; // held as the take ends
		const uint32_t writes = deluge::render_record_writes();
		deluge::memory::noteRenderBlock(true);
		f.clip->finishLinearRecording(stack, next, 0);
		deluge::memory::noteRenderBlock(false);
		melodic.notesAuditioned.erase(60); // let go before the drain: the finish saw it held
		expect(deluge::render_record_writes()).to_equal(writes);
		expect(notes_at(f, 64)).to_equal(2UZ);
		deluge::channel::record_recording_changes(*f.song);
		expect(notes_at(f, 64)).to_equal(1UZ);
		expect(f.clip->getNoteRowForYNote(60)->notes()[1].length).to_equal(24);
		NoteRow* moved = next->getNoteRowForYNote(64);
		expect(moved != nullptr ? moved->notes().size() : 0UZ).to_equal(1UZ);
		expect(moved != nullptr ? deluge::ui::scenes::spec::row_playing::player_of(*next, *moved).ignore_note_ons_before() : 0U)
		    .to_equal(1U); // it sounds on from the take
		const Action* take = actionLogger.firstAction[BEFORE];
		expect(take != nullptr ? take->nextAction : nullptr).to_be_null();
		expect(records_in_newest_step()).to_equal(pairs_in(take).size());
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(notes_at(f, 60)).to_equal(1UZ);
		expect(notes_at(f, 64)).to_equal(1UZ);
		expect(moved != nullptr ? moved->notes().size() : 0UZ).to_equal(1UZ); // the overdub's start undoes it
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(f.clip->getNoteRowForYNote(60)->notes()[1].length).to_equal(24);
		expect(notes_at(f, 64)).to_equal(1UZ);
		fresh(*f.song);
	});

	it("reports an arrangement take's finish, and the drain finishes its notes with no undo", _ {
		spec::SongFixture f = spec::make_synth_song();
		const int32_t length = f.clip->loopLength();
		spec::add_note(f.clip, 60, 0, 12);
		fresh(*f.song);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		playbackHandler.recording = RecordingMode::ARRANGEMENT;
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		expect(spec::record_live_note(*f.song, *f.clip, 60, length - 24)).not_().to_equal(0);
		const int32_t recorded = f.clip->getNoteRowForYNote(60)->notes()[1].length;
		auto& melodic = *static_cast<MelodicInstrument*>(f.clip->output);
		melodic.notesAuditioned[60] = {.velocity = 90, .still_active = true}; // held as the take ends
		Action* const newest = actionLogger.firstAction[BEFORE];
		const uint32_t writes = deluge_render_note_row_writes();
		deluge::memory::noteRenderBlock(true);
		f.clip->finishLinearRecording(stack, nullptr, 0);
		deluge::memory::noteRenderBlock(false);
		melodic.notesAuditioned.erase(60);
		expect(deluge_render_note_row_writes()).to_equal(writes);
		expect(f.clip->getNoteRowForYNote(60)->notes()[1].length).to_equal(recorded);
		deluge::channel::record_recording_changes(*f.song);
		playbackHandler.recording = RecordingMode::OFF;
		expect(f.clip->getNoteRowForYNote(60)->notes()[1].length).to_equal(24);
		expect(actionLogger.firstAction[BEFORE]).to_equal(newest); // the arrangement's takes record no undo
		fresh(*f.song);
	});

	it("reports an arrangement take's end, and the drain quantizes it", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		expect(begin_arrangement_take(f, 3072, stack)).to_equal(0);
		Output& output = *f.clip->output;
		const uint32_t writes = deluge_render_note_row_writes();
		deluge::memory::noteRenderBlock(true);
		output.endAnyArrangementRecording(f.song, 950, 0);
		deluge::memory::noteRenderBlock(false);
		expect(deluge_render_note_row_writes()).to_equal(writes);
		expect(f.clip->loopLength()).to_equal(3072);
		expect(notes_at(f, 60)).to_equal(2UZ);
		const std::optional<deluge::channel::OpenTakeInstance> open = deluge::channel::open_take_instance(output);
		expect(open.has_value()).to_be_true();
		expect(open ? open->length : 0).to_equal(3072);
		deluge::channel::record_recording_changes(*f.song);
		expect(f.clip->loopLength()).to_equal(960);
		expect(notes_at(f, 60)).to_equal(1UZ); // the note past the end trimmed
		expect(deluge::channel::open_take_instance(output).has_value()).to_be_false();
		end_arrangement_take(f);
		const deluge::model::InstanceList instances = deluge::model::instances_of(*f.song, output);
		expect(instances.size()).to_equal(1);
		expect(instances.size() == 1 ? instances[0].length : 0).to_equal(960);
		fresh(*f.song);
	});

	it("chooses the longer length when a held note runs past the quantized end", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		expect(begin_arrangement_take(f, 3072, stack, false)).to_equal(0);
		expect(spec::record_live_note(*f.song, *f.clip, 64, 900)).not_().to_equal(0);
		auto& melodic = *static_cast<MelodicInstrument*>(f.clip->output);
		melodic.notesAuditioned[64] = {.velocity = 90, .still_active = true}; // held as the take ends
		deluge::memory::noteRenderBlock(true);
		f.clip->output->endAnyArrangementRecording(f.song, 1000, 0);
		deluge::memory::noteRenderBlock(false);
		melodic.notesAuditioned.erase(64);
		deluge::channel::record_recording_changes(*f.song);
		expect(f.clip->loopLength()).to_equal(1056); // the later square: the lengthened note runs past 960
		end_arrangement_take(f);
		fresh(*f.song);
	});

	it("lands an arrangement end reached off the render at once", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		expect(begin_arrangement_take(f, 3072, stack)).to_equal(0);
		f.clip->output->endAnyArrangementRecording(f.song, 950, 0); // a stop, on the interaction tier
		expect(f.clip->loopLength()).to_equal(960);
		expect(notes_at(f, 60)).to_equal(1UZ);
		expect(deluge::channel::open_take_instance(*f.clip->output).has_value()).to_be_false();
		end_arrangement_take(f);
		fresh(*f.song);
	});

	it("keeps the take's instance copy until its end lands", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		expect(begin_arrangement_take(f, 3072, stack)).to_equal(0);
		Output& output = *f.clip->output;
		deluge::memory::noteRenderBlock(true);
		output.endAnyArrangementRecording(f.song, 950, 0);
		deluge::memory::noteRenderBlock(false);
		playbackHandler.recording = RecordingMode::OFF; // a stop before the drain: the job's commit ends the copies
		deluge::modulation::commitBeforeJob(*f.song);
		const deluge::model::InstanceList instances = deluge::model::instances_of(*f.song, output);
		expect(instances.size()).to_equal(1);
		expect(instances.size() == 1 ? instances[0].length : 0).to_equal(960);
		end_arrangement_take(f);
		fresh(*f.song);
	});

	it("quantizes an audio take's end at the drain", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		fresh(*f.song);
		expect(begin_take_of(*f.song, *f.clip, 3072)).to_equal(0);
		deluge::memory::noteRenderBlock(true);
		f.output->endAnyArrangementRecording(f.song, 950, 0);
		deluge::memory::noteRenderBlock(false);
		expect(f.clip->loopLength()).to_equal(3072);
		deluge::channel::record_recording_changes(*f.song);
		expect(f.clip->loopLength()).to_equal(960);
		end_take_on(*f.song, *f.output);
		fresh(*f.song);
	});

	it("lands the ends of two outputs ended together", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto* audio = spec::detail::place<AudioClip>(*f.song);
		audio->paramManager.setupUnpatched();
		deluge::model::initGlobalParams(&audio->paramManager);
		(void)f.song->live.clips.session_clips.insertClipAt(audio, 1);
		AudioOutput* audio_output = f.song->createNewAudioOutput();
		audio->output = audio_output;
		deluge::model::clip_writes::adopt_all(*f.song);
		deluge::bridge::refresh_topology(*f.song);
		fresh(*f.song);
		spec::add_note(f.clip, 60, 0, 12);
		expect(begin_take_of(*f.song, *f.clip, 3072)).to_equal(0);
		expect(begin_take_of(*f.song, *audio, 3072)).to_equal(0);
		deluge::memory::noteRenderBlock(true);
		f.clip->output->endAnyArrangementRecording(f.song, 950, 0);
		audio_output->endAnyArrangementRecording(f.song, 1300, 0);
		deluge::memory::noteRenderBlock(false);
		deluge::channel::record_recording_changes(*f.song);
		expect(f.clip->loopLength()).to_equal(960);
		expect(audio->loopLength()).to_equal(1344);
		end_take_on(*f.song, *f.clip->output);
		end_take_on(*f.song, *audio_output);
		fresh(*f.song);
	});

	it("lengthens a held note to the end at the drain, and the next clip does not play it again", _ {
		spec::SongFixture f = spec::make_synth_song();
		const int32_t length = f.clip->loopLength();
		fresh(*f.song);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		expect(f.clip->beginLinearRecording(stack, 0)).to_equal(Error::NONE);
		expect(spec::record_live_note(*f.song, *f.clip, 60, length - 12)).not_().to_equal(0);
		ClipArray& clips = f.song->live.clips.session_clips;
		auto* next = static_cast<InstrumentClip*>(f.song->createPendingNextOverdubBelowClip(f.clip, clips.getIndexForClip(f.clip), OverDubType::ContinuousLayering));
		expect(next).not_().to_be_null();
		if (next == nullptr) {
			return;
		}
		auto& melodic = *static_cast<MelodicInstrument*>(f.clip->output);
		melodic.notesAuditioned[60] = {.velocity = 90, .still_active = true};
		deluge::memory::noteRenderBlock(true);
		f.clip->finishLinearRecording(stack, next, 0);
		deluge::memory::noteRenderBlock(false);
		deluge::channel::record_recording_changes(*f.song);
		melodic.notesAuditioned.erase(60);
		expect(f.clip->getNoteRowForYNote(60)->notes()[0].length).to_equal(12);
		NoteRow* in_next = next->getNoteRowForYNote(60);
		expect(in_next != nullptr ? in_next->notes().size() : 0UZ).to_equal(0UZ);
		fresh(*f.song);
	});

	it("lands every finish of one block", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_session_synth(f, "1");
		spec::add_session_synth(f, "2");
		const int32_t length = f.clip->loopLength();
		ClipArray& clips = f.song->live.clips.session_clips;
		std::vector<InstrumentClip*> takes;
		for (Clip* clip : clips) {
			auto* take = static_cast<InstrumentClip*>(clip);
			take->setLoopLength(length);
			spec::add_note(take, 60, 0, 12);
			spec::add_note(take, 60, length, 12); // past the end: the finish trims it
			takes.push_back(take);
		}
		fresh(*f.song);
		expect(takes.size()).to_equal(3UZ);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		for (InstrumentClip* take : takes) {
			expect(take->beginLinearRecording(setupModelStackWithTimelineCounter(memory, f.song, take), 0)).to_equal(Error::NONE);
		}
		deluge::memory::noteRenderBlock(true);
		for (InstrumentClip* take : takes) {
			take->finishLinearRecording(setupModelStackWithTimelineCounter(memory, f.song, take), nullptr, 0);
		}
		deluge::memory::noteRenderBlock(false);
		deluge::channel::record_recording_changes(*f.song);
		for (InstrumentClip* take : takes) {
			expect(take->getNoteRowForYNote(60)->notes().size()).to_equal(1UZ);
		}
		expect(pairs_count<deluge::project::NoteRowRecords>(actionLogger.firstAction[BEFORE])).to_equal(3UZ);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		for (InstrumentClip* take : takes) {
			expect(take->getNoteRowForYNote(60)->notes().size()).to_equal(2UZ);
		}
		fresh(*f.song);
	});

	it("makes the row a struck note waited for, adds the note and records the add", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		expect(f.clip->getNoteRowForYNote(70)).to_be_null();
		deluge::channel::note_recording_change({.kind = Kind::NOTE_DEFERRED,
		                                        .clip = id_of(*f.clip),
		                                        .y = 70,
		                                        .record = true,
		                                        .row_defaults = true,
		                                        .after = note_of(0, 1)});
		deluge::channel::record_recording_changes(*f.song);
		expect(notes_at(f, 70)).to_equal(std::size_t{1});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(notes_at(f, 70)).to_equal(std::size_t{0});
		expect(f.clip->getNoteRowForYNote(70)).not_().to_be_null(); // a row a note made is kept
		fresh(*f.song);
	});

	it("adds a moved note it does not record: the overdub's own start undoes it", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		deluge::channel::note_recording_change(
		    {.kind = Kind::NOTE_DEFERRED, .clip = id_of(*f.clip), .y = 70, .record = false, .after = note_of(0, 12)});
		deluge::channel::record_recording_changes(*f.song);
		expect(notes_at(f, 70)).to_equal(std::size_t{1});
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		fresh(*f.song);
	});

	it("records a change into the step of the pass it was noted in, though the next pass has begun", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 48, 12);
		fresh(*f.song);
		deluge::edits::Context ctx{*f.song, f.song->project};
		const auto record_note = [&](int32_t pos) { return spec::record_live_note(*f.song, *f.clip, 60, pos); };
		expect(record_note(0)).not_().to_equal(0); // the take's step
		const Action* take = actionLogger.firstAction[BEFORE];
		const int32_t length = f.clip->loopLength();
		render_extend(*f.clip, length * 2);
		deluge::playback::begin_pass(); // a launch's step end, before the drain
		expect(record_note(24)).not_().to_equal(0); // the next pass's
		const Action* next_pass = actionLogger.firstAction[BEFORE];
		deluge::channel::record_recording_changes(*f.song);
		expect(next_pass).not_().to_equal(take);
		expect(actionLogger.firstAction[BEFORE]).to_equal(next_pass);
		expect(next_pass != nullptr ? next_pass->nextAction : nullptr).to_equal(take);
		expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		expect(f.clip->loopLength()).to_equal(length * 2);
		expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		expect(f.clip->loopLength()).to_equal(length);
		fresh(*f.song);
	});

	it("records one drain's passes in order: an earlier pass's start before a later pass's change", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		deluge::channel::note_recording_start(*f.clip, deluge::channel::RecordingStart::CLIP);
		deluge::playback::begin_pass(); // the next pass, before the drain
		const int32_t length = f.clip->loopLength();
		render_extend(*f.clip, length * 2);
		deluge::channel::record_take(*f.song);
		Action* const newest = actionLogger.firstAction[BEFORE];
		expect(newest).not_().to_be_null();
		expect(newest != nullptr && newest->owner
		           ? std::to_underlying(std::get<deluge::playback::RecordingPass>(*newest->owner))
		           : uint32_t{0})
		    .to_equal(std::to_underlying(deluge::playback::current_pass()));
		const Action* older = newest != nullptr ? newest->nextAction : nullptr;
		expect(older).not_().to_be_null();
		if (older != nullptr) {
			expect(older->sole_take_of(id_of(*f.clip))).not_().to_be_null();
		}
		fresh(*f.song);
	});

	it("records an overdub's start and clip into its pass's step, behind a newer step", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		const auto record_note = [&](int32_t pos) { return spec::record_live_note(*f.song, *f.clip, 60, pos); };
		const RecordingPass first = deluge::playback::current_pass();
		Action* const first_step = actionLogger.step_for(ActionType::RECORD, StepOwner{first});
		expect(record_note(24)).not_().to_equal(0); // the pass recorded something before the drain
		deluge::channel::record_recording_changes(*f.song);
		deluge::channel::note_recording_start(*f.clip, deluge::channel::RecordingStart::OVERDUB);
		deluge::playback::begin_pass();
		expect(record_note(36)).not_().to_equal(0); // the next pass's
		deluge::channel::record_take(*f.song);
		const Action* const newest = actionLogger.firstAction[BEFORE];
		expect(newest).not_().to_equal(static_cast<const Action*>(first_step));
		expect(newest != nullptr ? newest->nextAction : nullptr).to_equal(static_cast<const Action*>(first_step));
		if (first_step != nullptr) {
			expect(deluge::edits::take_pair_of(*first_step, TakeKey{.kind = TakeKind::Overdub, .clip = id_of(*f.clip)}))
			    .not_()
			    .to_be_null();
		}
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.song->project.clip_places.holds(id_of(*f.clip))).to_be_false(); // the overdub's listing went back
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(f.song->project.clip_places.holds(id_of(*f.clip))).to_be_true();
		fresh(*f.song);
	});

	it("holds a take's start as its pass's take record alone", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		deluge::channel::note_recording_start(*f.clip, deluge::channel::RecordingStart::CLIP);
		deluge::channel::record_take(*f.song);
		const Action* const step = actionLogger.firstAction[BEFORE];
		expect(step).not_().to_be_null();
		if (step != nullptr) {
			expect(step->sole_take_of(id_of(*f.clip))).not_().to_be_null();
		}
		fresh(*f.song);
	});

	it("keeps an overdub's step's clip scroll before it at the start, and after it as the take leaves the view", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.song->persistentView.xScroll[NAVIGATION_CLIP] = 96;
		deluge::channel::note_recording_start(*f.clip, deluge::channel::RecordingStart::OVERDUB);
		deluge::channel::record_take(*f.song);
		const Action* step = actionLogger.firstAction[BEFORE];
		const deluge::gui::ui::UndoView* const view = step != nullptr ? deluge::gui::ui::undo_view(*step) : nullptr;
		expect(view).not_().to_be_null();
		if (view != nullptr) {
			expect(view->clip_x_scroll[BEFORE]).to_equal(0);
			expect(view->clip_x_scroll[AFTER]).to_equal(96);
		}
		f.song->persistentView.xScroll[NAVIGATION_CLIP] = 0;
		fresh(*f.song);
	});

	it("skips a change to a clip that has gone, without breaking the history", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		deluge::channel::note_recording_change({.kind = Kind::CLIP_EXTENDED, .clip = ClipId{9999}, .new_length = 96});
		deluge::channel::record_recording_changes(*f.song);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		expect(actionLogger.history_broken()).to_be_false();
		fresh(*f.song);
	});

	it("forgets an aborted take's changes", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		deluge::channel::note_recording_change(
		    {.kind = Kind::CLIP_EXTENDED, .clip = id_of(*f.clip), .new_length = 96});
		deluge::channel::forget_recording_changes(id_of(*f.clip));
		deluge::channel::record_recording_changes(*f.song);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		fresh(*f.song);
	});

	it("lands an extend noted while the arrangement records, recording nothing and without breaking the history", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		const int32_t length = f.clip->loopLength();
		playbackHandler.recording = RecordingMode::ARRANGEMENT;
		render_extend(*f.clip, length * 2);
		playbackHandler.recording = RecordingMode::OFF;
		deluge::channel::record_recording_changes(*f.song);
		expect(f.clip->loopLength()).to_equal(length * 2);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		expect(actionLogger.history_broken()).to_be_false();
		fresh(*f.song);
	});

	it("records a take's change with a menu up: a recording is no menu's edit", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		expect(deluge::ui::scenes::spec::open_menu_over_root()).to_be_true();
		render_extend(*f.clip, f.clip->loopLength() * 2);
		deluge::channel::record_recording_changes(*f.song);
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		expect(actionLogger.history_broken()).to_be_false();
		fresh(*f.song); // the menu goes with the UI stack the root view resets
	});

	it("records a change only into the song it was noted in: clip ids are each song's own", _ {
		spec::SongFixture first = spec::make_synth_song();
		fresh(*first.song);
		render_extend(*first.clip, first.clip->loopLength() * 2);
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		expect(id_of(*f.clip)).to_equal(id_of(*first.clip));
		deluge::channel::record_recording_changes(*f.song);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		deluge::channel::forget_recording_changes_of(*first.song);
		fresh(*f.song);
	});

	it("drops a step holding only an aborted take's start", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		deluge::channel::note_recording_start(*f.clip, deluge::channel::RecordingStart::CLIP);
		deluge::channel::record_take(*f.song);
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		deluge::channel::note_recording_change({.kind = Kind::TAKE_ABORTED, .clip = id_of(*f.clip)});
		deluge::channel::record_recording_changes(*f.song);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		fresh(*f.song);
	});

	it("writes no record when an audio take's finish is noted, and the drain writes it into the take's step", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		fresh(*f.song);
		seed_before(*f.clip);
		finish_take(*f.clip, kTake, 10, 5000, true, true);
		expect(sample_record(*f.clip)).to_equal(kBefore);
		deluge::channel::record_recording_changes(*f.song);
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		expect(sample_record(*f.clip))
		    .to_equal(SampleRecord{kTake, 10, 5000, kAudioClipDefaultAttackIfPreMargin, kTake});
		fresh(*f.song);
	});

	it("saves the sample before the take until the drain lands it", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		fresh(*f.song);
		seed_before(*f.clip);
		finish_take(*f.clip, kTake, 10, 5000, true, true);
		expect(spec::saved_json(*f.song).find(kTake)).to_equal(std::string::npos);
		deluge::channel::record_recording_changes(*f.song);
		expect(spec::saved_json(*f.song).find(kTake)).not_().to_equal(std::string::npos);
		fresh(*f.song);
	});

	it("restores the clip's sample, its start, end, attack and name when its take is undone", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		fresh(*f.song);
		seed_before(*f.clip);
		finish_take(*f.clip, kTake, 10, 5000, true, true);
		deluge::channel::record_recording_changes(*f.song);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(sample_record(*f.clip)).to_equal(kBefore);
		fresh(*f.song);
	});

	it("turns an undone take's clip off with its sample gone, and resumes it with its sample on redo", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		const spec::Resident take{kTake};
		fresh(*f.song);
		seed_before(*f.clip);
		f.clip->activeIfNoSolo = true;
		f.song->setCurrentClip(nullptr); // not the clip on screen, which an undo keeps on
		currentPlaybackMode = &::session;
		playbackHandler.setupPlaybackUsingInternalClock();
		finish_take(*f.clip, kTake, 0, 44100, false, true);
		deluge::channel::record_recording_changes(*f.song);
		Action* const step = actionLogger.firstAction[BEFORE];
		expect(step).not_().to_be_null();
		// The take's start in its step, as the drain records it
		if (step != nullptr && step->owner) {
			deluge::edits::Context ctx{*f.song, f.song->project};
			const RecordingPass pass = std::get<RecordingPass>(*step->owner);
			deluge::edits::MarkTake began{{.kind = TakeKind::Take, .clip = id_of(*f.clip)},
			                              TakeMark{.serial = std::to_underlying(pass)}};
			expect(deluge::edits::apply_in_pass(ctx, began, pass)).to_equal(deluge::Error::NONE);
		}
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(std::pair{f.song->isClipActive(f.clip), f.clip->sampleHolder.audioFile})
		    .to_equal(std::pair{false, static_cast<AudioFile*>(nullptr)});
		f.clip->doingLateStart = false;
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(f.clip->sampleHolder.audioFile).to_equal(static_cast<AudioFile*>(take.sample));
		expect(f.song->isClipActive(f.clip)).to_be_true();
		expect(f.clip->doingLateStart).to_be_true(); // it resumed: it was on when its sample came back
		playbackHandler.endPlayback();
		fresh(*f.song);
	});

	it("lands an unfinished auto-overdub's sample with no undo", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		fresh(*f.song);
		seed_before(*f.clip);
		finish_take(*f.clip, kTake, 10, 5000, false, false);
		deluge::channel::record_recording_changes(*f.song);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		expect(sample_record(*f.clip)).to_equal(SampleRecord{kTake, 10, 5000, 0, kTake});
		fresh(*f.song);
	});

	it("clears a sample in its caller's step, and its undo puts the path, end and name back", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		const spec::Resident take{kTake};
		fresh(*f.song);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh};
			f.clip->setSampleFilePath(kTake);
			f.clip->setSampleEndPos(5000);
			f.clip->setName("TAKE");
		}
		f.clip->sampleHolder.setAudioFile(take.sample);
		const std::optional<deluge::project::ClipAddress> address = deluge::bridge::clipAddressOf(*f.clip, *f.song);
		expect(address.has_value()).to_be_true();
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::ClearClip clear{address.value_or(deluge::project::ClipAddress{}), false, true};
		expect(deluge::edits::apply(ctx, clear, deluge::edits::StepOpening{.type = ActionType::CLIP_CLEAR, .addition = ActionAddition::NOT_ALLOWED}))
		    .to_equal(Error::NONE);
		expect(std::pair{f.clip->doc()->file_path, f.clip->name}).to_equal(std::pair{std::string{}, std::string{}});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(std::tuple{f.clip->doc()->file_path, f.clip->doc()->end_pos, f.clip->name})
		    .to_equal(std::tuple{std::string{kTake}, uint64_t{5000}, std::string{"TAKE"}});
		fresh(*f.song);
	});


	it("writes a take's next repeat before the render reaches its loop end", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, 100, 20);
		InstrumentClip* reference = reference_of(f);
		InstrumentClip* take = take_of(f);
		expect(reference).not_().to_be_null();
		expect(take).not_().to_be_null();
		if (reference != nullptr && take != nullptr) {
			append_as_before(f, *reference);
			deluge::channel::top_up_take_repeats(*f.song);
			expect(std::pair{row_notes(*take, 60), take->loopLength()})
			    .to_equal(std::pair{row_notes(*reference, 60), int32_t{192}});
			const uint32_t faults = deluge::render_note_row_faults();
			const uint32_t late = deluge::channel::take_repeats_late();
			render_loop_end(f, *take);
			expect(std::tuple{take->loopLength(), deluge::render_note_row_faults(), deluge::channel::take_repeats_late(),
			                  row_notes(*take, 60)})
			    .to_equal(std::tuple{int32_t{384}, faults, late, row_notes(*reference, 60)});
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("lands a source edit made before the loop end in that repeat", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 12);
		InstrumentClip* reference = reference_of(f);
		InstrumentClip* take = take_of(f);
		expect(reference).not_().to_be_null();
		expect(take).not_().to_be_null();
		if (reference != nullptr && take != nullptr) {
			deluge::channel::top_up_take_repeats(*f.song);
			spec::add_note(f.clip, 60, 50, 12); // the source edited during the repeat before
			deluge::channel::top_up_take_repeats(*f.song);
			append_as_before(f, *reference);
			expect(row_notes(*take, 60)).to_equal(row_notes(*reference, 60));
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("writes the repeat of a row with its own length", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, 40, 12);
		f.clip->getNoteRowForYNote(60)->setLoopLengthIfIndependent(96);
		InstrumentClip* take = take_of(f);
		expect(take).not_().to_be_null();
		if (take != nullptr) {
			deluge::channel::top_up_take_repeats(*f.song);
			NoteRow& row = *take->getNoteRowForYNote(60);
			expect(std::pair{row_notes(*take, 60), row.loopLengthIfIndependent()})
			    .to_equal(std::pair{RowNotes{{0, 12, 64}, {40, 12, 64}, {96, 12, 64}, {136, 12, 64}}, int32_t{96}});
			const uint32_t faults = deluge::render_note_row_faults();
			const uint32_t lengths = deluge::render_model_writes(deluge::ModelWriteSite::ROW_LENGTH);
			const uint32_t late = deluge::channel::take_repeats_late();
			row.setMuted(true); // the loop end only: no note sounds
			f.song->live.rows.settle(*f.song); // the mute as the render plays it
			grow_at_loop_end(f, *take, 96);
			expect(std::tuple{row.loopLengthIfIndependent(), row.playback_length(), deluge::render_note_row_faults(),
			                  deluge::render_model_writes(deluge::ModelWriteSite::ROW_LENGTH),
			                  deluge::channel::take_repeats_late()})
			    .to_equal(std::tuple{int32_t{96}, int32_t{192}, faults, lengths, late});
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("lands a take row's grown length at the next drain, the render playing it until it takes the record", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 12);
		f.clip->getNoteRowForYNote(60)->setLoopLengthIfIndependent(96);
		InstrumentClip* take = take_of(f);
		expect(take).not_().to_be_null();
		if (take != nullptr) {
			deluge::channel::top_up_take_repeats(*f.song);
			NoteRow& row = *take->getNoteRowForYNote(60);
			row.setMuted(true); // the loop end only: no note sounds
			f.song->live.rows.settle(*f.song);
			grow_at_loop_end(f, *take, 96);
			deluge::channel::top_up_take_repeats(*f.song); // the drain
			const std::pair landed{row.loopLengthIfIndependent(), row.playback_length()};
			f.song->live.rows.settle(*f.song); // the pass's batch, taken
			expect(std::tuple{landed, row.playback_length(), row.played_loop_length()})
			    .to_equal(std::tuple{std::pair{int32_t{192}, int32_t{192}}, int32_t{0}, int32_t{192}});
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("grows a take row by its source's published length", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 12);
		NoteRow* source = f.clip->getNoteRowForYNote(60);
		source->setLoopLengthIfIndependent(96);
		InstrumentClip* take = take_of(f);
		expect(take).not_().to_be_null();
		if (take != nullptr) {
			deluge::channel::top_up_take_repeats(*f.song);
			NoteRow& row = *take->getNoteRowForYNote(60);
			row.setMuted(true); // the loop end only: no note sounds
			source->setLoopLengthIfIndependent(48); // the source's edit, published at the pass's end
			f.song->live.rows.settle(*f.song);
			grow_at_loop_end(f, *take, 96);
			expect(row.playback_length()).to_equal(int32_t{144});
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("lands a take row's grown length when its take stops recording before a drain", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 12);
		f.clip->getNoteRowForYNote(60)->setLoopLengthIfIndependent(96);
		InstrumentClip* take = take_of(f);
		expect(take).not_().to_be_null();
		if (take != nullptr) {
			deluge::channel::top_up_take_repeats(*f.song);
			NoteRow& row = *take->getNoteRowForYNote(60);
			row.setMuted(true); // the loop end only: no note sounds
			f.song->live.rows.settle(*f.song);
			grow_at_loop_end(f, *take, 96);
			take->beingRecordedFromClip = nullptr; // its source stopped; the arrangement still records
			deluge::channel::top_up_take_repeats(*f.song);
			expect(row.loopLengthIfIndependent()).to_equal(int32_t{192});
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("plays a take row's grown length until the render takes an edit of its length", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 12);
		f.clip->getNoteRowForYNote(60)->setLoopLengthIfIndependent(96);
		InstrumentClip* take = take_of(f);
		expect(take).not_().to_be_null();
		if (take != nullptr) {
			deluge::channel::top_up_take_repeats(*f.song);
			NoteRow& row = *take->getNoteRowForYNote(60);
			row.setMuted(true); // the loop end only: no note sounds
			f.song->live.rows.settle(*f.song);
			grow_at_loop_end(f, *take, 96);
			row.setLoopLengthIfIndependent(48); // shorter than it grew to
			const int32_t before_take = row.played_loop_length();
			f.song->live.rows.settle(*f.song);
			expect(std::tuple{before_take, row.played_loop_length(), row.playback_length()})
			    .to_equal(std::tuple{int32_t{192}, int32_t{48}, int32_t{0}});
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("lands a take row's grown length as its take's repeats are taken back at its end", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 12);
		f.clip->getNoteRowForYNote(60)->setLoopLengthIfIndependent(96);
		InstrumentClip* take = take_of(f);
		expect(take).not_().to_be_null();
		if (take != nullptr) {
			deluge::channel::top_up_take_repeats(*f.song);
			NoteRow& row = *take->getNoteRowForYNote(60);
			row.setMuted(true); // the loop end only: no note sounds
			f.song->live.rows.settle(*f.song);
			grow_at_loop_end(f, *take, 96);
			deluge::channel::take_back_repeats(*take);
			expect(row.loopLengthIfIndependent()).to_equal(int32_t{192});
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("cuts a pingpong repeat's wrapped note, and takes the cut back", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		f.clip->sequenceDirectionMode = SequenceDirection::PINGPONG;
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, 180, 30);
		InstrumentClip* reference = reference_of(f);
		InstrumentClip* take = take_of(f);
		expect(reference).not_().to_be_null();
		expect(take).not_().to_be_null();
		if (reference != nullptr && take != nullptr) {
			const RowNotes before = row_notes(*take, 60);
			append_as_before(f, *reference);
			deluge::channel::top_up_take_repeats(*f.song);
			expect(row_notes(*take, 60)).to_equal(row_notes(*reference, 60));
			deluge::channel::take_back_repeats(*take);
			expect(row_notes(*take, 60)).to_equal(before);
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("appends a pingpong repeat whose last note wraps in position order", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		f.clip->sequenceDirectionMode = SequenceDirection::PINGPONG;
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, 180, 30);
		InstrumentClip* reference = reference_of(f);
		expect(reference).not_().to_be_null();
		if (reference != nullptr) {
			append_as_before(f, *reference);
			expect(row_positions(*reference, 60)).to_equal(std::vector<int32_t>{0, 180, 366, 372});
		}
		fresh(*f.song);
	});

	it("appends a reversed repeat whose last note wraps in position order", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		f.clip->sequenceDirectionMode = SequenceDirection::REVERSE;
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, 180, 30);
		InstrumentClip* reference = reference_of(f);
		expect(reference).not_().to_be_null();
		if (reference != nullptr) {
			append_as_before(f, *reference);
			std::vector<int32_t> positions = row_positions(*reference, 60);
			std::vector<int32_t> sorted = positions;
			std::ranges::sort(sorted);
			expect(positions).to_equal(sorted);
		}
		fresh(*f.song);
	});

	it("grows a drone over the repeat, and takes the growth back", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 192);
		InstrumentClip* take = take_of(f);
		expect(take).not_().to_be_null();
		if (take != nullptr) {
			deluge::channel::top_up_take_repeats(*f.song);
			const RowNotes grown = row_notes(*take, 60);
			deluge::channel::take_back_repeats(*take);
			expect(std::pair{grown, row_notes(*take, 60)})
			    .to_equal(std::pair{RowNotes{{0, 384, 64}}, RowNotes{{0, 192, 64}}});
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("takes the repeat back before the end quantizes", _ {
		expect(ended_pingpong_take(true)).to_equal(ended_pingpong_take(false));
	});

	it("takes back the repeat of a take that stopped recording", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 12);
		InstrumentClip* take = take_of(f);
		expect(take).not_().to_be_null();
		if (take != nullptr) {
			const RowNotes before = row_notes(*take, 60);
			deluge::channel::top_up_take_repeats(*f.song);
			take->beingRecordedFromClip = nullptr; // its source stopped; the arrangement still records
			deluge::channel::top_up_take_repeats(*f.song);
			expect(row_notes(*take, 60)).to_equal(before);
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("counts a late repeat and writes nothing", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 12);
		InstrumentClip* take = take_of(f);
		expect(take).not_().to_be_null();
		if (take != nullptr) {
			const RowNotes before = row_notes(*take, 60);
			const uint32_t faults = deluge::render_note_row_faults();
			const uint32_t late = deluge::channel::take_repeats_late();
			render_loop_end(f, *take); // no drain since the take began
			expect(std::tuple{take->loopLength(), deluge::render_note_row_faults(), deluge::channel::take_repeats_late(),
			                  row_notes(*take, 60)})
			    .to_equal(std::tuple{int32_t{384}, faults, late + 1, before});
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("plays a take row's notes within its length, not its repeat ahead", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, 100, 12);
		InstrumentClip* take = take_of(f);
		expect(take).not_().to_be_null();
		if (take != nullptr) {
			deluge::channel::top_up_take_repeats(*f.song);
			const NoteRow& row = *take->getNoteRowForYNote(60);
			const NoteRow& source = *f.clip->getNoteRowForYNote(60);
			expect(std::tuple{std::ssize(row.notes()), row.played_until(192), source.played_until(192)})
			    .to_equal(std::tuple{std::ptrdiff_t{4}, int32_t{2}, int32_t{2}});
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("resumes a take row on the render with no note write", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 40);
		InstrumentClip* take = take_of(f);
		expect(take).not_().to_be_null();
		if (take != nullptr) {
			deluge::channel::top_up_take_repeats(*f.song);
			alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, take);
			ModelStackWithNoteRow* rowStack = take->getNoteRowForYNote(60, stack);
			const uint32_t writes = deluge_render_note_row_writes();
			take->lastProcessedPos = 10;
			deluge::memory::noteRenderBlock(true);
			take->player().silently_resume(*rowStack, *rowStack->getNoteRow());
			deluge::memory::noteRenderBlock(false);
			expect(deluge_render_note_row_writes()).to_equal(writes);
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("records a note before a take row's first note against the notes within its length", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 20, 10);
		spec::add_note(f.clip, 60, 100, 10);
		InstrumentClip* take = take_of(f);
		expect(take).not_().to_be_null();
		if (take != nullptr) {
			deluge::channel::top_up_take_repeats(*f.song);
			alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, take);
			ModelStackWithNoteRow* rowStack = take->getNoteRowForYNote(60, stack);
			// The note before 5, wrapping, is the one at 100 (ending at 110), not the repeat's at 292
			const int32_t distance = rowStack->getNoteRow()->attemptNoteAdd(
			    5, 10, 64, deluge::project::kProbabilityValueCount, deluge::project::Iterance{},
			    std::to_underlying(deluge::project::FillMode::OFF), rowStack);
			expect(distance).to_equal(15);
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("refuses a note over another without copying a chunk the row shares", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		spec::add_note(f.clip, 60, 20, 10);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		ModelStackWithNoteRow* rowStack = f.clip->getNoteRowForYNote(60, stack);
		NoteRow* row = rowStack->getNoteRow();
		const auto held = row->notes(); // a copy, as a version holds one
		const int32_t forward = row->attemptNoteAdd(25, 10, 64, deluge::project::kProbabilityValueCount,
		                                            deluge::project::Iterance{},
		                                            std::to_underlying(deluge::project::FillMode::OFF), rowStack);
		const int32_t reversed = row->attemptNoteAddReversed(rowStack, 26, 64, true);
		expect(std::tuple{forward, reversed, held.shares_chunk_with(row->notes(), 0)})
		    .to_equal(std::tuple{0, 0, true});
		fresh(*f.song);
	});

	it("takes back a take's repeat ahead when the arrangement recording stops on the interaction tier", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, 100, 20);
		InstrumentClip* reference = reference_of(f);
		InstrumentClip* take = take_of(f);
		expect(reference).not_().to_be_null();
		expect(take).not_().to_be_null();
		if (reference != nullptr && take != nullptr) {
			deluge::channel::top_up_take_repeats(*f.song);
			playbackHandler.recording = RecordingMode::OFF; // as an undo stops it, before its revert unlists the take
			f.song->resumeClipsClonedForArrangementRecording();
			expect(std::pair{row_notes(*take, 60), take->getNoteRowForYNote(60)->ahead.at.load()})
			    .to_equal(std::pair{row_notes(*reference, 60), deluge::model::AheadRepeat::kNone});
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("keeps the notes of a repeat the render has played into when the take stops", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, 100, 20);
		InstrumentClip* reference = reference_of(f);
		InstrumentClip* take = take_of(f);
		expect(reference).not_().to_be_null();
		expect(take).not_().to_be_null();
		if (reference != nullptr && take != nullptr) {
			deluge::channel::top_up_take_repeats(*f.song);
			append_as_before(f, *reference);
			render_loop_end(f, *take);
			stop_recording(*take); // no drain between the loop end and the stop
			deluge::channel::top_up_take_repeats(*f.song);
			expect(std::tuple{take->loopLength(), row_notes(*take, 60), take->getNoteRowForYNote(60)->ahead.at.load()})
			    .to_equal(std::tuple{int32_t{384}, row_notes(*reference, 60), deluge::model::AheadRepeat::kNone});
		}
		fresh(*f.song);
	});

	it("takes back the repeat of a take row whose source row went", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 64, 50, 12);
		InstrumentClip* reference = reference_of(f);
		InstrumentClip* take = take_of(f);
		expect(reference).not_().to_be_null();
		expect(take).not_().to_be_null();
		if (reference != nullptr && take != nullptr) {
			deluge::channel::top_up_take_repeats(*f.song);
			NoteRow* gone = f.clip->getNoteRowForYNote(60);
			gone->setY(61); // the source no longer has a row at 60: no take row there repeats
			deluge::channel::top_up_take_repeats(*f.song);
			expect(std::pair{row_notes(*take, 60), take->getNoteRowForYNote(60)->ahead.at.load()})
			    .to_equal(std::pair{row_notes(*reference, 60), deluge::model::AheadRepeat::kNone});
			gone->setY(60);
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("holds no stale repeat past the length after the source shortened over the loop end", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		f.clip->setLoopLength(192);
		f.clip->sequenceDirectionMode = SequenceDirection::REVERSE;
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, 10, 12);
		InstrumentClip* reference = reference_of(f);
		InstrumentClip* take = take_of(f);
		expect(reference).not_().to_be_null();
		expect(take).not_().to_be_null();
		if (reference != nullptr && take != nullptr) {
			deluge::channel::top_up_take_repeats(*f.song); // the repeat ahead at 192, of the source at 192 long
			f.clip->setLoopLength(96);                      // shortened before the render reaches the loop end
			render_loop_end(f, *take);
			deluge::channel::top_up_take_repeats(*f.song);
			append_as_before(f, *reference);
			append_as_before(f, *reference);
			// The repeat the render played into keeps what was ahead; the next one is the shortened source's alone
			const auto from = [](RowNotes notes, int32_t pos) {
				std::erase_if(notes, [pos](const auto& note) { return std::get<0>(note) < pos; });
				return notes;
			};
			expect(std::pair{take->loopLength(), from(row_notes(*take, 60), 288)})
			    .to_equal(std::pair{int32_t{288}, from(row_notes(*reference, 60), 288)});
			stop_recording(*take);
		}
		fresh(*f.song);
	});

	it("keeps room for every arrangement take's finish and end when early notes fill the table", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		fresh(*f.song);
		const uint32_t lost = deluge::channel::recording_changes_lost();
		for (std::size_t n = 0; n < deluge::channel::kRecordingChanges; n++) {
			deluge::channel::note_recording_change({.kind = Kind::NOTE_ADDED, .clip = id_of(*f.clip), .row = row_address(f, 60).row, .after = note_of(0, 1)});
		}
		for (std::size_t n = 0; n < deluge::channel::kTakesPerBlock; n++) {
			deluge::channel::note_recording_change({.kind = Kind::TAKE_FINISHED, .clip = id_of(*f.clip)});
			deluge::channel::note_recording_change({.kind = Kind::ARRANGEMENT_TAKE_ENDED, .clip = id_of(*f.clip)});
		}
		expect(deluge::channel::recording_changes_lost()).to_equal(lost + deluge::channel::kKeptRoom);
		fresh(*f.song); // forgotten: the drain would land the same clip's ends again and again
	});

	it("counts a probed note-row write on the render tier, as no fault", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh(*f.song);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		NoteRow* row = f.clip->getOrCreateNoteRowForYNote(60, stack)->getNoteRow();
		expect(row).not_().to_be_null();
		const uint32_t writes = deluge_render_note_row_writes();
		const uint32_t faults = deluge::render_note_row_faults();
		{
			const deluge::RenderWriteProbe probe;
			deluge::memory::noteRenderBlock(true);
			static_cast<void>(row->write_notes());
			deluge::memory::noteRenderBlock(false);
		}
		expect(std::pair{deluge_render_note_row_writes(), deluge::render_note_row_faults()})
		    .to_equal(std::pair{writes + 1, faults});
		fresh(*f.song);
	});
});
// clang-format on

DELUGE_SPEC(recording_changes_spec, recording_changes)
