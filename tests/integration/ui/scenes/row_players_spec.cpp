// A clip's rows as the render plays them through its clip player: one row player per row of the clip's published
// table, keyed by the row's id, taken with the table.

#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/clip/clip_array.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/edits/edit.h"
#include "model/edits/kit_row_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_mute.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/note/row_publication.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/arpeggiator.h"
#include "processing/players/active_clip_sets.h"
#include "processing/players/clip_player.h"
#include "processing/players/row_player.h"
#include "processing/sound/sound_drum.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "util/misc.h"
#include "util/render_model_writes.h"

#include "support/row_playing.h"
#include "support/song_fixture.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <tuple>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace spec = deluge::ui::scenes::spec;
using namespace spec::row_playing;
using deluge::project::NoteRowId;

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

	it("carries a kit row's params and drum from the take", ${
		spec::SongFixture f = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		add_note(f.clip->noteRows[0], 24);
		settled(f);
		const deluge::players::RowPlayer* row = f.clip->player().row_player_of(*drum);
		expect(row->params).to_equal(&f.clip->noteRows[0].params_box());
	});

	it("finds a sound drum's played params through its row player on the render", ${
		const deluge::players::ScopedKitRowsUnwalked unwalked;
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
		const deluge::players::ScopedKitRowsUnwalked unwalked;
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
		const deluge::players::ScopedKitRowsUnwalked unwalked;
		spec::SongFixture f = spec::make_kit_song();
		static_cast<void>(spec::add_drum<SoundDrum>(f));
		add_note(f.clip->noteRows[0], 0, 24);
		settled(f);
		const uint32_t faults = deluge::render_row_list_read_faults();
		const Playing playing{f};
		play_until(48);
		expect(deluge::render_row_list_read_faults() - faults).to_equal(0u);
	});

	it("ends a dropped kit row's note on its drum at the take", ${
		const deluge::players::ScopedKitRowsUnwalked unwalked;
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			drum->setNote(36);
		}
		add_note(f.clip->noteRows[0], 0, 96);
		launched(f);
		settled(f);
		const Playing playing{f};
		play_until(40);
		{
			// As a row's deletion does: unrecorded, the render held off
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
		const deluge::players::ScopedKitRowsUnwalked unwalked;
		spec::SongFixture f = spec::make_kit_song();
		MIDIDrum* drum = spec::add_drum<MIDIDrum>(f);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			drum->setNote(36);
		}
		add_note(f.clip->noteRows[0], 0, 96);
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
		const NotesSent sent = notes_sent(36);
		expect(std::tuple{sent.ons, sent.offs}).to_equal(std::tuple{1, 1});
	});

	it("keeps the kit arp's held note on its drum across a row move", ${
		const deluge::players::ScopedKitRowsUnwalked unwalked;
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
		expect(std::tuple{other.ons, other.offs}).to_equal(std::tuple{0, 0});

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
		expect(player.slot_of(*player.row_player_of(*first))).to_equal(1);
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

	it("counts a render reach into a melodic clip's row list", _ {
		spec::SongFixture f = spec::make_midi_song();
		add_note(*row_of(f, *f.clip, 60), 24);
		settled(f);
		const uint32_t reads = deluge::render_row_list_reads();
		const deluge::players::RowPlayer& row = *f.clip->player().row_player(*f.clip->noteRows[0].heard_row_id());
		const NoteRow* found = nullptr;
		{
			const deluge::RenderReadProbe probe; // the reach is the leg's: it counts, and fails no audit
			deluge::memory::noteRenderBlock(true);
			found = f.clip->player().model_row_of(row);
			deluge::memory::noteRenderBlock(false);
		}
		const std::tuple got{found, deluge::render_row_list_reads() - reads};
		expect(got).to_equal(std::tuple{static_cast<const NoteRow*>(nullptr), 1u});
	});

	it("finds a kit row's model row on the render", _ {
		spec::SongFixture f = spec::make_kit_song();
		static_cast<void>(spec::add_drum<GateDrum>(f));
		add_note(f.clip->noteRows[0], 24);
		settled(f);
		const uint32_t faults = deluge::render_row_list_read_faults();
		const deluge::players::RowPlayer& row = *f.clip->player().row_player(*f.clip->noteRows[0].heard_row_id());
		deluge::memory::noteRenderBlock(true);
		const NoteRow* found = f.clip->player().model_row_of(row);
		deluge::memory::noteRenderBlock(false);
		const std::tuple got{found, deluge::render_row_list_read_faults() - faults};
		expect(got).to_equal(std::tuple{static_cast<const NoteRow*>(&f.clip->noteRows[0]), 0u});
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
		expect(std::tuple{deluge::render_row_list_read_faults() - faults, note_ons_sent(60)}).to_equal(std::tuple{0u, 2});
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
			// As a row's deletion does: unrecorded, the render held off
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

	it("holds the render for a kit's row-list edit", ${
		spec::SongFixture f = spec::make_kit_song();
		settled(f);
		const Playing playing{f};
		play_until(40);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		const uint32_t held = deluge_model_edits_held();
		int32_t index = 0;
		static_cast<void>(f.clip->createNewNoteRowForKit(stack, false, &index));
		expect(deluge_model_edits_held() - held).to_equal(2u); // its insert, then its record's bind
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

	it("gives a kit row made while its clip plays a player before the render takes it", ${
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
		const AudioExcludedSection held; // the players are read held: the render may be rewriting them
		const deluge::players::RowPlayer* player = f.clip->player().find(*made);
		expect(player != nullptr ? player->id : NoteRowId{}).to_equal(*made->heard_row_id());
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
