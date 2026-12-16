#include "music/accidentals.h"
#include "music/anchor_marker.h"
#include "music/key.h"
#include "music/pitch_class_set.h"
#include "music/regroup.h"
#include "music/scale_change.h"
#include "music/western/degree_letters.h"

#include "mock_panic.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::music;
using namespace deluge::music::western;

namespace {

/// Rows as plain values, for the planner's row_source.
struct Rows {
	struct Row {
		int32_t pitch;
		std::vector<AnchorMarker> markers;
	};
	std::vector<Row> rows;

	[[nodiscard]] size_t row_count() const { return rows.size(); }
	[[nodiscard]] int32_t pitch(size_t i) const { return rows[i].pitch; }
	[[nodiscard]] size_t note_count(size_t i) const { return rows[i].markers.size(); }
	[[nodiscard]] AnchorMarker marker(size_t i, size_t n) const { return rows[i].markers[n]; }
};

static_assert(row_source<Rows>);

const PitchClassSet kMajor{0, 2, 4, 5, 7, 9, 11};

Key c_major() {
	Key key;
	key.mode = kMajor;
	return key;
}

Rows rows_of(std::initializer_list<int32_t> pitches) {
	Rows r;
	for (int32_t p : pitches) {
		r.rows.push_back({p, {AnchorMarker::derived()}});
	}
	return r;
}

} // namespace

// clang-format off
describe regroup("planning where a scale change moves a clip's rows and notes", ${
	it("moves whole rows for an in-key transpose of rows that are all in key and unmarked", _ {
		const InKeyTranspose t = in_key_transpose(kMajor, 1);
		const RegroupPlanner planner{c_major(), t.change, AccidentalHandling::FollowAnchor, t.semitones};
		expect(planner.moves_whole_rows(rows_of({60, 62, 64}))).to_equal(true);
		expect(planner.whole_row_pitch(60)).to_equal(60 + t.change.offset(0));
		expect(planner.whole_row_pitch(64)).to_equal(64 + t.change.offset(2));
	});

	it("does not move whole rows when a row is an accidental", _ {
		const InKeyTranspose t = in_key_transpose(kMajor, 1);
		const RegroupPlanner planner{c_major(), t.change, AccidentalHandling::FollowAnchor, t.semitones};
		expect(planner.moves_whole_rows(rows_of({60, 61, 64}))).to_equal(false);
	});

	it("does not move whole rows when a note is marked", _ {
		const InKeyTranspose t = in_key_transpose(kMajor, 1);
		const RegroupPlanner planner{c_major(), t.change, AccidentalHandling::FollowAnchor, t.semitones};
		Rows rows = rows_of({60, 64});
		rows.rows[1].markers.push_back(AnchorMarker::offset(-1));
		expect(planner.moves_whole_rows(rows)).to_equal(false);
	});

	it("does not move whole rows for a change by letter", _ {
		const ScaleChange change = letter_change(c_major(), PitchClassSet{0, 2, 3, 5, 7, 8, 10}).value();
		const RegroupPlanner planner{c_major(), change, AccidentalHandling::FollowAnchor};
		expect(planner.moves_whole_rows(rows_of({60, 62}))).to_equal(false);
	});

	it("does not move whole rows when two rows would land on one pitch", _ {
		// Sharpening the 3rd (E) onto F
		const ScaleChange change = degree_change(kMajor, 2, 1);
		const RegroupPlanner planner{c_major(), change, AccidentalHandling::KeepPitch};
		expect(planner.moves_whole_rows(rows_of({64, 65}))).to_equal(false);
	});

	it("moves a row with its unmarked notes, and a marked note by its own destination", _ {
		// C major to C minor: the D# row (61 + 2 = 63) hangs off D, which stays; A# (70) hangs off A, which goes to Ab
		const ScaleChange change = letter_change(c_major(), PitchClassSet{0, 2, 3, 5, 7, 8, 10}).value();
		const RegroupPlanner planner{c_major(), change, AccidentalHandling::FollowAnchor};
		const RegroupPlanner::RowPlan a_sharp = planner.plan_row(70, std::nullopt);
		expect(a_sharp.new_pitch).to_equal(69);
		const RegroupPlanner::NoteFate unmarked = planner.fate(70, AnchorMarker::derived(), a_sharp);
		expect(unmarked.pitch).to_equal(69);
		expect(unmarked.marker == AnchorMarker::offset(-1)).to_equal(true);
		// A note on the E row marked as hanging off D (an E that was squeezed there) follows D, which stays
		const RegroupPlanner::RowPlan e = planner.plan_row(64, std::nullopt);
		expect(planner.fate(64, AnchorMarker::offset(-2), e).pitch).to_equal(64);
		expect(e.new_pitch).to_equal(63);
	});

	it("moves a row whose notes are all marked to its first note's destination", _ {
		const ScaleChange change = letter_change(c_major(), PitchClassSet{0, 2, 3, 5, 7, 8, 10}).value();
		const RegroupPlanner planner{c_major(), change, AccidentalHandling::FollowAnchor};
		const RegroupPlanner::RowPlan plan = planner.plan_row(64, AnchorMarker::offset(-2));
		expect(plan.new_pitch).to_equal(64);
	});

	it("chooses markers against the key after the pending transpose", _ {
		const InKeyTranspose t = in_key_transpose(kMajor, 2);
		const RegroupPlanner planner{c_major(), t.change, AccidentalHandling::FollowAnchor, t.semitones};
		const RegroupPlanner::RowPlan plan = planner.plan_row(61, std::nullopt);
		const RegroupPlanner::NoteFate fate = planner.fate(61, AnchorMarker::derived(), plan);
		const NoteDestination d = destination(61, AnchorMarker::derived(), SpelledKey{c_major()}, t.change,
		                                      AccidentalHandling::FollowAnchor);
		Key final_key = c_major();
		final_key.mode = t.change.target();
		final_key.root = static_cast<int16_t>(t.semitones);
		expect(fate.pitch).to_equal(d.pitch);
		expect(fate.marker == d.marker_under(SpelledKey{final_key}, t.semitones)).to_equal(true);
	});

	it("keeps, of rows merging on one pitch, the one in the old scale, else the one with more notes", _ {
		expect(survives_merge({.was_in_scale = true, .notes = 1}, {.was_in_scale = false, .notes = 5})).to_equal(true);
		expect(survives_merge({.was_in_scale = false, .notes = 5}, {.was_in_scale = true, .notes = 1})).to_equal(false);
		expect(survives_merge({.was_in_scale = false, .notes = 3}, {.was_in_scale = false, .notes = 2})).to_equal(true);
		expect(survives_merge({.was_in_scale = false, .notes = 2}, {.was_in_scale = false, .notes = 2})).to_equal(true);
	});
});
// clang-format on

CPPSPEC_SPEC(regroup)
