// A clip's rows as the render plays them through its clip player: one row player per row of the clip's published
// table, keyed by the row's id, taken with the table.

#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/clip/clip_array.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_mute.h"
#include "model/edits/runtime_follow_ups.h"
#include "model/edits/set_param_value.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/live_note.h"
#include "model/instrument/melodic_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/note/row_publication.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "processing/players/active_clip_sets.h"
#include "processing/players/clip_player.h"
#include "processing/players/playing_value.h"
#include "processing/players/row_play_hold.h"
#include "processing/players/row_player.h"
#include "processing/sound/sound_drum.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "project/while_recording.h"
#include "storage/flash_storage.h"
#include "util/misc.h"
#include "util/render_model_writes.h"
#include "util/structural_edit_probe.h"

#include "support/row_playing.h"
#include "support/song_fixture.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <tuple>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.instruments.classic.params;
import deluge.serialization.value;

namespace {

namespace spec = deluge::ui::scenes::spec;
using namespace spec::row_playing;
using deluge::project::NoteRowId;
using deluge::serialization::Value;

/// @return The ids of @p clip's rows, in row order.
std::vector<NoteRowId> record_ids(const InstrumentClip& clip) {
	std::vector<NoteRowId> ids;
	for (const NoteRow& row : clip.noteRows) {
		if (const std::optional<NoteRowId> id = row.heard_row_id()) {
			ids.push_back(*id);
		}
	}
	return ids;
}

/// @return The ids the rows of @p clip's player play, in order.
std::vector<NoteRowId> played_ids(const InstrumentClip& clip) {
	std::vector<NoteRowId> ids;
	for (const deluge::players::RowPlayer& row : clip.player().row_players()) {
		ids.push_back(row.id);
	}
	return ids;
}

/// @return A clone of @p f's clip, made as a take's is and held by the caller: in no list and noted nowhere.
InstrumentClip* clone_of(spec::SongFixture& f) {
	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
	const deluge::project::LaneWriteScope fresh{deluge::project::LaneWrite::Fresh};
	if (f.clip->clone(stack, false) != Error::NONE) {
		return nullptr;
	}
	return static_cast<InstrumentClip*>(stack->getTimelineCounter());
}

/// @return @p f's second session clip (spec::add_session_synth()'s).
InstrumentClip& second_clip(spec::SongFixture& f) {
	ClipArray& clips = f.song->live.clips.session_clips;
	for (Clip* clip : clips) {
		if (clip != f.clip) {
			return *static_cast<InstrumentClip*>(clip);
		}
	}
	return *f.clip;
}

/// @p f's clip made its instrument's active clip, as a launch makes it.
void launched(spec::SongFixture& f) {
	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	static_cast<void>(
	    f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip), PgmChangeSend::NEVER));
}

/// @brief @p f's clip active on its instrument and armed, live notes quantized at @p level, for the scope; the song
///        records for the scope of the guard record() returns.
class RecordingLive {
public:
	/// @brief The song recording, as RECORD pressed while it plays has it, for the scope. Declared after the scope that
	///        plays, so it ends before playback does.
	class Recording {
	public:
		Recording() : saved_{playbackHandler.recording} { playbackHandler.recording = RecordingMode::NORMAL; }
		Recording(const Recording&) = delete;
		Recording& operator=(const Recording&) = delete;
		~Recording() { playbackHandler.recording = saved_; }

	private:
		RecordingMode saved_;
	};

	RecordingLive(spec::SongFixture& f, uint8_t level) : f_{f}, saved_{FlashStorage::recordQuantizeLevel} {
		FlashStorage::recordQuantizeLevel = level;
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		static_cast<void>(f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip),
		                                              PgmChangeSend::NEVER));
		f.clip->armedForRecording = true;
	}
	RecordingLive(const RecordingLive&) = delete;
	RecordingLive& operator=(const RecordingLive&) = delete;
	~RecordingLive() {
		f_.clip->armedForRecording = false;
		FlashStorage::recordQuantizeLevel = saved_;
	}

	/// @return The song recording until it ends (playback's start sets recording off, so begin it after).
	[[nodiscard]] static Recording record() { return {}; }

	/// @return The ticks between the quantize grid's lines, as recording a note reckons them.
	[[nodiscard]] int32_t grid() const {
		const int32_t triplets = f_.song->persistentView.tripletsOn ? 4 : 3;
		return triplets << (8 + f_.song->getInputTickMagnitude() - FlashStorage::recordQuantizeLevel);
	}

private:
	spec::SongFixture& f_;
	uint8_t saved_;
};

/// @brief CatchNotes on, for the scope.
class CatchingNotes {
public:
	CatchingNotes() : saved_{runtimeFeatureSettings.get(RuntimeFeatureSettingType::CatchNotes)} {
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::CatchNotes, RuntimeFeatureStateToggle::On);
	}
	CatchingNotes(const CatchingNotes&) = delete;
	CatchingNotes& operator=(const CatchingNotes&) = delete;
	~CatchingNotes() { runtimeFeatureSettings.set(RuntimeFeatureSettingType::CatchNotes, saved_); }

private:
	uint32_t saved_;
};

/// The "row-player hold" spans timed since boot.
uint32_t row_player_holds() {
	static uint32_t count = 0;
	count = 0;
	deluge::playback::MaskedSpan::forEachSite([](const deluge::playback::MaskedSpan::Site& site) {
		if (std::string_view{site.name} == "row-player hold") {
			count += site.count;
		}
	});
	return count;
}

/// @brief Whether @p f's clip, armed, would begin a linear recording at a launch on the render (where the session
///        asks it), and the render's row-record read faults the asking made.
std::tuple<bool, uint32_t> launch_wants_recording(spec::SongFixture& f) {
	f.clip->armedForRecording = true;
	const uint32_t faults = deluge::render_row_read_faults();
	bool wants = false;
	{
		const AudioExcludedSection section;
		const deluge::memory::RenderBlock render;
		wants = static_cast<Clip&>(*f.clip).wantsToBeginLinearRecording(f.song); // the launch asks it as a Clip
	}
	f.clip->armedForRecording = false;
	return {wants, deluge::render_row_read_faults() - faults};
}

/// @brief Steps open for the scope, as on a view (the rig has none), and the UI's step decisions as they were after.
class StepsAllowed {
public:
	StepsAllowed() : saved_{actionLogger.steps_allowed()}, gates_{actionLogger.step_gates()} {
		actionLogger.deleteAllLogs(); // from no history, which no earlier leg's failed record broke
		actionLogger.set_steps_allowed(true);
	}
	StepsAllowed(const StepsAllowed&) = delete;
	StepsAllowed& operator=(const StepsAllowed&) = delete;
	~StepsAllowed() {
		actionLogger.deleteAllLogs();
		actionLogger.set_step_gates(gates_);
		actionLogger.set_steps_allowed(saved_);
	}

private:
	bool saved_;
	std::optional<ActionLogger::StepGates> gates_;
};

