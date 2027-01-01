/// @file
/// @brief The instrument clip scene as behaviour, through the host's real model: what its scroll, zoom, length and
///        shift gestures do to the clip's notes, rows and the song's view, every edit one undo step whose undo and redo
///        restore the model, and no seeded gesture walk leaving a note outside its row or a mode stuck.
///
/// A gesture is fed as the board feeds it (a button, a pad, an encoder turn) and the model is read back: the song's
/// scroll and zoom, the clip's loop length, and the notes as (row, position, length, velocity). The expected values
/// come from the grid's rules (a square is the zoom's ticks wide, a page is sixteen squares), from `origin/main`'s
/// `InstrumentClipView` (named where one is used) or from the symmetry of an edit and its undo.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "project/lane_write_scope.h"
#include "support/clip_note_rig.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"
#include "support/scene_steps.h"
#include "support/shell_frame.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"
import deluge.ui.widgets.core.input;
import deluge.ui.shell.profile;

namespace script = deluge::ui::test::scene_steps;
namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace ic = deluge::ui::test::instrument_clip;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

constexpr uint8_t kAuditionColumn = 17;
constexpr uint8_t kMuteColumn = 16;

/// @brief A song of kind @p kind with the instrument clip scene open on it, fed one step at a time.
struct Run {
	ne::Rig rig;
	cn::AppSide live;
	cn::Rows rows;
	uint32_t at = script::kFirstFrameMs;

	explicit Run(ic::SongKind kind)
	    : rig{ne::SongKind::SYNTH}, live{(ic::configure(rig, kind, false), rig)},
	      rows{cn::rows_of(ic::clip_note_kind(kind))} {
		live.enter();
	}

	/// @brief Every step of @p steps, then a frame.
	void play(const cn::Steps& steps) {
		for (const script::Step& step : steps.s) {
			at += 1;
			live.feed(step, at);
			at += step.wait_ms;
		}
		(void)live.frame(at);
	}

	[[nodiscard]] static InstrumentClip& clip() { return *getCurrentInstrumentClip(); }
	[[nodiscard]] static int32_t scroll() { return currentSong->persistentView.xScroll[NAVIGATION_CLIP]; }
	[[nodiscard]] static int32_t zoom() {
		return static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
	}
	[[nodiscard]] static int32_t page() { return zoom() * kDisplayWidth; }
	[[nodiscard]] static std::vector<ic::NoteKey> notes() { return ic::clip_notes(); }
	[[nodiscard]] static int32_t undo_depth() { return ne::undo_steps(); }
};

/// @brief Undo every step in the log, then redo them all, answering the model each time.
struct UndoRedo {
	std::vector<ic::NoteKey> after_undo;
	int32_t after_undo_length = 0;
	std::vector<ic::NoteKey> after_redo;
	int32_t after_redo_length = 0;
};

UndoRedo undo_all_then_redo_all() {
	const int32_t depth = ne::undo_steps();
	for (int32_t i = 0; i < depth; ++i) {
		actionLogger.undo();
	}
	UndoRedo out;
	out.after_undo = ic::clip_notes();
	out.after_undo_length = getCurrentInstrumentClip()->loopLength();
	for (int32_t i = 0; i < depth; ++i) {
		actionLogger.redo();
	}
	out.after_redo = ic::clip_notes();
	out.after_redo_length = getCurrentInstrumentClip()->loopLength();
	return out;
}

struct Lcg {
	uint32_t state;
	uint32_t below(uint32_t n) {
		state = state * 1664525u + 1013904223u;
		return (state >> 8) % n;
	}
};

/// @brief The notes with every position moved @p by ticks round a loop of @p length.
std::vector<ic::NoteKey> shifted(std::vector<ic::NoteKey> notes, int32_t by, int32_t length) {
	for (ic::NoteKey& n : notes) {
		std::get<1>(n) = ((std::get<1>(n) + by) % length + length) % length;
	}
	std::ranges::sort(notes);
	return notes;
}

