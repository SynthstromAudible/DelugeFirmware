// A clip lengthened with repeats: each row's notes repeated to the new length, a reversed or pingpong repeat in
// reverse, the row's notes kept in position order.

#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "project/lane_write_scope.h"

#include "support/pattern_card.h"
#include "support/song_fixture.h"

#include <cstdint>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;

namespace {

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

/// @return The positions of a 192-tick pingpong clip's row, notes at 0 (12 long) and 180 (30 long, wrapping), after
///         the clip is lengthened with repeats to @p length.
std::vector<int32_t> pingpong_repeated_to(int32_t length) {
	spec::SongFixture f = spec::make_synth_song();
	f.clip->setLoopLength(192);
	f.clip->sequenceDirectionMode = SequenceDirection::PINGPONG;
	spec::add_note(f.clip, 60, 0, 12);
	spec::add_note(f.clip, 60, 180, 30);
	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
	{
		const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Unrecorded};
		f.clip->increaseLengthWithRepeats(stack, length, IndependentNoteRowLengthIncrease::ROUND_UP);
	}
	return row_positions(*f.clip, 60);
}

} // namespace

// clang-format off
describe note_repeats("a clip lengthened with repeats", ${
	it("repeats a pingpong row whose last note wraps in position order", _ {
		expect(pingpong_repeated_to(384)).to_equal(std::vector<int32_t>{0, 180, 366, 372});
	});

	it("keeps every note before the end of a partial pingpong repeat", _ {
		expect(pingpong_repeated_to(370)).to_equal(std::vector<int32_t>{0, 180, 366});
	});
});
// clang-format on

DELUGE_SPEC(note_repeats_spec, note_repeats)
