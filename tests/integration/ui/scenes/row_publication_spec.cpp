// An instrument clip's rows as the render plays them: each clip's records published as one table, an operation's
// tables handed over as one batch the render takes whole at the start of a window.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/channel/instance_copy.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/note/row_publication.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "model/topology/render_walk.h"
#include "model/topology/topology_generation.h"
#include "model/topology/topology_publication.h"
#include "model/topology/topology_snapshot.h"
#include "model/topology/track_table.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "project/doc_note_row.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/note.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "storage/storage_manager.h"
#include "support/card_access.h"
#include "support/current_song.h"
#include "support/instrument_clip_behaviour.h"
#include "support/instrument_clip_rig.h"
#include "support/midi_out_tap.h"
#include "support/song_fixture.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"
#include "util/render_model_writes.h"
#include "util/structural_edit_probe.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace spec = deluge::ui::scenes::spec;
using deluge::model::ClipRows;
using deluge::model::played_rows;

/// @return @p clip's row for @p y, made if it has none.
NoteRow* row_of(spec::SongFixture& f, InstrumentClip& clip, int32_t y) {
	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, &clip);
	return clip.getOrCreateNoteRowForYNote(y, stack)->getNoteRow();
}

/// Adds a note at @p pos to @p row, six ticks long, as a user's edit no step holds.
void add_note(NoteRow& row, int32_t pos) {
	const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
	if (const auto at = row.write_notes().insert_sorted(pos)) {
		row.write_notes()[static_cast<std::size_t>(*at)] = deluge::project::new_note(pos, 6, static_cast<uint8_t>(90));
	}
}

/// The block a render window runs.
constexpr size_t kWindowFrames = 128;

/// @brief @p f's song playing on the internal clock from its start for the scope, stopped on exit.
struct Playing {
	spec::QuietAudio quiet;
	explicit Playing(spec::SongFixture& f) {
		deluge::test::make_current(f.song);
		playbackHandler.playbackState = 0;
		playbackHandler.recording = RecordingMode::OFF;
		AudioEngine::audioSampleTimer = 10 * 44100;
		playbackHandler.timeNextTimerTickBig = 0;
		playbackHandler.timeLastTimerTickBig = 0;
		playbackHandler.lastTimerTickActioned = 0;
		playbackHandler.nextTimerTickScheduled = 0;
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		spec::midi_out::clear();
	}
	Playing(const Playing&) = delete;
	Playing& operator=(const Playing&) = delete;
	~Playing() { playbackHandler.endPlayback(); }
};

/// @brief Renders windows, each taking the waiting batch first as the render does, until the clock has actioned
///        @p tick.
void play_until(int64_t tick) {
	for (int32_t i = 0; i < 1 << 20 && playbackHandler.getActualSwungTickCount() < tick; ++i) {
		AudioEngine::audioSampleTimer += kWindowFrames;
		deluge::memory::noteRenderBlock(true);
		currentSong->live.rows.take(*currentSong);
		size_t frames = kWindowFrames;
		AudioEngine::tickSongFinalizeWindows(frames);
		deluge::memory::noteRenderBlock(false);
	}
}

/// @return How many note-ons the MIDI out sent since the last call, @p pitch's alone.
int32_t note_ons_sent(int32_t pitch) {
	std::istringstream bytes{spec::midi_out::take()};
	int32_t count = 0;
	std::string status;
	std::string key;
	while (bytes >> status) {
		if (status.size() == 2 && status[0] == '9' && bytes >> key && std::stoi(key, nullptr, 16) == pitch) {
			count++;
		}
	}
	return count;
}

namespace ib = deluge::ui::test::ic_behaviour;
namespace ic = deluge::ui::test::instrument_clip;
namespace cn = deluge::ui::test::clip_note;

/// How many notes a long row holds: as many as a dense take's row.
constexpr int32_t kLongRowNotes = 2000;