/// @brief Where a row goes for a vertical turn with X held: `origin/main:src/deluge/model/song/song.cpp`
///        `Song::incrementYNoteInKey` in a scale (one degree, or one degree within the octave with @p in_octave) and
///        `Song::incrementYNoteNoKey` outside one (a semitone, or one within the octave).
int32_t key_step(int32_t y, int32_t dir, bool in_octave, bool in_scale) {
	const auto& key = currentSong->project.scale.key;
	const int32_t root = key.root;
	const int32_t inc = std::clamp(dir, -1, 1);
	std::vector<int32_t> degrees;
	for (int32_t i = 0; i < 12; ++i) {
		if ((key.mode.bits() >> i) & 1u) {
			degrees.push_back(i);
		}
	}
	const int32_t count = in_scale ? static_cast<int32_t>(degrees.size()) : 12;
	if (!in_scale && !in_octave) {
		return y + inc;
	}
	const int32_t rel = y - root;
	const int32_t within = ((rel % 12) + 12) % 12;
	const int32_t octave = (rel - within) / 12;
	int32_t index = within;
	if (in_scale) {
		index = 0;
		for (int32_t i = 0; i < count && degrees[static_cast<size_t>(i)] <= within; ++i) {
			index = i;
		}
	}
	int32_t octaves = octave;
	if (in_octave) {
		index = ((index + inc) % count + count) % count;
	}
	else {
		index += inc;
		if (index >= count) {
			index -= count;
			octaves++;
		}
		else if (index < 0) {
			index += count;
			octaves--;
		}
	}
	return (in_scale ? degrees[static_cast<size_t>(index)] : index) + octaves * 12 + root;
}

/// @brief The notes with every row's key moved @p by.
std::vector<ic::NoteKey> transposed(std::vector<ic::NoteKey> notes, int32_t dir, bool in_octave, bool in_scale) {
	for (ic::NoteKey& n : notes) {
		std::get<0>(n) = key_step(std::get<0>(n), dir, in_octave, in_scale);
	}
	std::ranges::sort(notes);
	return notes;
}

/// @brief Whether every note of the clip is inside its row's loop, a note long, with a velocity a note may have, and
///        the row's notes strictly ascending.
std::string note_faults() {
	std::string faults;
	InstrumentClip& clip = *getCurrentInstrumentClip();
	for (NoteRow& row : clip.noteRows) {
		const int32_t length = row.loopLengthIfIndependent() != 0 ? row.loopLengthIfIndependent() : clip.loopLength();
		int32_t last = -1;
		for (Note& note : row.write_notes()) {
			if (note.pos < 0 || note.pos >= length) {
				faults += std::format(" pos {} outside {}", note.pos, length);
			}
			if (note.length < 1) {
				faults += std::format(" length {}", note.length);
			}
			if (note.velocity < 1 || note.velocity > 127) {
				faults += std::format(" velocity {}", note.velocity);
			}
			if (note.pos <= last) {
				faults += std::format(" order {} after {}", note.pos, last);
			}
			last = note.pos;
		}
	}
	return faults;
}