/// Whether @p row's player sounds a note, read held: the render may be rewriting it, and the observation it leaves
/// for an unheld reader lags until its next block.
bool sounding_held(InstrumentClip& clip, const NoteRow& row) {
	const AudioExcludedSection held;
	const deluge::players::RowPlayer* player = deluge::players::row_player_of(clip, row);
	return player != nullptr && player->sounding();
}

/// Presses (@p on) or lifts @p y on @p f's instrument as a MIDI keyboard does, recorded where the instrument records.
void live_note(spec::SongFixture& f, int32_t y, bool on) {
	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
	auto& instrument = *static_cast<MelodicInstrument*>(f.instrument);
	if (on) {
		static_cast<void>(deluge::model::live_note::melodic_on(*stack, instrument, y,
		                                                       deluge::model::live_note::NoteOn{.velocity = 90}, true));
	}
	else {
		deluge::model::live_note::melodic_off(*stack, instrument, y, 64, true);
	}
}

} // namespace

// clang-format off
describe row_players("players::ClipPlayer: a clip's row players, bound by row id", ${
	it("binds a player to each published row by its id", _ {
		spec::SongFixture f = spec::make_midi_song();
		for (const int32_t y : {60, 62, 64}) {
			add_note(*row_of(f, *f.clip, y), 24);
		}
		settled(f);
		expect(played_ids(*f.clip)).to_equal(record_ids(*f.clip));
	});

	it("takes the rows of a clip its instrument does not play", _ {
		spec::SongFixture f = spec::make_synth_song();
		static_cast<void>(spec::add_session_synth(f, "second"));
		InstrumentClip& other = second_clip(f);
		add_note(*row_of(f, other, 60), 24);
		settled(f);
		expect(played_ids(other)).to_equal(record_ids(other));
	});

	it("keeps a row's player at its row's place after a row is added above it", _ {
		spec::SongFixture f = spec::make_midi_song();
		add_note(*row_of(f, *f.clip, 64), 24);
		settled(f);
		const NoteRowId id = *f.clip->getNoteRowForYNote(64)->heard_row_id();
		add_note(*row_of(f, *f.clip, 50), 24);
		settled(f);
		expect(f.clip->player().row_player(id)->index).to_equal(std::size_t{1});
	});

	it("ends a row's sounding note once across a reorder of the rows above it", ${
		spec::SongFixture f = spec::make_midi_song();
		add_note(*row_of(f, *f.clip, 64), 24, 48);
		settled(f);
		const Playing playing{f};
		play_until(40);
		add_note(*row_of(f, *f.clip, 50), 120);
		static_cast<void>(end_pass(f));
		play_until(24 + 48 + 10);
		expect(notes_sent(64)).to_equal(NotesSent{.ons = 1, .offs = 1});
	});

	it("takes a batch into the room its publish made, allocating nothing on the render", _ {
		spec::SongFixture f = spec::make_midi_song();
		settled(f);
		for (const int32_t y : {60, 61, 62, 63, 64, 65, 66, 67, 68}) {
			add_note(*row_of(f, *f.clip, y), 24);
		}
		const uint32_t misses = deluge::players::rowPlayerRoomMisses;
		const uint32_t allocations = deluge::memory::audioTierAllocations();
		static_cast<void>(end_pass(f));
		start_window(f);
		const std::tuple got{f.clip->player().row_players().size(), deluge::players::rowPlayerRoomMisses - misses,
		                     deluge::memory::audioTierAllocations() - allocations};
		expect(got).to_equal(std::tuple{std::size_t{9}, 0u, 0u});
	});

	it("names a kit row's drum as the published track table does", ${
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* drum = spec::add_drum<GateDrum>(f);
		add_note(f.clip->noteRows[0], 24);
		settled(f);
		const deluge::players::RowPlayer* row = f.clip->player().row_player(*f.clip->noteRows[0].heard_row_id());
		expect(row->drum).to_equal(static_cast<Drum*>(drum));
	});

	it("names a kit row's drum once a track table is published after its rows were taken", ${
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* drum = spec::add_drum<GateDrum>(f);
		add_note(f.clip->noteRows[0], 24);
		settled(f);
		// The rows taken with no table published, as an incoming song's are at its settle
		deluge::model::clear_published_tracks();
		f.song->live.rows.mark(deluge::project::ClipId{f.clip->id()}, std::nullopt);
		settled(f);
		const deluge::players::RowPlayer* row = f.clip->player().row_player(*f.clip->noteRows[0].heard_row_id());
		const Drum* before = row->drum;
		deluge::model::publish_tracks(*f.song);
		expect(before).to_equal(static_cast<const Drum*>(nullptr));
		expect(static_cast<const Drum*>(row->drum)).to_equal(static_cast<const Drum*>(drum));
	});

	it("names a kit row's drum from a track table its pass's batch carries without the clip's rows", ${
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* drum = spec::add_drum<GateDrum>(f);
		add_note(f.clip->noteRows[0], 24);
		settled(f);
		deluge::model::clear_published_tracks();
		f.song->live.rows.mark(deluge::project::ClipId{f.clip->id()}, std::nullopt);
		settled(f);
		const deluge::players::RowPlayer* row = f.clip->player().row_player(*f.clip->noteRows[0].heard_row_id());
		const Drum* before = row->drum;
		// A pass that changed no row of the clip: only the table rides its batch
		deluge::model::stage_tracks(*f.song);
		settled(f);
		row = f.clip->player().row_player(*f.clip->noteRows[0].heard_row_id());
		expect(before).to_equal(static_cast<const Drum*>(nullptr));
		expect(static_cast<const Drum*>(row->drum)).to_equal(static_cast<const Drum*>(drum));
	});

	it("carries a kit row's params and drum from the take", ${
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		add_note(f.clip->noteRows[0], 24);
		settled(f);
		const deluge::players::RowPlayer* row = nullptr;
		{
			const AudioExcludedSection held; // the players, read off the render with it held
			row = f.clip->player().row_player_of(*drum);
		}
		expect(row->params).to_equal(&f.clip->noteRows[0].params_box());
	});

	it("finds a sound drum's played params through its row player on the render", ${
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		launched(f);
		settled(f);
		auto& kit = *static_cast<Kit*>(f.clip->output);
		const uint32_t faults = deluge::render_row_list_read_faults();
		deluge::memory::noteRenderBlock(true);
		const ParamManagerForTimeline* played = kit.played_params(*drum);
		deluge::memory::noteRenderBlock(false);
		expect(played).to_equal(&f.clip->noteRows[0].params());
		expect(deluge::render_row_list_read_faults() - faults).to_equal(0u);
	});

	it("finds no played params for a drum whose row the taken table drops", ${
		spec::SongFixture f = spec::make_kit_song();
		static_cast<void>(spec::add_drum<SoundDrum>(f));
		SoundDrum* dropped = spec::add_drum<SoundDrum>(f);
		launched(f);
		settled(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
			int32_t index = 0;
			static_cast<void>(f.clip->getNoteRowForDrum(dropped, &index));
			f.clip->deleteNoteRow(setupModelStackWithTimelineCounter(memory, f.song, f.clip), index);
		}
		static_cast<void>(end_pass(f));
		start_window(f);
		auto& kit = *static_cast<Kit*>(f.clip->output);
		deluge::memory::noteRenderBlock(true);
		const ParamManagerForTimeline* played = kit.played_params(*dropped);
		deluge::memory::noteRenderBlock(false);
		expect(played).to_equal(static_cast<const ParamManagerForTimeline*>(nullptr));
	});

	it("plays a sound drum's row without reading the kit's row list on the render", ${
		spec::SongFixture f = spec::make_kit_song();
		static_cast<void>(spec::add_drum<SoundDrum>(f));
		add_note(f.clip->noteRows[0], 0, 24);
		settled(f);
		const uint32_t faults = deluge::render_row_list_read_faults();
		const Playing playing{f};
		play_until(48);
		expect(deluge::render_row_list_read_faults() - faults).to_equal(0u);
	});

	it("ends a deleted kit row's note on its drum once, by its deletion's own stop", ${
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			drum->setNote(36);
		}
		add_note(f.clip->noteRows[0], 0, 96);
		deluge::bridge::refresh_topology_if_dirty(*f.song); // the pass's track table, which the drums' notes ride
		launched(f);
		settled(f);
		const Playing playing{f};
		play_until(40);
		{
			// The whole deletion held, as a RecordOperation holds a kit row's: its own stop ends the note, and the take
			// that drops the row finds it ended
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			const AudioExcludedSection held;
			alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
			f.clip->deleteNoteRow(setupModelStackWithTimelineCounter(memory, f.song, f.clip), 0);
		}
		static_cast<void>(end_pass(f));
		start_window(f);
		expect(notes_sent(36)).to_equal(NotesSent{.ons = 1, .offs = 1});
		expect(std::ranges::count_if(f.clip->player().row_players(), &deluge::players::RowPlayer::sounding))
		    .to_equal(0);
	});

	it("ends a kit row's note at the take when the row goes with no stop of its own", ${
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			drum->setNote(36);
		}
		add_note(f.clip->noteRows[0], 0, 96);
		deluge::bridge::refresh_topology_if_dirty(*f.song); // the pass's track table, which the drums' notes ride
		launched(f);
		settled(f);
		const Playing playing{f};
		play_until(40);
		{
			// As a records reconcile drops a row: the list loses it, and only the take can end its note
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			const AudioExcludedSection held;
			f.clip->noteRows.deleteNoteRowAtIndex(0);
		}
		f.song->live.rows.mark(deluge::project::ClipId{f.clip->id()}, std::nullopt);
		static_cast<void>(end_pass(f));
		start_window(f);
		expect(notes_sent(36)).to_equal(NotesSent{.ons = 1, .offs = 1});
	});

	it("ends a sound drum row's note at the take when the row goes with no stop of its own", ${
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		deluge::edits::settingFor(*drum, "osc1/type", Value::make_text("saw"));
		add_note(f.clip->noteRows[0], 0, 192);
		launched(f);
		settled(f);
		const Playing playing{f};
		play_until(24);
		{
			// As a records reconcile drops a row: the list loses it, its box retired, and only the take can end its
			// note, on its drum with the retired box
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			const AudioExcludedSection held;
			f.clip->noteRows.deleteNoteRowAtIndex(0);
		}
		f.song->live.rows.mark(deluge::project::ClipId{f.clip->id()}, std::nullopt);
		static_cast<void>(end_pass(f));
		const uint32_t faults = deluge::render_row_list_read_faults();
		deluge::memory::noteRenderBlock(true);
		f.song->live.rows.take(*f.song);
		deluge::memory::noteRenderBlock(false);
		expect(std::ranges::count_if(f.clip->player().row_players(), &deluge::players::RowPlayer::sounding))
		    .to_equal(0);
		const deluge::players::RowPlayer* row = nullptr;
		{
			const AudioExcludedSection held; // the players, read off the render with it held
			row = f.clip->player().row_player_of(*drum);
		}
		expect(row).to_be_null();
		expect(deluge::render_row_list_read_faults() - faults).to_equal(0u);
	});

	it("renders nothing of a sounding sound drum's row deleted before its take", ${
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		deluge::edits::settingFor(*drum, "osc1/type", Value::make_text("saw"));
		add_note(f.clip->noteRows[0], 0, 192);
		launched(f);
		settled(f);
		const Playing playing{f};
		play_until(24);
		// The row goes as a kit row's deletion takes it, and the kit renders before the batch dropping it is taken
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::RemoveNoteRow remove{deluge::project::ClipId{f.clip->id()}, *f.clip->noteRows[0].heard_row_id()};
		expect(deluge::edits::apply(ctx, remove, nullptr)).to_equal(Error::NONE);
		const uint32_t faults = deluge::render_row_list_read_faults();
		for (int32_t block = 0; block < 2; ++block) {
			std::array<StereoSample, kWindowFrames> buffer{};
			alignas(ModelStack) char memory[MODEL_STACK_MAX_SIZE];
			deluge::memory::noteRenderBlock(true);
			f.clip->output->renderOutput(setupModelStackWithSong(memory, f.song), buffer, nullptr, 0, 0, false, true);
			deluge::memory::noteRenderBlock(false);
		}
		expect(drum->hasActiveVoices()).to_equal(false);
		expect(deluge::render_row_list_read_faults() - faults).to_equal(0u);
	});

	it("keeps the kit arp's held note on its drum across a row move", ${
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* first = spec::add_drum<MIDIDrum>(f);
		MIDIDrum* second = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			first->setNote(36);
			second->setNote(38);
		}
		f.clip->arpSettings.mode = ArpMode::ARP;
		auto& kit = *static_cast<Kit*>(f.clip->output);
		deluge::bridge::refresh_topology_if_dirty(*f.song); // the pass's track table, which the drums' notes ride
		launched(f);
		settled(f);
		const Playing playing{f};
		play_until(4);
		const int16_t mpe[kNumExpressionDimensions]{};
		kit.note_on_pre_arp(*f.song, *f.clip, *first->lane(), 64, mpe);
		play_until(48);
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::MoveNoteRow move{deluge::project::ClipId{f.clip->id()}, *f.clip->noteRows[0].heard_row_id(), 1};
		expect(deluge::edits::apply(ctx, move, nullptr)).to_equal(Error::NONE);
		static_cast<void>(end_pass(f));
		play_until(96);
		kit.note_off_pre_arp(*f.song, *f.clip, *first->lane());
		play_until(192);
		const NotesSent own = notes_sent(36);
		const NotesSent other = notes_sent(38);
		expect(own.ons).to_be_greater_than(0);
		expect(own.offs).to_equal(own.ons);
		expect(other).to_equal(NotesSent{});

		// Both held after the move: the render's arp steps through them in the rows' new order
		kit.note_on_pre_arp(*f.song, *f.clip, *first->lane(), 64, mpe);
		kit.note_on_pre_arp(*f.song, *f.clip, *second->lane(), 64, mpe);
		play_until(240);
		std::vector<Drum*> stepped;
		for (const ArpNote& note : kit.arpeggiator.notes) {
			const deluge::players::RowPlayer* row = f.clip->player().slot_player(
			    note.inputCharacteristics[util::to_underlying(MIDICharacteristic::Note)]);
			stepped.push_back(row != nullptr ? row->drum : nullptr);
		}
		expect(stepped).to_equal(std::vector<Drum*>{second, first});
		kit.note_off_pre_arp(*f.song, *f.clip, *first->lane());
		kit.note_off_pre_arp(*f.song, *f.clip, *second->lane());
	});

	it("ends a held note of a kit row made since the render's table at its release", ${
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* first = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			first->setNote(36);
		}
		auto& kit = *static_cast<Kit*>(f.clip->output);
		launched(f);
		settled(f);
		const Playing playing{f};
		play_until(4);
		// A row made while the clip plays, its table not yet taken: the render's arp knows no row of its lane
		MIDIDrum* made = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			made->setNote(38);
		}
		const int16_t mpe[kNumExpressionDimensions]{};
		kit.note_on_pre_arp(*f.song, *f.clip, *made->lane(), 64, mpe);
		// A render block of the kit: its arp derives the held notes' codes from the rows it plays
		{
			std::array<StereoSample, kWindowFrames> buffer{};
			alignas(ModelStack) char memory[MODEL_STACK_MAX_SIZE];
			deluge::memory::noteRenderBlock(true);
			f.clip->output->renderOutput(setupModelStackWithSong(memory, f.song), buffer, nullptr, 0, 0, false, true);
			deluge::memory::noteRenderBlock(false);
		}
		kit.note_off_pre_arp(*f.song, *f.clip, *made->lane());
		play_until(96);
		expect(notes_sent(38)).to_equal(NotesSent{.ons = 1, .offs = 1});
	});

	it("ends the kit arp's held note of a row deleted while it is held", ${
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* kept = spec::add_drum<MIDIDrum>(f);
		MIDIDrum* deleted = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			kept->setNote(36);
			deleted->setNote(38);
		}
		f.clip->arpSettings.mode = ArpMode::ARP;
		auto& kit = *static_cast<Kit*>(f.clip->output);
		launched(f);
		settled(f);
		const Playing playing{f};
		play_until(4);
		const int16_t mpe[kNumExpressionDimensions]{};
		kit.note_on_pre_arp(*f.song, *f.clip, *deleted->lane(), 64, mpe);
		play_until(48);
		int32_t index = 0;
		static_cast<void>(f.clip->getNoteRowForDrum(deleted, &index));
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::RemoveNoteRow remove{deluge::project::ClipId{f.clip->id()},
		                                    *f.clip->noteRows[index].heard_row_id()};
		expect(deluge::edits::apply(ctx, remove, nullptr)).to_equal(Error::NONE);
		static_cast<void>(end_pass(f));
		play_until(96);
		expect(std::ssize(kit.arpeggiator.notes)).to_equal(0);
	});

	it("seeks a kit row's automation on the render to where its clip is set", ${
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		const auto lpf = deluge::project::ParamAddress::of(
		    deluge::project::OwnerId::drum(*drum->id()),
		    {deluge::project::ParamSpace::ENGINE, deluge::instruments::classic::params::kLpfFrequency}, f.clip->id());
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetParamValue low{lpf, 0x10000000, deluge::project::WhileRecording::Record, 0, 12};
		deluge::edits::SetParamValue high{lpf, 0x30000000, deluge::project::WhileRecording::Record, 48, 24};
		expect(deluge::edits::apply(ctx, low)).to_equal(Error::NONE);
		expect(deluge::edits::apply(ctx, high)).to_equal(Error::NONE);
		actionLogger.deleteAllLogs();
		launched(f);
		settled(f);
		const PatchedParamSet& patched = *f.clip->noteRows[0].params().getPatchedParamSet();
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		const uint32_t faults = deluge::render_row_list_read_faults();
		deluge::memory::noteRenderBlock(true);
		f.clip->setPos(setupModelStackWithTimelineCounter(memory, f.song, f.clip), 60, false);
		deluge::memory::noteRenderBlock(false);
		expect(deluge::players::shownValue(patched, deluge::modulation::params::LOCAL_LPF_FREQ)).to_equal(0x30000000);
		expect(deluge::render_row_list_read_faults() - faults).to_equal(0u);
	});

	it("answers a kit row's own play only on a stack the render made for its slot", ${
		spec::SongFixture f = spec::make_kit_song();
		(void)spec::add_drum<SoundDrum>(f);
		const int32_t own = f.clip->loopLength() / 2;
		f.clip->noteRows[0].setLoopLengthIfIndependent(own);
		launched(f);
		settled(f);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		deluge::memory::noteRenderBlock(true);
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		const int32_t slot_length = stack->addKitSlot(0)->getLoopLength();
		// The same memory as a stack of no row: the clip's, whatever stack it held before
		const int32_t rowless_length = stack->addNoteRow(0, nullptr)->getLoopLength();
		deluge::memory::noteRenderBlock(false);
		expect(slot_length).to_equal(own);
		expect(rowless_length).to_equal(f.clip->loopLength());
	});

	it("renders no sound drum whose row the taken table drops, its voice in release killed", ${
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		deluge::edits::settingFor(*drum, "osc1/type", Value::make_text("saw"));
		add_note(f.clip->noteRows[0], 0, 192);
		launched(f);
		settled(f);
		const Playing playing{f};
		play_until(24);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			const AudioExcludedSection held;
			alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
			f.clip->deleteNoteRow(setupModelStackWithTimelineCounter(memory, f.song, f.clip), 0);
		}
		static_cast<void>(end_pass(f));
		const uint32_t faults = deluge::render_row_list_read_faults();
		std::array<StereoSample, kWindowFrames> buffer{};
		alignas(ModelStack) char memory[MODEL_STACK_MAX_SIZE];
		deluge::memory::noteRenderBlock(true);
		f.song->live.rows.take(*f.song);
		f.clip->output->renderOutput(setupModelStackWithSong(memory, f.song), buffer, nullptr, 0, 0, false, true);
		deluge::memory::noteRenderBlock(false);
		const deluge::players::RowPlayer* row = nullptr;
		{
			const AudioExcludedSection held; // the players, read off the render with it held
			row = f.clip->player().row_player_of(*drum);
		}
		expect(row).to_be_null();
		expect(drum->hasActiveVoices()).to_equal(false);
		expect(deluge::render_row_list_read_faults() - faults).to_equal(0u);
	});

	it("finds a kit row's player by its drum after a reorder", ${
		spec::SongFixture f = spec::make_kit_song();
		GateDrum* first = spec::add_drum<GateDrum>(f);
		static_cast<void>(spec::add_drum<GateDrum>(f));
		settled(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			f.clip->noteRows.swapRows(0, 1);
		}
		f.song->live.rows.mark(deluge::project::ClipId{f.clip->id()}, std::nullopt);
		settled(f);
		deluge::players::ClipPlayer& player = f.clip->player();
		int32_t slot = -1;
		{
			const AudioExcludedSection held; // the players, read off the render with it held
			slot = player.slot_of(*player.row_player_of(*first));
		}
		expect(slot).to_equal(1);
	});

	it("reads a row's play position from its player", ${
		spec::SongFixture f = spec::make_midi_song();
		f.clip->setLoopLength(384);
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 24);
		row->setLoopLengthIfIndependent(96);
		settled(f);
		const Playing playing{f};
		play_until(130);
		alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = deluge::bridge::row_stack_of(memory, *f.song, *f.clip, *row);
		const AudioExcludedSection held; // the players are read held: the render may be rewriting them
		const deluge::players::RowPlayer* player = deluge::players::row_player_of(*f.clip, *row);
		const int32_t want = f.clip->lastProcessedPos % 96;
		expect(std::tuple{stack->getLastProcessedPos(), player->pos()}).to_equal(std::tuple{want, want});
	});

	it("shows an unheld reader a playing row's state as the render last observed it", ${
		spec::SongFixture f = spec::make_midi_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 24, 48);
		settled(f);
		const Playing playing{f};
		play_until(40);
		const deluge::players::RowPlayView view = deluge::players::row_play_view(*f.clip, *row);
		expect(std::tuple{view.sounding, view.id}).to_equal(std::tuple{true, *row->heard_row_id()});
	});

	it("writes no row play state off the render unheld while a clip plays", ${
		spec::SongFixture f = spec::make_midi_song();
		add_note(*row_of(f, *f.clip, 60), 24, 48);
		add_note(*row_of(f, *f.clip, 62), 0, 12);
		settled(f);
		const uint32_t unheld = deluge::players::rowPlayWritesUnheld();
		const Playing playing{f};
		play_until(200);
		expect(deluge::players::rowPlayWritesUnheld() - unheld).to_equal(0u);
	});

	it("starts a clone's row where its source's row stands", ${
		spec::SongFixture f = spec::make_midi_song();
		f.clip->setLoopLength(384);
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 24, 200);
		row->setLoopLengthIfIndependent(96);
		settled(f);
		const Playing playing{f};
		play_until(130);
		InstrumentClip* clone = clone_of(f);
		const AudioExcludedSection held; // the players are read held: the render may be rewriting them
		const deluge::players::RowPlayer* source = deluge::players::row_player_of(*f.clip, *row);
		const deluge::players::RowPlayer* copied = deluge::players::row_player_of(*clone, clone->noteRows[0]);
		const std::tuple want{source->pos(), source->repeat_count(), source->sounding()};
		expect(std::tuple{copied->pos(), copied->repeat_count(), copied->sounding()}).to_equal(want);
	});

	it("plays a melodic clip without reading its row list on the render", ${
		spec::SongFixture f = spec::make_midi_song();
		for (const int32_t y : {60, 62, 64}) {
			add_note(*row_of(f, *f.clip, y), 24);
		}
		settled(f);
		const uint32_t faults = deluge::render_row_list_read_faults();
		const Playing playing{f};
		play_until(2 * static_cast<int64_t>(f.clip->loopLength()));
		expect(std::tuple{deluge::render_row_list_read_faults() - faults, note_ons_sent(60)})
		    .to_equal(std::tuple{0u, 2});
	});

	it("late-starts the note under the play position at an unmute, before the batch is taken", ${
		spec::SongFixture f = spec::make_midi_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 38, 96); // begun two ticks before the unmute: within the lateness a MIDI note may start
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			row->setMuted(true);
		}
		settled(f);
		const Playing playing{f};
		play_until(40);
		deluge::edits::toggle_row_mute(*f.clip, *f.clip->getNoteRowForYNote(60), *f.song);
		expect(note_ons_sent(60)).to_equal(1);
	});

	it("ends the note a row sounds when it is muted while its clip plays", ${
		spec::SongFixture f = spec::make_midi_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 24, 96);
		settled(f);
		const Playing playing{f};
		play_until(40);
		static_cast<void>(notes_sent(60)); // its note-on
		const uint32_t unheld = deluge::players::rowPlayWritesUnheld();
		deluge::edits::toggle_row_mute(*f.clip, *row, *f.song);
		const NotesSent sent = notes_sent(60);
		const bool sounding = sounding_held(*f.clip, *row);
		expect(std::tuple{sent.ons, sent.offs, sounding, deluge::players::rowPlayWritesUnheld() - unheld})
		    .to_equal(std::tuple{0, 1, false, 0u});
	});

	it("ends the note a kit row sounds on its drum when the row is muted while its clip plays", ${
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			drum->setNote(36);
		}
		add_note(f.clip->noteRows[0], 24, 96);
		deluge::bridge::refresh_topology_if_dirty(*f.song); // the pass's track table, which the drums' notes ride
		launched(f);
		settled(f);
		const Playing playing{f};
		play_until(40);
		static_cast<void>(notes_sent(36)); // its note-on
		const uint32_t unheld = deluge::players::rowPlayWritesUnheld();
		deluge::edits::toggle_row_mute(*f.clip, f.clip->noteRows[0], *f.song);
		const NotesSent sent = notes_sent(36);
		const bool sounding = sounding_held(*f.clip, f.clip->noteRows[0]);
		expect(std::tuple{sent.ons, sent.offs, sounding, deluge::players::rowPlayWritesUnheld() - unheld})
		    .to_equal(std::tuple{0, 1, false, 0u});
	});

	it("ends a sound drum row's note when the row is muted while its clip plays, its player written held", ${
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		deluge::edits::settingFor(*drum, "osc1/type", Value::make_text("saw"));
		add_note(f.clip->noteRows[0], 24, 96);
		launched(f);
		settled(f);
		const Playing playing{f};
		play_until(40);
		const bool before = sounding_held(*f.clip, f.clip->noteRows[0]);
		const uint32_t unheld = deluge::players::rowPlayWritesUnheld();
		deluge::edits::toggle_row_mute(*f.clip, f.clip->noteRows[0], *f.song);
		const bool after = sounding_held(*f.clip, f.clip->noteRows[0]);
		expect(std::tuple{before, after, deluge::players::rowPlayWritesUnheld() - unheld})
		    .to_equal(std::tuple{true, false, 0u});
	});

	it("late-starts the note under the play position at a kit row's unmute, on its drum", ${
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			drum->setNote(36);
			f.clip->noteRows[0].setMuted(true);
		}
		add_note(f.clip->noteRows[0], 38, 96); // begun two ticks before the unmute: within the lateness a note may start
		deluge::bridge::refresh_topology_if_dirty(*f.song); // the pass's track table, which the drums' notes ride
		launched(f);
		settled(f);
		const Playing playing{f};
		play_until(40);
		deluge::edits::toggle_row_mute(*f.clip, f.clip->noteRows[0], *f.song);
		expect(note_ons_sent(36)).to_equal(1);
	});

	it("ends the note a row sounds when the undo of its unmute mutes it again while its clip plays", ${
		spec::SongFixture f = spec::make_midi_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 24, 96);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			row->setMuted(true);
		}
		settled(f);
		const StepsAllowed steps;
		const Playing playing{f};
		play_until(20);
		deluge::edits::toggle_row_mute(*f.clip, *row, *f.song); // unmuted before its note, in a step
		static_cast<void>(end_pass(f));                          // the render takes the unmute: the note plays
		play_until(40);
		const int32_t ons = notes_sent(60).ons;
		actionLogger.set_step_gates(std::nullopt); // the UI's decisions, sent again since the step: none here
		const bool reverted = actionLogger.revert(BEFORE);
		const NotesSent sent = notes_sent(60);
		const bool muted = f.clip->getNoteRowForYNote(60)->muted();
		expect(std::tuple{ons, reverted, sent.ons, sent.offs, muted}).to_equal(std::tuple{1, true, 0, 1, true});
	});

	it("ends a note the render starts from a row's record from before its mute, at the take that mutes the row", ${
		spec::SongFixture f = spec::make_midi_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 24, 12);
		add_note(*row, 48, 96); // long: the take must end it, not its own end
		settled(f);
		const Playing playing{f};
		play_until(40);
		deluge::edits::toggle_row_mute(*f.clip, *row, *f.song);
		play_until(50); // the pass not yet ended: the render plays the record from before the mute, its note at 48
		static_cast<void>(end_pass(f));
		play_until(50 + 24); // well before the note's own end at 144
		const NotesSent sent = notes_sent(60);
		expect(std::tuple{sent.ons, sent.offs}).to_equal(std::tuple{2, 2});
	});

	it("ends a note the render starts from a kit row's record from before its mute, at the take that mutes the row", ${
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			drum->setNote(36);
		}
		add_note(f.clip->noteRows[0], 24, 12);
		add_note(f.clip->noteRows[0], 48, 96); // long: the take must end it, not its own end
		deluge::bridge::refresh_topology_if_dirty(*f.song); // the pass's track table, which the drums' notes ride
		launched(f);
		settled(f);
		const Playing playing{f};
		play_until(40);
		deluge::edits::toggle_row_mute(*f.clip, f.clip->noteRows[0], *f.song);
		play_until(50); // the pass not yet ended: the render plays the record from before the mute, its note at 48
		static_cast<void>(end_pass(f));
		play_until(50 + 24); // well before the note's own end at 144
		const NotesSent sent = notes_sent(36);
		expect(std::tuple{sent.ons, sent.offs}).to_equal(std::tuple{2, 2});
	});

	it("times one row-player hold for a held stop inside an outer hold", ${
		spec::SongFixture f = spec::make_midi_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 24, 96);
		settled(f);
		const Playing playing{f};
		play_until(40);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* clip_stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		ModelStackWithNoteRow* stack = f.clip->getNoteRowForYNote(60, clip_stack);
		const uint32_t before = row_player_holds();
		{
			const deluge::players::RowPlayHold outer;
			f.clip->player().stop_row(*stack, *row);
		}
		expect(row_player_holds() - before).to_equal(1u);
	});

	it("answers a launch on the render that a melodic clip with notes begins no recording, from its published rows", _ {
		spec::SongFixture f = spec::make_midi_song();
		add_note(*row_of(f, *f.clip, 60), 24);
		settled(f);
		expect(launch_wants_recording(f)).to_equal(std::tuple{false, 0u});
	});

	it("answers a launch on the render that a kit clip holding notes begins no recording, from its published rows", _ {
		spec::SongFixture f = spec::make_kit_song();
		static_cast<void>(spec::add_drum<GateDrum>(f));
		add_note(f.clip->noteRows[0], 24);
		settled(f);
		expect(launch_wants_recording(f)).to_equal(std::tuple{false, 0u});
	});

	it("answers a launch on the render that a clip whose rows hold no notes begins a recording, reading no record", _ {
		spec::SongFixture f = spec::make_midi_song();
		static_cast<void>(row_of(f, *f.clip, 60)); // a row, with no notes
		settled(f);
		expect(launch_wants_recording(f)).to_equal(std::tuple{true, 0u});
	});

	it("answers on the render that a melodic clip whose rows it has not taken plays no notes, reaching no row list", _ {
		spec::SongFixture f = spec::make_midi_song();
		add_note(*row_of(f, *f.clip, 60), 24); // not settled: the render has taken no table of the clip's rows
		const bool untaken = f.clip->played_rows.load(std::memory_order_relaxed) == nullptr;
		const uint32_t faults = deluge::render_row_list_read_faults();
		bool any = true;
		{
			const AudioExcludedSection section;
			const deluge::memory::RenderBlock render;
			const deluge::RowListOffLimits off_limits; // the render walks no melodic clip's row list
			any = f.clip->player().plays_any_notes();
		}
		expect(std::tuple{untaken, any, deluge::render_row_list_read_faults() - faults})
		    .to_equal(std::tuple{true, false, 0u});
	});

	it("allocates nothing under a row-player hold inside an outer section", _ {
		bool no_allocation = false;
		{
			const AudioExcludedSection outer;
			const deluge::players::RowPlayHold hold;
			no_allocation = deluge::memory::inNoAllocationScope();
		}
		expect(no_allocation).to_equal(true);
	});

	it("late-starts a note placed under the play position, its row sounding it, with CatchNotes on", ${
		spec::SongFixture f = spec::make_midi_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 200);
		settled(f);
		const CatchingNotes catching;
		const Playing playing{f};
		play_until(40);
		add_note(*row, 38, 96); // begun two ticks before: within the lateness a MIDI note may start
		const uint32_t unheld = deluge::players::rowPlayWritesUnheld();
		deluge::edits::runtime::note_placed(*f.song, *f.clip, *row, 38);
		const uint32_t writes_unheld = deluge::players::rowPlayWritesUnheld() - unheld;
		expect(std::tuple{note_ons_sent(60), sounding_held(*f.clip, *row), writes_unheld})
		    .to_equal(std::tuple{1, true, 0u});
	});

	it("ends a kit row's note on its own drum after the row moves", ${
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* first = spec::add_drum<MIDIDrum>(f);
		MIDIDrum* second = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			first->setNote(36);
			second->setNote(38);
		}
		add_note(f.clip->noteRows[0], 24, 96);
		deluge::bridge::refresh_topology_if_dirty(*f.song); // the pass's track table, which the drums' notes ride
		settled(f);
		const Playing playing{f};
		play_until(40);
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::MoveNoteRow move{deluge::project::ClipId{f.clip->id()}, *f.clip->noteRows[0].heard_row_id(), 1};
		static_cast<void>(move.apply(ctx));
		static_cast<void>(end_pass(f));
		play_until(24 + 96 + 10);
		const NotesSent own = notes_sent(36);
		const NotesSent other = notes_sent(38);
		expect(std::tuple{own.ons, own.offs, other.ons, other.offs}).to_equal(std::tuple{1, 1, 0, 0});
	});

	it("stops the note a row sounds when a batch drops the row", ${
		spec::SongFixture f = spec::make_midi_song();
		add_note(*row_of(f, *f.clip, 64), 24, 96);
		settled(f);
		const Playing playing{f};
		play_until(40);
		{
			// The whole deletion held: its own stop ends the note, and the take that drops the row finds it ended
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			const AudioExcludedSection held;
			alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
			int32_t index = 0;
			static_cast<void>(f.clip->getNoteRowForYNote(64, &index));
			f.clip->deleteNoteRow(setupModelStackWithTimelineCounter(memory, f.song, f.clip), index);
		}
		static_cast<void>(end_pass(f));
		start_window(f);
		expect(notes_sent(64)).to_equal(NotesSent{.ons = 1, .offs = 1});
	});

	it("adds a row to a playing melodic clip without holding the render", ${
		spec::SongFixture f = spec::make_midi_song();
		settled(f);
		const int32_t length = f.clip->loopLength();
		const Playing playing{f};
		play_until(40);
		const uint32_t held = deluge_model_edits_held();
		add_note(*row_of(f, *f.clip, 70), 24);
		const uint32_t holds = deluge_model_edits_held() - held;
		static_cast<void>(end_pass(f));
		play_until(length + 30);
		expect(std::tuple{holds, note_ons_sent(70)}).to_equal(std::tuple{0u, 1});
	});

	it("deletes a row from a playing melodic clip holding the render only for its stop", ${
		spec::SongFixture f = spec::make_midi_song();
		add_note(*row_of(f, *f.clip, 70), 24);
		settled(f);
		const Playing playing{f};
		play_until(40);
		const uint32_t held = deluge_model_edits_held();
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
			int32_t index = 0;
			static_cast<void>(f.clip->getNoteRowForYNote(70, &index));
			f.clip->deleteNoteRow(setupModelStackWithTimelineCounter(memory, f.song, f.clip), index);
		}
		expect(deluge_model_edits_held() - held).to_equal(0u);
	});

	it("binds no set of a row deleted before its clip's launch", ${
		spec::SongFixture f = spec::make_synth_song();
		for (const int32_t y : {60, 62}) {
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			static_cast<void>(row_of(f, *f.clip, y)->params().getOrCreateExpressionParamSet());
		}
		settled(f);
		deluge::players::ActiveClipSets& sets = static_cast<Instrument*>(f.clip->output)->active_sets();
		const auto bound_on_render = [&] {
			deluge::memory::noteRenderBlock(true);
			sets.bind(f.clip);
			const int32_t bound = sets.rows_bound();
			deluge::memory::noteRenderBlock(false);
			return bound;
		};
		const int32_t before = bound_on_render();
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
			int32_t index = 0;
			static_cast<void>(f.clip->getNoteRowForYNote(62, &index));
			f.clip->deleteNoteRow(setupModelStackWithTimelineCounter(memory, f.song, f.clip), index);
		}
		expect(std::tuple{before, bound_on_render()}).to_equal(std::tuple{2, 1}); // before the batch dropping it
	});

	it("holds nothing for a kit's row-list edit", ${
		spec::SongFixture f = spec::make_kit_song();
		settled(f);
		const Playing playing{f};
		play_until(40);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		const uint32_t held = deluge_model_edits_held();
		int32_t index = 0;
		static_cast<void>(f.clip->createNewNoteRowForKit(stack, false, &index));
		expect(deluge_model_edits_held() - held).to_equal(0u);
	});

	it("renders a sounding drum through a row insert above it, holding nothing", ${
		// The kit's blocks after its sound drum has sounded a while: with a row inserted at the list's start, before
		// the drum's (its slot moves up one), rendering before the insert's batch is published and after it is taken;
		// and with no insert
		const auto block = [](bool insert) {
			spec::SongFixture f = spec::make_kit_song();
			SoundDrum* drum = spec::add_drum<SoundDrum>(f);
			deluge::edits::settingFor(*drum, "osc1/type", Value::make_text("saw"));
			add_note(f.clip->noteRows[0], 0, 192);
			launched(f);
			settled(f);
			const Playing playing{f};
			play_until(24);
			const uint32_t held = deluge::heldStructuralEdits(deluge::StructuralContainer::ORDERED_POS_VECTOR);
			if (insert) {
				alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
				int32_t index = 0;
				static_cast<void>(f.clip->createNewNoteRowForKit(
				    setupModelStackWithTimelineCounter(memory, f.song, f.clip), true, &index));
			}
			const uint32_t held_after = deluge::heldStructuralEdits(deluge::StructuralContainer::ORDERED_POS_VECTOR);
			const uint32_t faults = deluge::render_row_list_read_faults();
			std::vector<int32_t> words;
			for (int32_t block = 0; block < 16; ++block) {
				if (insert && block == 2) {
					static_cast<void>(end_pass(f)); // two blocks rendered with the insert's batch not yet published
				}
				std::array<StereoSample, kWindowFrames> buffer{};
				alignas(ModelStack) char memory[MODEL_STACK_MAX_SIZE];
				deluge::memory::noteRenderBlock(true);
				f.song->live.rows.take(*f.song);
				f.clip->output->renderOutput(setupModelStackWithSong(memory, f.song), buffer, nullptr, 0, 0, false,
				                             true);
				deluge::memory::noteRenderBlock(false);
				for (const StereoSample& sample : buffer) {
					words.push_back(sample.l.raw());
					words.push_back(sample.r.raw());
				}
			}
			return std::tuple{words, held_after - held, deluge::render_row_list_read_faults() - faults};
		};
		const auto [plain, plain_held, plain_faults] = block(false);
		const auto [moved, moved_held, moved_faults] = block(true);
		expect(moved_held).to_equal(0u);
		expect(moved_faults).to_equal(0u);
		expect(std::ranges::count(plain, 0)).to_be_less_than(std::ssize(plain)); // the drum sounds
		expect(moved).to_equal(plain);
	});
	it("reads a playing clip's rows off the render without reading its players unheld", ${
		spec::SongFixture f = spec::make_midi_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 24, 48);
		settled(f);
		const Playing playing{f};
		play_until(40);
		const uint32_t reads = deluge::players::rowPlayReadsUnheld();
		static_cast<void>(deluge::players::row_sounding(*f.clip, *row));
		static_cast<void>(deluge::players::rows_ticks_behind_view(*f.clip));
		static_cast<void>(deluge::players::row_ignore_note_ons_before(*f.clip, *row));
		expect(deluge::players::rowPlayReadsUnheld() - reads).to_equal(0u);
	});

	it("reads a row of a clip its instrument does not play with the render held", _ {
		spec::SongFixture f = spec::make_synth_song();
		static_cast<void>(spec::add_session_synth(f, "second"));
		InstrumentClip& other = second_clip(f);
		NoteRow* row = row_of(f, other, 60);
		add_note(*row, 24);
		settled(f);
		const uint32_t reads = deluge::players::rowPlayReadsUnheld();
		const deluge::players::RowPlayView view = deluge::players::row_play_view(other, *row);
		expect(std::tuple{view.id, deluge::players::rowPlayReadsUnheld() - reads})
		    .to_equal(std::tuple{*row->heard_row_id(), 0u});
	});

	it("gives a kit row made while its clip plays a player once the render takes its batch", ${
		spec::SongFixture f = spec::make_kit_song();
		static_cast<void>(spec::add_drum<GateDrum>(f));
		add_note(f.clip->noteRows[0], 24);
		settled(f);
		const Playing playing{f};
		play_until(40);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		int32_t index = 0;
		const NoteRow* made = f.clip->createNewNoteRowForKit(stack, false, &index);
		static_cast<void>(end_pass(f));
		start_window(f);
		const AudioExcludedSection held; // the players are read held: the render may be rewriting them
		const deluge::players::RowPlayer* player = f.clip->player().find(*made);
		expect(player != nullptr ? player->id : NoteRowId{}).to_equal(*made->heard_row_id());
	});

	it("tells a playing row to pass over a note recorded live at the next grid line, writing its player held", ${
		spec::SongFixture f = spec::make_midi_song();
		f.clip->setLoopLength(384);
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 24);
		settled(f);
		const RecordingLive recording{f, 5};
		const int32_t grid = recording.grid();
		const Playing playing{f};
		const RecordingLive::Recording recorded = RecordingLive::record();
		play_until(2 * grid + (3 * grid / 4)); // past the grid's middle: the note is placed at the next line
		const uint32_t unheld = deluge::players::rowPlayWritesUnheld();
		live_note(f, 60, true);
		live_note(f, 60, false); // lifted before the line: the note's end is not recorded there
		const uint32_t ignored = deluge::players::row_ignore_note_ons_before(*f.clip, *row);
		const uint32_t writes_unheld = deluge::players::rowPlayWritesUnheld() - unheld;
		expect(std::tuple{ignored, writes_unheld}).to_equal(std::tuple{static_cast<uint32_t>(3 * grid + 1), 0u});
	});

	it("leaves a note recorded onto a muted row to its pad's release, the row's player never sounding it", ${
		// The held note is the instrument's, not the render's: no take ends it, before the mute fix or after
		spec::SongFixture f = spec::make_midi_song();
		f.clip->setLoopLength(384);
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 300);
		deluge::edits::toggle_row_mute(*f.clip, *row, *f.song);
		settled(f);
		const RecordingLive recording{f, 5};
		const int32_t grid = recording.grid();
		const Playing playing{f};
		const RecordingLive::Recording recorded = RecordingLive::record();
		play_until(2 * grid);
		live_note(f, 60, true);
		static_cast<void>(end_pass(f));
		play_until(4 * grid);
		static_cast<void>(end_pass(f));
		play_until(6 * grid); // the pad still held
		const NotesSent sent = notes_sent(60);
		const auto notes = static_cast<int32_t>(std::ssize(row->notes()));
		const bool sounding = sounding_held(*f.clip, *row);
		const bool muted = row->muted();
		live_note(f, 60, false);
		expect(std::tuple{sent.ons, sent.offs, notes, sounding, muted}).to_equal(std::tuple{1, 0, 2, false, true});
	});

	it("knows a publishing gone with its song from one that lives", _ {
		spec::SongFixture f = spec::make_midi_song();
		const deluge::model::RowPublishing* gone = nullptr;
		{
			const deluge::model::RowPublishing publishing;
			gone = &publishing;
		}
		const std::tuple got{deluge::model::RowPublishing::is_live(gone),
		                     deluge::model::RowPublishing::is_live(&f.song->live.rows)};
		expect(got).to_equal(std::tuple{false, true});
	});
});
// clang-format on

DELUGE_SPEC(row_players_spec, row_players)