/// @brief Fills the clip scene's pad row @p y with kLongRowNotes one-tick notes past the pads shown, the clip made long
///        enough to hold them, and publishes the clip and the scene's topology.
NoteRow& long_row(uint8_t y) {
	InstrumentClip& clip = ib::Run::clip();
	const int32_t pitch = clip.getYNoteFromYDisplay(y, currentSong);
	NoteRow* row = clip.getNoteRowForYNote(pitch);
	const int32_t from = kDisplayWidth * ib::Run::zoom();
	clip.setLoopLength(std::max(clip.loopLength(), from + 2 * kLongRowNotes));
	{
		const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
		for (int32_t i = 0; i < kLongRowNotes; ++i) {
			const int32_t pos = from + 2 * i;
			if (const auto at = row->write_notes().insert_sorted(pos)) {
				row->write_notes()[static_cast<std::size_t>(*at)] =
				    deluge::project::new_note(pos, 1, static_cast<uint8_t>(90));
			}
		}
	}
	currentSong->live.rows.mark(deluge::project::ClipId{clip.id()}, std::nullopt);
	currentSong->live.rows.settle(*currentSong);
	deluge::bridge::refresh_topology_if_dirty(); // the scene's set-up, all published before the edit
	return *row;
}

/// @return The first pad column of @p row with no note on it shown, or -1.
int32_t empty_column(const NoteRow& row) {
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		const int32_t pos = currentSong->persistentView.xScroll[NAVIGATION_CLIP] + x * ib::Run::zoom();
		const int32_t i = row.notes().first_at_or_after(pos);
		if (i >= std::ssize(row.notes()) || row.notes()[i].pos >= pos + ib::Run::zoom()) {
			return x;
		}
	}
	return -1;
}

/// @return The first pad column of @p row a note starts on, or -1.
int32_t note_column(const NoteRow& row) {
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		const int32_t pos = currentSong->persistentView.xScroll[NAVIGATION_CLIP] + x * ib::Run::zoom();
		const int32_t i = row.notes().first_at_or_after(pos);
		if (i < std::ssize(row.notes()) && row.notes()[i].pos == pos) {
			return x;
		}
	}
	return -1;
}

/// The end of a service pass: the changed rows handed over.
bool end_pass(spec::SongFixture& f) {
	return f.song->live.rows.publish(*f.song);
}

/// The start of a render window: the waiting batch taken.
void start_window(spec::SongFixture& f) {
	deluge::memory::noteRenderBlock(true);
	f.song->live.rows.take(*f.song);
	deluge::memory::noteRenderBlock(false);
}

/// @return How many notes the render plays for @p row.
std::size_t played_notes_of(const NoteRow& row) {
	const deluge::project::DocNoteRow* played = row.played_record();
	return played != nullptr ? played->notes.size() : 0;
}

/// @return @p f's second session clip (spec::add_session_synth()'s).
InstrumentClip& second_clip(spec::SongFixture& f) {
	ClipArray& clips = f.song->live.clips.session_clips;
	for (int32_t i = 0; i < static_cast<int32_t>(clips.size()); ++i) {
		if (clips[static_cast<std::size_t>(i)] != f.clip) {
			return *static_cast<InstrumentClip*>(clips[static_cast<std::size_t>(i)]);
		}
	}
	return *f.clip;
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

/// Starts from a song whose rows are all published and taken.
void settled(spec::SongFixture& f) {
	f.song->live.rows.settle(*f.song);
}

/// The end of a service pass whose jobs changed the topology: its snapshot and table rebuilt, and handed over with
/// the pass's batch.
void end_topology_pass(spec::SongFixture& f) {
	deluge::bridge::refresh_topology_if_dirty(*f.song);
	(void)f.song->live.rows.publish(*f.song);
}

/// A MIDI track with no clip, added to @p f's song in one operation.
Output* add_midi_track(spec::SongFixture& f) {
	Instrument* const track = StorageManager::createNewNonAudioInstrument(OutputType::MIDI_OUT, 5, 0);
	f.song->addOutput(track);
	return track;
}

/// Whether an interaction-tier walk over @p f's outputs visits @p output.
bool walk_visits(spec::SongFixture& f, const Output* output) {
	bool found = false;
	deluge::model::for_each_output(*f.song, [&](const Output& each) { found = found || &each == output; });
	return found;
}

/// @p f's song current, everything it holds published and taken.
void current_and_settled(spec::SongFixture& f) {
	deluge::test::make_current(f.song);
	end_topology_pass(f);
	start_window(f);
}

} // namespace