/// @brief A gesture of the walk, each one leaving every button and pad it pressed let go.
cn::Steps gesture(const Run& r, uint32_t pick) {
	const cn::Rows& k = r.rows;
	cn::Steps s;
	switch (pick) {
	case 0:
		return s.turn(EncoderRole::Horizontal, 1);
	case 1:
		return s.turn(EncoderRole::Horizontal, -1);
	case 2:
		return s.turn(EncoderRole::Vertical, 1);
	case 3:
		return s.turn(EncoderRole::Vertical, -1);
	case 4:
		return s.turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1);
	case 5:
		return s.turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, -1);
	case 6:
		return s.turn_holding(ButtonId::Shift, EncoderRole::Horizontal, 1);
	case 7:
		return s.turn_holding(ButtonId::Shift, EncoderRole::Horizontal, -1);
	case 8:
		return s.turn_holding(ButtonId::YEnc, EncoderRole::Horizontal, 1);
	case 9:
		return s.turn_holding(ButtonId::XEnc, EncoderRole::Vertical, 1);
	case 10:
		return s.turn_holding(ButtonId::XEnc, EncoderRole::Vertical, -1);
	case 11:
		return s.turn_holding(ButtonId::Shift, EncoderRole::Vertical, 1);
	case 12:
		return s.pad(2, k.r0);
	case 13:
		return s.pad(5, k.r1);
	case 14:
		return s.pad(0, k.empty);
	case 15:
		return s.pad(9, k.r2);
	case 16:
		return s.down(2, k.r0).wait(300).down(6, k.r0).up(6, k.r0).up(2, k.r0);
	case 17:
		return s.down(kAuditionColumn, k.r1).up(kAuditionColumn, k.r1);
	case 18:
		return s.down(kAuditionColumn, k.r0).turn(EncoderRole::Horizontal, -1).up(kAuditionColumn, k.r0);
	case 19:
		return s.down(kAuditionColumn, k.r0).turn(EncoderRole::Horizontal, 1).up(kAuditionColumn, k.r0);
	case 20:
		return s.down(kMuteColumn, k.r1).up(kMuteColumn, k.r1);
	case 21:
		return s.tap(ButtonId::Triplets);
	case 22:
		return s.tap(ButtonId::Back);
	case 23:
		return s.hold(ButtonId::Shift).tap(ButtonId::XEnc).release(ButtonId::Shift);
	default:
		return s.idle(120);
	}
}

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity)
// clang-format off
describe instrument_clip_behaviour_spec_body("scenes/instrument_clip behaviour", $ {
	// ---- scroll and zoom -------------------------------------------------------------------------

	it("scrolls the view a page a detent, never past the clip's end nor left of zero, and writes it to the song", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t page = Run::page();
		Run::clip().setLoopLength(3 * page);
		r.play(cn::Steps{}.turn(EncoderRole::Horizontal, 1));
		expect(Run::scroll()).to_equal(page);
		r.play(cn::Steps{}.turn(EncoderRole::Horizontal, 1));
		expect(Run::scroll()).to_equal(2 * page);
		// The next page would start at the clip's end.
		r.play(cn::Steps{}.turn(EncoderRole::Horizontal, 1));
		expect(Run::scroll()).to_equal(2 * page);
		for (int i = 0; i < 4; ++i) {
			r.play(cn::Steps{}.turn(EncoderRole::Horizontal, -1));
		}
		expect(Run::scroll()).to_equal(0);
	});

	it("zooms with X held by halves and doubles, the scroll on a page of the new zoom, and not below three ticks a square", _ {
		Run r{ic::SongKind::SYNTH};
		Run::clip().setLoopLength(8 * Run::page());
		const int32_t start = Run::zoom();
		r.play(cn::Steps{}.turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, -1));
		expect(Run::zoom()).to_equal(start * 2);
		r.play(cn::Steps{}.turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1));
		expect(Run::zoom()).to_equal(start);
		for (int i = 0; i < 12; ++i) {
			r.play(cn::Steps{}.turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1).idle(600));
			to_be_at_least(expect(Run::zoom()), 3);
			expect(Run::scroll() % Run::page()).to_equal(0);
		}
		expect(Run::zoom()).to_equal(3);
	});

	it("zooms out to the clip's whole length with SHIFT and X, and doubles the clip once it is all in view", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t page = Run::page();
		Run::clip().setLoopLength(4 * page);
		const std::vector<ic::NoteKey> before = Run::notes();
		const int32_t length = Run::clip().loopLength();
		const cn::Steps zoom_out = cn::Steps{}.hold(ButtonId::Shift).tap(ButtonId::XEnc).release(ButtonId::Shift);
		r.play(zoom_out);
		// The smallest zoom at which the whole clip is on one page.
		to_be_at_least(expect(Run::zoom() * kDisplayWidth), length);
		expect(Run::zoom() / 2 * kDisplayWidth).to_be_less_than(length);
		expect(Run::clip().loopLength()).to_equal(length);
		r.play(zoom_out);
		expect(Run::clip().loopLength()).to_equal(2 * length);
		// The clip repeated: every note has its copy a length later.
		expect(Run::notes().size()).to_equal(before.size() * 2);
		const UndoRedo walk = undo_all_then_redo_all();
		expect(walk.after_undo_length).to_equal(length);
		expect(walk.after_undo).to_equal(before);
		expect(walk.after_redo_length).to_equal(2 * length);
	});

	// ---- the clip's length -----------------------------------------------------------------------------

	it("lengthens the clip by a square with SHIFT and a right turn and shortens it by a square on a left, undo and redo restoring each", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t page = Run::page();
		const int32_t z = Run::zoom();
		Run::clip().setLoopLength(page);
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.turn_holding(ButtonId::Shift, EncoderRole::Horizontal, 1));
		expect(Run::clip().loopLength()).to_equal(page + z);
		r.play(cn::Steps{}.turn_holding(ButtonId::Shift, EncoderRole::Horizontal, -1));
		expect(Run::clip().loopLength()).to_equal(page);
		r.play(cn::Steps{}.turn_holding(ButtonId::Shift, EncoderRole::Horizontal, -1));
		expect(Run::clip().loopLength()).to_equal(page - z);
		to_be_at_least(expect(Run::undo_depth()), 1);
		const UndoRedo walk = undo_all_then_redo_all();
		expect(walk.after_undo_length).to_equal(page);
		expect(walk.after_redo_length).to_equal(page - z);
	});

	it("scrolls to the end of a longer clip before a length turn changes anything", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t page = Run::page();
		Run::clip().setLoopLength(3 * page);
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.turn_holding(ButtonId::Shift, EncoderRole::Horizontal, -1));
		expect(Run::clip().loopLength()).to_equal(3 * page);
		expect(Run::scroll()).to_equal(2 * page);
		expect(Run::undo_depth()).to_equal(0);
		r.play(cn::Steps{}.turn_holding(ButtonId::Shift, EncoderRole::Horizontal, -1));
		expect(Run::clip().loopLength()).to_equal(3 * page - Run::zoom());
	});

	it("never shortens the clip to nothing", _ {
		Run r{ic::SongKind::SYNTH};
		Run::clip().setLoopLength(Run::zoom());
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.turn_holding(ButtonId::Shift, EncoderRole::Horizontal, -1));
		expect(Run::clip().loopLength()).to_equal(Run::zoom());
	});

	// ---- shifting and transposing the notes -------------------------------------------------------------------

	it("shifts every note a square along the loop for a turn with Y held, wrapping at the end, and undo restores them", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t z = Run::zoom();
		const int32_t length = Run::clip().loopLength();
		const std::vector<ic::NoteKey> start = Run::notes();
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.turn_holding(ButtonId::YEnc, EncoderRole::Horizontal, 1));
		expect(Run::notes()).to_equal(shifted(start, z, length));
		r.play(cn::Steps{}.turn_holding(ButtonId::YEnc, EncoderRole::Horizontal, -1));
		r.play(cn::Steps{}.turn_holding(ButtonId::YEnc, EncoderRole::Horizontal, -1));
		expect(Run::notes()).to_equal(shifted(start, -z, length));
		const UndoRedo walk = undo_all_then_redo_all();
		expect(walk.after_undo).to_equal(start);
		expect(walk.after_redo).to_equal(shifted(start, -z, length));
	});

	it("moves the screen's notes one degree of the key for a vertical turn with X held, and one within the octave with Y held too", _ {
		Run r{ic::SongKind::SYNTH};
		expect(Run::clip().in_scale_mode()).to_be_true();
		const std::vector<ic::NoteKey> start = Run::notes();
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.turn_holding(ButtonId::XEnc, EncoderRole::Vertical, 1));
		const std::vector<ic::NoteKey> up = transposed(start, 1, false, true);
		expect(Run::notes()).to_equal(up);
		// Within the octave a row wraps from the root up to the key's top degree, so a full cycle of the key's degrees
		// leaves every note where it was, where crossing the octave would carry it down one.
		std::vector<ic::NoteKey> expected = up;
		const int32_t degrees = static_cast<int32_t>(currentSong->project.scale.key.mode.count());
		for (int32_t i = 0; i < degrees; ++i) {
			r.play(cn::Steps{}.hold(ButtonId::XEnc).hold(ButtonId::YEnc).turn(EncoderRole::Vertical, -1)
			           .release(ButtonId::YEnc).release(ButtonId::XEnc));
			expected = transposed(expected, -1, true, true);
			expect(Run::notes()).to_equal(expected);
		}
		expect(Run::notes()).to_equal(up);
		const std::vector<ic::NoteKey> down = expected;
		const UndoRedo walk = undo_all_then_redo_all();
		expect(walk.after_undo).to_equal(start);
		expect(walk.after_redo).to_equal(down);
	});

	it("moves the screen's notes a semitone for a vertical turn with X held outside a scale, and undo restores them", _ {
		Run r{ic::SongKind::SYNTH};
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			Run::clip().set_in_scale_mode(false);
		}
		const std::vector<ic::NoteKey> start = Run::notes();
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.turn_holding(ButtonId::XEnc, EncoderRole::Vertical, 1));
		expect(Run::notes()).to_equal(transposed(start, 1, false, false));
		const UndoRedo walk = undo_all_then_redo_all();
		expect(walk.after_undo).to_equal(start);
		expect(walk.after_redo).to_equal(transposed(start, 1, false, false));
	});

	it("leaves a kit's rows where they are for a vertical turn with X held: a kit has no key", _ {
		Run r{ic::SongKind::KIT};
		const std::vector<ic::NoteKey> start = Run::notes();
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.turn_holding(ButtonId::XEnc, EncoderRole::Vertical, 1));
		expect(Run::notes()).to_equal(start);
		expect(Run::undo_depth()).to_equal(0);
	});

	// ---- scrolling the rows ----------------------------------------------------------------------------------

	it("scrolls a kit's rows a row a detent, between the last row and one row short of seven rows below", _ {
		Run r{ic::SongKind::KIT};
		const int32_t rows = static_cast<int32_t>(Run::clip().noteRows.size());
		for (int i = 0; i < rows + 6; ++i) {
			r.play(cn::Steps{}.turn(EncoderRole::Vertical, 1));
		}
		// `origin/main:src/deluge/gui/views/instrument_clip_view.cpp` `scrollVertical_limit`: a kit's top scroll is its
		// last row.
		expect(static_cast<int32_t>(Run::clip().yScroll)).to_equal(rows - 1);
		for (int i = 0; i < rows + 14; ++i) {
			r.play(cn::Steps{}.turn(EncoderRole::Vertical, -1));
		}
		expect(static_cast<int32_t>(Run::clip().yScroll)).to_equal(1 - kDisplayHeight);
	});

	it("moves a melodic clip's window a row a detent, and a turn up then down returns to the same rows", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t start = Run::clip().yScroll;
		r.play(cn::Steps{}.turn(EncoderRole::Vertical, 1));
		expect(static_cast<int32_t>(Run::clip().yScroll)).to_equal(start + 1);
		r.play(cn::Steps{}.turn(EncoderRole::Vertical, 1));
		r.play(cn::Steps{}.turn(EncoderRole::Vertical, -1));
		r.play(cn::Steps{}.turn(EncoderRole::Vertical, -1));
		expect(static_cast<int32_t>(Run::clip().yScroll)).to_equal(start);
		expect(note_faults()).to_equal("");
	});

	it("shifts the clip's colour by the turn with SHIFT and a vertical turn, and back with the opposite turn", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t start = Run::clip().colourOffset();
		r.play(cn::Steps{}.turn_holding(ButtonId::Shift, EncoderRole::Vertical, 3));
		expect(Run::clip().colourOffset()).to_equal(start + 3);
		r.play(cn::Steps{}.turn_holding(ButtonId::Shift, EncoderRole::Vertical, -3));
		expect(Run::clip().colourOffset()).to_equal(start);
	});

	// ---- triplets ----------------------------------------------------------------------------------------------

	it("switches the song's triplets view on and off with the TRIPLETS button, the level four thirds of the zoom", _ {
		Run r{ic::SongKind::SYNTH};
		expect(currentSong->persistentView.tripletsOn).to_be_false();
		const int32_t z = Run::zoom();
		r.play(cn::Steps{}.tap(ButtonId::Triplets));
		expect(currentSong->persistentView.tripletsOn).to_be_true();
		expect(static_cast<int32_t>(currentSong->persistentView.tripletsLevel)).to_equal(z * 4 / 3);
		r.play(cn::Steps{}.tap(ButtonId::Triplets));
		expect(currentSong->persistentView.tripletsOn).to_be_false();
	});

	it("lights TRIPLETS as the triplets view an undo puts back, as main's revert does", _ {
		Run r{ic::SongKind::SYNTH};
		const auto lit = [] {
			deluge::ui::scenes::spec::tick_shell();
			return deluge::ui::scenes::spec::led_lit(deluge::ui::shell::ButtonId::Triplets);
		};
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.pad(0, r.rows.r0)); // a step, opened with the triplets view off
		r.play(cn::Steps{}.tap(ButtonId::Triplets));
		expect(lit()).to_equal(true, "the control: TRIPLETS on");
		r.play(cn::Steps{}.tap(ButtonId::Back));
		expect(currentSong->persistentView.tripletsOn).to_equal(false, "the undo put the view back");
		expect(lit()).to_equal(false, "the LED follows the view");
	});

	// ---- writing notes -----------------------------------------------------------------------------------------

	it("writes a note a square long at the square's position for a tap on an empty square, and a tap on a note deletes it", _ {
		Run r{ic::SongKind::SYNTH};
		const std::vector<ic::NoteKey> start = Run::notes();
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.pad(0, r.rows.r0));
		const std::vector<ic::NoteKey> written = Run::notes();
		expect(written.size()).to_equal(start.size() + 1);
		std::vector<ic::NoteKey> added;
		std::ranges::set_difference(written, start, std::back_inserter(added));
		expect(added.size()).to_equal(size_t{1});
		if (!added.empty()) {
			expect(std::get<1>(added[0])).to_equal(Run::scroll());
			expect(std::get<2>(added[0])).to_equal(Run::zoom());
		}
		expect(Run::undo_depth()).to_equal(1);
		r.play(cn::Steps{}.pad(0, r.rows.r0));
		expect(Run::notes()).to_equal(start);
		const UndoRedo walk = undo_all_then_redo_all();
		expect(walk.after_undo).to_equal(start);
		expect(walk.after_redo).to_equal(start);
	});

	it("stretches a new note over the squares to a second pad pressed while it is held, as one undo step", _ {
		Run r{ic::SongKind::SYNTH};
		const std::vector<ic::NoteKey> start = Run::notes();
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.down(0, r.rows.empty).wait(400).down(4, r.rows.empty).up(4, r.rows.empty).up(0, r.rows.empty));
		std::vector<ic::NoteKey> added;
		const std::vector<ic::NoteKey> now = Run::notes();
		std::ranges::set_difference(now, start, std::back_inserter(added));
		expect(added.size()).to_equal(size_t{1});
		if (!added.empty()) {
			// Squares 0 to 4 inclusive.
			expect(std::get<2>(added[0])).to_equal(5 * Run::zoom());
		}
		expect(Run::undo_depth()).to_equal(1);
		const UndoRedo walk = undo_all_then_redo_all();
		expect(walk.after_undo).to_equal(start);
		expect(walk.after_redo).to_equal(now);
	});

	// ---- walks -------------------------------------------------------------------------------------------------

	it("keeps every note inside its row, the view on a page of a legal zoom and the kit's scroll in range under seeded gesture walks, in every kind of clip", _ {
		for (const ic::SongKind kind :
		     {ic::SongKind::SYNTH, ic::SongKind::KIT, ic::SongKind::KIT_AFFECT_ENTIRE, ic::SongKind::MIDI,
		      ic::SongKind::CV, ic::SongKind::SCALE_ACCIDENTALS, ic::SongKind::KIT_SIXTEEN_ROWS}) {
			Run r{kind};
			Lcg rng{static_cast<uint32_t>(kind) + 77};
			for (int step = 0; step < 70; ++step) {
				r.play(gesture(r, rng.below(25)));
				expect(note_faults()).to_equal("");
				to_be_at_least(expect(Run::zoom()), 3);
				to_be_at_least(expect(Run::scroll()), 0);
				expect(Run::scroll() % Run::page()).to_equal(0);
				expect(Run::clip().loopLength()).to_be_greater_than(0);
				to_be_at_most(expect(Run::clip().loopLength()), kMaxSequenceLength);
				if (ic::clip_note_kind(kind) == cn::SongKind::KIT
				    || ic::clip_note_kind(kind) == cn::SongKind::KIT_AFFECT_ENTIRE) {
					to_be_at_most(expect(static_cast<int32_t>(Run::clip().yScroll)),
					              static_cast<int32_t>(Run::clip().noteRows.size()));
					to_be_at_least(expect(static_cast<int32_t>(Run::clip().yScroll)), 1 - kDisplayHeight);
				}
			}
		}
	});

	it("returns the notes and the length to where a walk began when every step it took is undone, and to where it ended on redo", _ {
		for (const ic::SongKind kind : {ic::SongKind::SYNTH, ic::SongKind::KIT, ic::SongKind::MIDI}) {
			Run r{kind};
			actionLogger.deleteAllLogs();
			const std::vector<ic::NoteKey> start = Run::notes();
			const int32_t length = Run::clip().loopLength();
			Lcg rng{static_cast<uint32_t>(kind) + 5};
			for (int step = 0; step < 40; ++step) {
				// The walk's own BACK would take steps back itself: leave it out so the log holds the whole walk.
				uint32_t pick = rng.below(25);
				if (pick == 22) {
					pick = 24;
				}
				r.play(gesture(r, pick));
			}
			const std::vector<ic::NoteKey> end = Run::notes();
			const int32_t end_length = Run::clip().loopLength();
			const UndoRedo walk = undo_all_then_redo_all();
			expect(walk.after_undo).to_equal(start);
			expect(walk.after_undo_length).to_equal(length);
			expect(walk.after_redo).to_equal(end);
			expect(walk.after_redo_length).to_equal(end_length);
			actionLogger.deleteAllLogs();
		}
	});
});
// NOLINTEND(readability-function-cognitive-complexity)
// clang-format on

DELUGE_SPEC(instrument_clip_behaviour_spec, instrument_clip_behaviour_spec_body)
