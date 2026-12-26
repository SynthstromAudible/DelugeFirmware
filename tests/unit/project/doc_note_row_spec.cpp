// A note row as a record an undo step holds: its fields restored part by part and its notes note by note, a restore
// that would leave two notes overlapping refused, its value its fields and notes (not its id or clip), and a version
// of it that shares its notes.

#include "project/doc_note_row.h"
#include "project/note.h"
#include "project/parts.h"
#include "project/topology/ids.h"
#include "support/printers/doc_clip_printer.h"

#include <cstdint>
#include <initializer_list>

#include <cppspec.hpp>

using deluge::project::ClipId;
using deluge::project::DocNoteRow;
using deluge::project::Note;
using deluge::project::NoteRowId;

namespace {

/// A row holding a note at each of @p positions, each @p length long.
DocNoteRow row_with(std::initializer_list<int32_t> positions, int32_t length = 24) {
	DocNoteRow row;
	for (const int32_t pos : positions) {
		const int32_t i = row.notes.insert_sorted(pos, true).value();
		Note& note = row.notes[static_cast<std::size_t>(i)];
		note.length = length;
		note.velocity = 64;
	}
	return row;
}

std::vector<int32_t> positions(const DocNoteRow& row) {
	std::vector<int32_t> out;
	for (const Note& note : row.notes) {
		out.push_back(note.pos);
	}
	return out;
}

} // namespace

// clang-format off
describe doc_note_row("a note row as a record of parts", ${
	it("restores the fields it changed part by part and its notes note by note", _ {
		const DocNoteRow before = row_with({0, 48});
		DocNoteRow after = row_with({0, 48, 96});
		after.muted = true;
		DocNoteRow current = row_with({0, 48, 96, 192});
		current.muted = true;
		current.colour_offset = 5;
		const auto restored = deluge::project::restore3(before, after, current);
		expect(restored.has_value()).to_equal(true);
		expect(restored->muted).to_equal(false);
		expect(static_cast<int>(restored->colour_offset)).to_equal(5);
		expect(positions(*restored)).to_equal(std::vector<int32_t>{0, 48, 192});
	});

	it("refuses a restore that leaves two notes overlapping", _ {
		const DocNoteRow before = row_with({0}, 96);
		const DocNoteRow after = row_with({});
		DocNoteRow current = row_with({48});
		expect(deluge::project::restore3(before, after, current).has_value()).to_equal(false);
	});

	it("is the same row to an undo by its fields and notes, not its id or clip", _ {
		DocNoteRow a = row_with({0, 48});
		DocNoteRow b = row_with({0, 48});
		b.row_id = NoteRowId{7};
		b.clip = ClipId{3};
		expect(a.same_as(b)).to_equal(true);
		b.notes[1].velocity = 100;
		expect(a.same_as(b)).to_equal(false);
	});

	it("makes a version that shares its notes", _ {
		const DocNoteRow row = row_with({0, 48, 96});
		const DocNoteRow version = row.version();
		expect(version.notes.shares_chunk_with(row.notes, 0)).to_equal(true);
		const DocNoteRow own_ends = row.version_with_own_ends();
		expect(own_ends.notes.shares_chunk_with(row.notes, 0)).to_equal(false);
	});
});

CPPSPEC_SPEC(doc_note_row)