// clang-format off
describe row_publication("an instrument clip's rows, published to the render one batch per pass", ${
	it("publishes a row's notes at the end of the pass that wrote them", _ {
		spec::SongFixture f = spec::make_synth_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		settled(f);
		add_note(*row, 12);
		const std::size_t before = played_notes_of(*row);
		expect(end_pass(f)).to_equal(true);
		const std::size_t staged = played_notes_of(*row);
		start_window(f);
		expect(std::tuple{before, staged, played_notes_of(*row)}).to_equal(std::tuple{std::size_t{0}, std::size_t{0}, std::size_t{1}});
	});

	it("shares every row the pass left alone", _ {
		spec::SongFixture f = spec::make_synth_song();
		for (const int32_t y : {60, 62, 64}) {
			static_cast<void>(row_of(f, *f.clip, y)); // each make moves the rows made before it
		}
		NoteRow* low = f.clip->getNoteRowForYNote(60);
		NoteRow* mid = f.clip->getNoteRowForYNote(62);
		NoteRow* high = f.clip->getNoteRowForYNote(64);
		settled(f);
		const deluge::project::DocNoteRow* mid_before = mid->played_record();
		const deluge::project::DocNoteRow* high_before = high->played_record();
		add_note(*low, 12);
		static_cast<void>(end_pass(f));
		start_window(f);
		expect(std::tuple{mid->played_record() == mid_before, high->played_record() == high_before, played_notes_of(*low)})
		    .to_equal(std::tuple{true, true, std::size_t{1}});
	});

	it("lands an operation over two clips in one take", _ {
		spec::SongFixture f = spec::make_synth_song();
		static_cast<void>(spec::add_session_synth(f, "SECOND"));
		InstrumentClip& other = second_clip(f);
		NoteRow* mine = row_of(f, *f.clip, 60);
		NoteRow* theirs = row_of(f, other, 60);
		settled(f);
		add_note(*mine, 12);
		add_note(*theirs, 24);
		static_cast<void>(end_pass(f));
		const std::tuple before{played_notes_of(*mine), played_notes_of(*theirs)};
		start_window(f);
		expect(std::tuple{before, std::tuple{played_notes_of(*mine), played_notes_of(*theirs)}})
		    .to_equal(std::tuple{std::tuple{std::size_t{0}, std::size_t{0}}, std::tuple{std::size_t{1}, std::size_t{1}}});
	});

	it("holds a pass's changes back while the last batch is untaken, and hands them over at the next", _ {
		spec::SongFixture f = spec::make_synth_song();
		static_cast<void>(spec::add_session_synth(f, "SECOND"));
		InstrumentClip& other = second_clip(f);
		NoteRow* mine = row_of(f, *f.clip, 60);
		NoteRow* theirs = row_of(f, other, 60);
		settled(f);
		const uint32_t held = f.song->live.rows.passes_held_back();
		add_note(*mine, 12);
		static_cast<void>(end_pass(f));
		add_note(*theirs, 24);
		const bool second = end_pass(f);
		start_window(f);
		const std::tuple first_take{played_notes_of(*mine), played_notes_of(*theirs)};
		static_cast<void>(end_pass(f));
		start_window(f);
		expect(std::tuple{second, f.song->live.rows.passes_held_back() - held, first_take, played_notes_of(*theirs)})
		    .to_equal(std::tuple{false, uint32_t{1}, std::tuple{std::size_t{1}, std::size_t{0}}, std::size_t{1}});
	});

	it("withdraws a waiting batch naming a clip that goes, and hands its other clips over at the next pass", _ {
		spec::SongFixture f = spec::make_synth_song();
		static_cast<void>(spec::add_session_synth(f, "SECOND"));
		InstrumentClip& other = second_clip(f);
		NoteRow* mine = row_of(f, *f.clip, 60);
		NoteRow* theirs = row_of(f, other, 60);
		settled(f);
		add_note(*mine, 12);
		add_note(*theirs, 24);
		const ClipRows* theirs_before = played_rows(other);
		static_cast<void>(end_pass(f));
		f.song->live.rows.gone(other);
		start_window(f);
		const std::size_t withdrawn = played_notes_of(*mine);
		static_cast<void>(end_pass(f));
		start_window(f);
		expect(std::tuple{withdrawn, played_notes_of(*mine), played_rows(other) == theirs_before, played_notes_of(*theirs)})
		    .to_equal(std::tuple{std::size_t{0}, std::size_t{1}, true, std::size_t{0}});
	});

	it("publishes a new clip's rows in the pass that made them", _ {
		spec::SongFixture f = spec::make_synth_song();
		settled(f);
		static_cast<void>(spec::add_session_synth(f, "SECOND"));
		InstrumentClip& other = second_clip(f);
		NoteRow* row = row_of(f, other, 60);
		add_note(*row, 24);
		static_cast<void>(end_pass(f));
		start_window(f);
		expect(std::tuple{played_rows(other) != nullptr, played_notes_of(*row)}).to_equal(std::tuple{true, std::size_t{1}});
	});

	it("counts a render read of a row's record, and reads the published row instead", _ {
		spec::SongFixture f = spec::make_synth_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		settled(f);
		add_note(*row, 12); // the model's, not yet published
		const uint32_t before = deluge::render_row_reads();
		std::size_t read = 0;
		{
			const deluge::RenderReadProbe probe{deluge::RenderReadProbe::Reads::Published};
			deluge::memory::noteRenderBlock(true);
			read = row->notes().size();
			deluge::memory::noteRenderBlock(false);
		}
		expect(std::tuple{deluge::render_row_reads() - before, read}).to_equal(std::tuple{uint32_t{1}, std::size_t{0}});
	});

	it("reads a bound row its clip has published nothing of as empty on the render", _ {
		spec::SongFixture f = spec::make_synth_song();
		settled(f);
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 12);
		std::size_t read = 0;
		{
			const deluge::RenderReadProbe probe{deluge::RenderReadProbe::Reads::Published};
			deluge::memory::noteRenderBlock(true);
			read = row->notes().size();
			deluge::memory::noteRenderBlock(false);
		}
		expect(std::tuple{row->played_record() == nullptr, read}).to_equal(std::tuple{true, std::size_t{0}});
	});

	it("plays a row's note added this pass only after the take", _ {
		spec::SongFixture f = spec::make_midi_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		settled(f);
		const int32_t length = f.clip->loopLength();
		const uint32_t faults = deluge::render_row_read_faults();
		const Playing playing{f};
		add_note(*row, 24);
		play_until(30);
		const int32_t unpublished = note_ons_sent(60);
		static_cast<void>(end_pass(f));
		play_until(length + 30);
		expect(std::tuple{unpublished, note_ons_sent(60), deluge::render_row_read_faults() - faults})
		    .to_equal(std::tuple{0, 1, uint32_t{0}});
	});

	it("plays a note an edit adds just ahead of the play position in the loop it was added in", _ {
		spec::SongFixture f = spec::make_midi_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		settled(f);
		const Playing playing{f};
		play_until(48);
		static_cast<void>(note_ons_sent(60));
		const auto ahead = static_cast<int32_t>(playbackHandler.getActualSwungTickCount() + 48);
		add_note(*row, ahead);
		f.clip->expectEvent(); // as an edit does
		play_until(playbackHandler.getActualSwungTickCount() + 6); // the render runs before the pass ends
		static_cast<void>(end_pass(f));
		play_until(ahead + 24);
		expect(note_ons_sent(60)).to_equal(1);
	});

	it("adds a note on a long row without holding the render", _ {
		ib::Run r{ic::SongKind::SYNTH};
		NoteRow& row = long_row(r.rows.r1);
		const int32_t x = empty_column(row);
		expect(x).not_().to_equal(-1);
		const auto notes = std::ssize(row.notes());
		const uint32_t held = deluge_model_edits_held();
		r.play(cn::Steps{}.down(static_cast<uint8_t>(x), r.rows.r1).wait(30).up(static_cast<uint8_t>(x), r.rows.r1));
		expect(std::tuple{deluge_model_edits_held() - held, std::ssize(row.notes()) - notes})
		    .to_equal(std::tuple{uint32_t{0}, std::ptrdiff_t{1}});
	});

	it("moves a row's notes without holding the render", _ {
		ib::Run r{ic::SongKind::SYNTH};
		NoteRow& row = long_row(r.rows.r1);
		const int32_t x = note_column(row);
		expect(x).not_().to_equal(-1);
		const int32_t pos = currentSong->persistentView.xScroll[NAVIGATION_CLIP] + x * ib::Run::zoom();
		const uint32_t held = deluge_model_edits_held();
		r.play(cn::Steps{}
		           .down(static_cast<uint8_t>(x), r.rows.r1)
		           .wait(120)
		           .turn_holding(deluge::ui::shell::ButtonId::XEnc, deluge::ui::widgets::core::EncoderRole::Horizontal, 1)
		           .up(static_cast<uint8_t>(x), r.rows.r1));
		expect(std::tuple{deluge_model_edits_held() - held, row.notes()[row.notes().first_at_or_after(pos)].pos})
		    .to_equal(std::tuple{uint32_t{0}, pos + 1});
	});

	it("plays nothing from a row a row-list edit added until its batch is taken", _ {
		spec::SongFixture f = spec::make_midi_song();
		settled(f);
		const int32_t length = f.clip->loopLength();
		const uint32_t faults = deluge::render_row_read_faults();
		const Playing playing{f};
		add_note(*row_of(f, *f.clip, 64), 24);
		play_until(30);
		const int32_t unpublished = note_ons_sent(64);
		static_cast<void>(end_pass(f));
		play_until(length + 30);
		expect(std::tuple{unpublished, note_ons_sent(64), deluge::render_row_read_faults() - faults})
		    .to_equal(std::tuple{0, 1, uint32_t{0}});
	});

	it("binds a clone's rows to the clone's own records", _ {
		spec::SongFixture f = spec::make_synth_song();
		add_note(*row_of(f, *f.clip, 60), 12);
		add_note(*row_of(f, *f.clip, 64), 24);
		settled(f);
		alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		{
			const deluge::project::LaneWriteScope fresh{deluge::project::LaneWrite::Fresh};
			expect(f.clip->clone(stack, false)).to_equal(Error::NONE);
		}
		auto* clone = static_cast<InstrumentClip*>(stack->getTimelineCounter());
		expect(deluge::channel::note_made_clip(*clone, deluge::model::ClipList::ARRANGEMENT_ONLY, 0,
		                                       deluge::channel::MadeKind::TAKE))
		    .to_equal(true);
		deluge::channel::hand_in_made_clips(*f.song);
		settled(f);
		const ClipRows* own = played_rows(*clone);
		std::size_t own_rows = 0;
		for (std::size_t i = 0; own != nullptr && i < clone->noteRows.size(); ++i) {
			const NoteRow& row = clone->noteRows[i];
			const deluge::project::DocNoteRow* published = own->find(row.record_address(), *row.heard_row_id(), i);
			if (published != nullptr && row.played_record() == published) {
				own_rows++;
			}
		}
		expect(std::tuple{own_rows, clone->noteRows.size()}).to_equal(std::tuple{std::size_t{2}, std::size_t{2}});
	});

	it("finds a published row stale when its record's notes change with no mark", _ {
		spec::SongFixture f = spec::make_synth_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 12);
		settled(f);
		auto* record = const_cast<deluge::project::DocNoteRow*>(row->record_address()); // a write path no mark reaches
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			if (const auto at = record->notes.insert_sorted(36)) {
				record->notes[static_cast<std::size_t>(*at)] = deluge::project::new_note(36, 6, static_cast<uint8_t>(90));
			}
		}
		expect(f.song->live.rows.check(*f.song)).to_equal(1);
	});

	it("finds every published row equal to its record after a note's add, its undo and its redo", _ {
		ib::Run r{ic::SongKind::SYNTH};
		const std::size_t notes = ib::Run::notes().size();
		r.play(cn::Steps{}.down(0, r.rows.r1).wait(30).up(0, r.rows.r1));
		currentSong->live.rows.settle(*currentSong);
		const std::tuple added{currentSong->live.rows.check(*currentSong), ib::Run::notes().size() - notes};
		actionLogger.undo();
		currentSong->live.rows.settle(*currentSong);
		const std::tuple undone{currentSong->live.rows.check(*currentSong), ib::Run::notes().size() - notes};
		actionLogger.redo();
		currentSong->live.rows.settle(*currentSong);
		const std::tuple redone{currentSong->live.rows.check(*currentSong), ib::Run::notes().size() - notes};
		expect(std::tuple{added, undone, redone})
		    .to_equal(std::tuple{std::tuple{0, std::size_t{1}}, std::tuple{0, std::size_t{0}}, std::tuple{0, std::size_t{1}}});
	});

	it("plays a clip made and launched in the same pass from its first window", _ {
		spec::SongFixture f = spec::make_midi_song();
		add_note(*row_of(f, *f.clip, 60), 0);
		const uint32_t faults = deluge::render_row_read_faults();
		const Playing playing{f};
		static_cast<void>(end_pass(f));
		play_until(12);
		expect(std::tuple{note_ons_sent(60), deluge::render_row_read_faults() - faults})
		    .to_equal(std::tuple{1, uint32_t{0}});
	});

	it("publishes a marked clip made since the last commit before the commit hands it in", _ {
		spec::SongFixture f = spec::make_synth_song();
		add_note(*row_of(f, *f.clip, 60), 12);
		settled(f);
		InstrumentClip* clone = clone_of(f);
		expect(clone).not_().to_be_null();
		if (clone != nullptr) {
			expect(deluge::channel::note_made_clip(*clone, deluge::model::ClipList::ARRANGEMENT_ONLY, 0,
			                                       deluge::channel::MadeKind::TAKE))
			    .to_equal(true);
			settled(f);
			const ClipRows* own = played_rows(*clone);
			const NoteRow& row = clone->noteRows[0];
			expect(std::tuple{own != nullptr, own != nullptr && row.played_record() == own->find(row.record_address(), *row.heard_row_id(), 0)})
			    .to_equal(std::tuple{true, true});
			deluge::channel::hand_in_made_clips(*f.song);
			settled(f);
		}
	});

	it("counts a table retired while a row still plays from it", _ {
		spec::SongFixture f = spec::make_synth_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 12);
		settled(f);
		InstrumentClip* clone = clone_of(f); // plays its source's table until its own is taken
		expect(clone).not_().to_be_null();
		const uint32_t before = f.song->live.rows.retired_while_played();
		if (clone != nullptr) {
			expect(deluge::channel::note_made_clip(*clone, deluge::model::ClipList::ARRANGEMENT_ONLY, 0,
			                                       deluge::channel::MadeKind::TAKE))
			    .to_equal(true);
			f.song->live.rows.gone(*clone); // its mark withdrawn: nothing publishes it
			for (const int32_t pos : {24, 36, 48}) { // the third pass retires the batch that held the clone's table
				add_note(*row, pos);
				settled(f);
			}
		}
		const uint32_t retired = f.song->live.rows.retired_while_played() - before;
		if (clone != nullptr) {
			deluge::channel::hand_in_made_clips(*f.song);
			settled(f);
		}
		expect(retired).to_equal(uint32_t{1});
	});

	it("finds a row's published record by its id as well as its record", _ {
		deluge::project::DocNoteRow record{};
		ClipRows rows;
		rows.rows.push_back({.id = deluge::project::NoteRowId{1},
		                     .source = &record,
		                     .record = deluge::project::Shared<deluge::project::DocNoteRow>::make(record)});
		expect(std::tuple{rows.find(&record, deluge::project::NoteRowId{1}, 0) != nullptr,
		                  rows.find(&record, deluge::project::NoteRowId{2}, 0) != nullptr})
		    .to_equal(std::tuple{true, false});
	});

	it("keeps one mark per row however a pass interleaves its writes", _ {
		spec::SongFixture f = spec::make_synth_song();
		NoteRow* low = row_of(f, *f.clip, 60);
		NoteRow* high = row_of(f, *f.clip, 64);
		low = f.clip->getNoteRowForYNote(60); // the second make moved it
		settled(f);
		for (const int32_t pos : {12, 24, 36}) {
			add_note(*low, pos);
			add_note(*high, pos);
		}
		expect(f.song->live.rows.marks()).to_equal(std::size_t{2});
	});

	it("plays a note an edit adds just ahead of the play position, the edit asking for its events before its write", _ {
		spec::SongFixture f = spec::make_midi_song();
		NoteRow* row = row_of(f, *f.clip, 60);
		settled(f);
		const Playing playing{f};
		play_until(48);
		static_cast<void>(note_ons_sent(60));
		const auto ahead = static_cast<int32_t>(playbackHandler.getActualSwungTickCount() + 48);
		f.clip->expectEvent(); // as an edit may, before it writes
		add_note(*row, ahead);
		play_until(playbackHandler.getActualSwungTickCount() + 6); // the render runs before the pass ends
		static_cast<void>(end_pass(f));
		play_until(ahead + 24);
		expect(note_ons_sent(60)).to_equal(1);
	});

	it("finds every published row equal to its record once the song is settled", _ {
		spec::SongFixture f = spec::make_synth_song();
		add_note(*row_of(f, *f.clip, 60), 12);
		add_note(*row_of(f, *f.clip, 67), 36);
		settled(f);
		expect(f.song->live.rows.check(*f.song)).to_equal(0);
	});

	it("takes a pass's topology at the block's take, not at the pass end", _ {
		spec::SongFixture f = spec::make_synth_song();
		current_and_settled(f);
		const deluge::model::TopologySnapshot* before = deluge::model::published_topology();
		deluge::model::note_topology_change();
		end_topology_pass(f);
		expect(deluge::model::published_topology()).to_equal(before);
		start_window(f);
		expect(deluge::model::published_topology()).not_().to_equal(before);
		expect(deluge::model::published_generation()).to_equal(deluge::model::topology_generation());
		deluge::test::make_current(nullptr);
	});

	it("hands a held-back pass's topology over from the lists of the pass that hands it over", _ {
		spec::SongFixture f = spec::make_synth_song();
		current_and_settled(f);
		const uint32_t held = f.song->live.rows.passes_held_back();
		deluge::model::note_topology_change();
		end_topology_pass(f); // staged, not taken
		deluge::model::note_topology_change();
		end_topology_pass(f); // held back
		expect(f.song->live.rows.passes_held_back() - held).to_equal(1u);
		start_window(f);
		end_topology_pass(f);
		start_window(f);
		expect(deluge::model::published_generation()).to_equal(deluge::model::topology_generation());
		deluge::test::make_current(nullptr);
	});

	it("takes a staged batch before a retire republishes without its clip", _ {
		spec::SongFixture f = spec::make_synth_song();
		(void)spec::add_session_synth(f, "SYNT002");
		InstrumentClip& clip = second_clip(f);
		current_and_settled(f);
		expect(deluge::model::published_topology_names(&clip)).to_be_true();
		const uint32_t declined = deluge::model::batch_parts_declined();
		deluge::model::note_topology_change();
		end_topology_pass(f); // a snapshot naming the clip, staged
		const auto& clips = f.song->live.clips.session_clips;
		const auto at = std::ranges::find(clips, &clip);
		f.song->removeSessionClip(&clip, static_cast<int32_t>(at - clips.begin()), false, false);
		start_window(f);
		expect(deluge::model::published_topology_names(&clip)).to_be_false();
		expect(deluge::model::batch_parts_declined() - declined).to_equal(0u);
		deluge::test::make_current(nullptr);
	});

	it("hands a pass's topology and track table over without swapping either in at the pass end", _ {
		spec::SongFixture f = spec::make_synth_song();
		current_and_settled(f);
		const uint32_t topology = deluge::model::topology_direct_swaps();
		const uint32_t tracks = deluge::model::tracks_direct_swaps();
		deluge::model::note_topology_change();
		end_topology_pass(f);
		expect(std::tuple{deluge::model::topology_direct_swaps() - topology,
		                  deluge::model::tracks_direct_swaps() - tracks})
		    .to_equal(std::tuple{0u, 0u});
		start_window(f);
		deluge::test::make_current(nullptr);
	});

	it("takes a pass's new track with its rows in the same block", _ {
		spec::SongFixture f = spec::make_synth_song();
		current_and_settled(f);
		Output* const track = add_midi_track(f);
		end_topology_pass(f);
		start_window(f);
		expect(deluge::model::published_topology_names(track)).to_be_true();
		expect(deluge::model::published_tracks()->find(*track)).not_().to_be_null();
		deluge::test::make_current(nullptr);
	});

	it("walks an output an operation added before its pass ends", _ {
		spec::SongFixture f = spec::make_synth_song();
		current_and_settled(f);
		Output* const track = add_midi_track(f);
		expect(walk_visits(f, track)).to_be_true();
		expect(deluge::model::published_topology_names(track)).to_be_false();
		end_topology_pass(f);
		start_window(f);
		deluge::test::make_current(nullptr);
	});

	it("adds a track in an operation without swapping the topology or table in at its end", _ {
		spec::SongFixture f = spec::make_synth_song();
		current_and_settled(f);
		const uint32_t topology = deluge::model::topology_direct_swaps();
		const uint32_t tracks = deluge::model::tracks_direct_swaps();
		(void)add_midi_track(f);
		expect(std::tuple{deluge::model::topology_direct_swaps() - topology,
		                  deluge::model::tracks_direct_swaps() - tracks})
		    .to_equal(std::tuple{0u, 0u});
		end_topology_pass(f);
		start_window(f);
		deluge::test::make_current(nullptr);
	});

	it("promotes an incoming song with the outgoing song's batch still staged", _ {
		spec::SongFixture a = spec::make_synth_song();
		spec::SongFixture b = spec::make_synth_song();
		current_and_settled(a);
		const uint32_t unpublished = deluge::model::swaps_unpublished();
		deluge::model::note_topology_change();
		end_topology_pass(a); // a's batch, staged
		expect(deluge::model::incoming_held()).to_be_true(); // the staged slot holds a's snapshot
		deluge::test::make_current(b.song); // publishes b incoming and promotes it, as a load's swap does
		expect(deluge::model::published_topology()->song).to_equal(static_cast<const Song*>(b.song));
		expect(deluge::model::swaps_unpublished() - unpublished).to_equal(0u);
		deluge::test::make_current(nullptr);
	});
	it("publishes a song's rows while another song's incoming parts wait for its swap", _ {
		spec::SongFixture a = spec::make_synth_song();
		spec::SongFixture b = spec::make_synth_song();
		current_and_settled(a);
		expect(deluge::bridge::publish_incoming(*b.song)).to_equal(true);
		const uint32_t held = a.song->live.rows.passes_held_back();
		add_note(*row_of(a, *a.clip, 60), 12);
		end_topology_pass(a);
		start_window(a);
		expect(a.song->live.rows.passes_held_back() - held).to_equal(0u);
		expect(a.song->live.rows.check(*a.song)).to_equal(0);
		deluge::model::discard_incoming();
		deluge::test::make_current(nullptr);
	});

	it("keeps publishing a swapped-in song after the outgoing song's operation held its parts", _ {
		spec::SongFixture a = spec::make_synth_song();
		spec::SongFixture b = spec::make_synth_song();
		current_and_settled(a);
		expect(deluge::bridge::publish_incoming(*b.song)).to_equal(true);
		(void)add_midi_track(a); // an operation on the outgoing song while the swap is armed: its parts are held
		{
			const AudioExcludedSection section; // the swap, as doSongSwap makes it
			currentSong = b.song;
			deluge::model::promote_incoming(*b.song);
		}
		const uint32_t declined = deluge::model::batch_parts_declined();
		add_note(*row_of(b, *b.clip, 60), 12);
		end_topology_pass(b);
		start_window(b);
		add_note(*row_of(b, *b.clip, 67), 36);
		end_topology_pass(b);
		start_window(b);
		expect(deluge::model::batch_parts_declined() - declined).to_equal(0u);
		expect(b.song->live.rows.check(*b.song)).to_equal(0);
		deluge::test::make_current(nullptr);
	});
	it("quantizes a row whose notes wrap without holding the render", _ {
		spec::SongFixture f = spec::make_midi_song();
		f.clip->setLoopLength(192);
		NoteRow* row = row_of(f, *f.clip, 60);
		add_note(*row, 13);
		add_note(*row, 190);
		settled(f);
		const uint32_t held = deluge::heldStructuralEdits(deluge::StructuralContainer::ORDERED_POS_VECTOR);
		alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = deluge::bridge::row_stack_of(memory, *f.song, *f.clip, *row);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
			static_cast<void>(row->quantize(stack, 24, 10, 0));
		}
		std::vector<int32_t> positions;
		for (const Note& note : row->notes()) {
			positions.push_back(note.pos);
		}
		expect(deluge::heldStructuralEdits(deluge::StructuralContainer::ORDERED_POS_VECTOR) - held).to_equal(0u);
		expect(positions).to_equal(std::vector<int32_t>{0, 24});
	});
});
// clang-format on

DELUGE_SPEC(row_publication_spec, row_publication)
