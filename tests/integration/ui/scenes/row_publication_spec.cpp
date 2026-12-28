// An instrument clip's rows as the render plays them: each clip's records published as one table, an operation's
// tables handed over as one batch the render takes whole at the start of a window.

#include "memory/heaps.h"
#include "model/clip/clip_array.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/note/row_publication.h"
#include "model/song/song.h"
#include "project/doc_note_row.h"
#include "project/lane_write_scope.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <tuple>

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

/// Adds a note at @p pos to @p row, as a user's edit no step holds.
void add_note(NoteRow& row, int32_t pos) {
	const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
	static_cast<void>(row.write_notes().insert_sorted(pos));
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

/// Starts from a song whose rows are all published and taken.
void settled(spec::SongFixture& f) {
	f.song->live.rows.settle(*f.song);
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
		static_cast<void>(end_pass(f));
		f.song->live.rows.gone(other);
		start_window(f);
		const std::size_t withdrawn = played_notes_of(*mine);
		static_cast<void>(end_pass(f));
		start_window(f);
		expect(std::tuple{withdrawn, played_notes_of(*mine)}).to_equal(std::tuple{std::size_t{0}, std::size_t{1}});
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

	it("finds every published row equal to its record once the song is settled", _ {
		spec::SongFixture f = spec::make_synth_song();
		add_note(*row_of(f, *f.clip, 60), 12);
		add_note(*row_of(f, *f.clip, 67), 36);
		settled(f);
		expect(f.song->live.rows.check(*f.song)).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(row_publication_spec, row_publication)
