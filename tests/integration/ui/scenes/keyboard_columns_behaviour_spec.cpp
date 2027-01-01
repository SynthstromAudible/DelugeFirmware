/// @file
/// @brief The keyboard's sidebar columns: switching a column's function, and what each function does to the notes
///        played, the instrument's mod wheel, the clip's chord memory, the song's chord memory and scale, and the DX7
///        operators and session macros it reaches.
///
/// The rules are origin/main:src/deluge/gui/ui/keyboard/column_controls/*.cpp and
/// origin/main:src/deluge/gui/ui/keyboard/layout/column_controls.cpp.

#include "fakes.h"
#include "project/keyboard_state.h"
#include "support/keyboard_behaviour.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "ui/scenes/bind/ports/keyboard_columns.h"

import deluge.music.core;

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.input;
import deluge.ui.shell.profile;

namespace {

namespace kbd = deluge::ui::test::kbd;
namespace project = deluge::project;
namespace bind = deluge::ui::scenes::bind;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using kbd::Harness;
using project::KeyboardColumn;
using project::KeyboardLayout;

constexpr uint8_t kLeft = 16;
constexpr uint8_t kRight = 17;
constexpr int32_t kShift = project::kKeyboardColumnValueShift;

std::string text(const std::vector<int32_t>& notes) {
	std::string out;
	for (const int32_t n : notes) {
		out += (out.empty() ? "" : ",") + std::to_string(n);
	}
	return out;
}

/// @brief The first @p count of @p notes, sorted.
template <typename Array>
std::vector<int32_t> sorted(const Array& notes, size_t count) {
	std::vector<int32_t> out(notes.begin(), notes.begin() + static_cast<std::ptrdiff_t>(count));
	std::ranges::sort(out);
	return out;
}

/// @brief The column function as a number, for a readable failure.
int fn(KeyboardColumn c) {
	return static_cast<int>(c);
}

/// @brief Whether @p got is the built-in scale @p id.
bool is_scale(const std::optional<deluge::music::ScaleChoice>& got, deluge::music::ScaleId id) {
	return got.has_value() && *got == deluge::music::ScaleChoice{id};
}

constexpr KeyboardColumn kVelocity = KeyboardColumn::Velocity;
constexpr KeyboardColumn kMod = KeyboardColumn::Mod;
constexpr KeyboardColumn kChord = KeyboardColumn::Chord;
constexpr KeyboardColumn kSongMem = KeyboardColumn::SongChordMem;
constexpr KeyboardColumn kMem = KeyboardColumn::ChordMem;
constexpr KeyboardColumn kScale = KeyboardColumn::ScaleMode;
constexpr KeyboardColumn kDx = KeyboardColumn::Dx;
constexpr KeyboardColumn kSession = KeyboardColumn::Session;

} // namespace

// clang-format off
describe keyboard_column_switch("keyboard scene: a sidebar column's function", $ {
	it("changes on HORIZONTAL while the column's top pad is held, to the next function the other column does not show", _ {
		Harness h;
		std::vector<int> left;
		for (int i = 0; i < 6; ++i) {
			h.column_next(kLeft);
			left.push_back(fn(h.w.state.columns.left));
		}
		// From velocity, with mod on the right and no DX7 to show: chord, song chords, chords, scales, session, and
		// around to velocity.
		const std::vector<int> expected{fn(kChord), fn(kSongMem), fn(kMem), fn(kScale), fn(kSession), fn(kVelocity)};
		expect(text(left)).to_equal(text(expected));
		expect(fn(h.w.state.columns.right)).to_equal(fn(kMod));
	});

	it("steps the other way for a negative turn, and the right column skips the left one's function", _ {
		Harness h;
		h.column_next(kLeft, -1);
		expect(fn(h.w.state.columns.left)).to_equal(fn(kSession));
		Harness r;
		std::vector<int> right;
		for (int i = 0; i < 6; ++i) {
			r.column_next(kRight);
			right.push_back(fn(r.w.state.columns.right));
		}
		const std::vector<int> expected{fn(kChord), fn(kSongMem), fn(kMem), fn(kScale), fn(kSession), fn(kMod)};
		expect(text(right)).to_equal(text(expected));
	});

	it("marks the right column as the user's choice, and not the left", _ {
		Harness h;
		h.column_next(kLeft);
		expect(h.w.state.columns.right_set_at_runtime).to_be_false();
		h.column_next(kRight);
		expect(h.w.state.columns.right_set_at_runtime).to_be_true();
	});

	it("offers the DX7 operators only when the instrument is a DX7", _ {
		Harness h;
		for (int i = 0; i < 12; ++i) {
			h.column_next(kLeft);
			expect(fn(h.w.state.columns.left)).not_().to_equal(fn(kDx));
		}
		Harness dx;
		dx.w.dx.dx = true;
		bool seen = false;
		for (int i = 0; i < 12; ++i) {
			dx.column_next(kLeft);
			seen = seen || dx.w.state.columns.left == kDx;
		}
		expect(seen).to_be_true();
	});

	it("never offers the chord column on a chord layout", _ {
		Harness h;
		h.w.state.layout = KeyboardLayout::Chord;
		for (int i = 0; i < 12; ++i) {
			h.column_next(kLeft);
			expect(fn(h.w.state.columns.left)).not_().to_equal(fn(kChord));
		}
	});

	it("does nothing with the top pad's release after the switch: the column's own press is forgotten", _ {
		Harness h;
		// The press of the velocity column's top pad set its velocity to the maximum; the switch puts back the latched 64.
		h.column_next(kLeft);
		h.tap(3, 3);
		expect(h.w.velocity_of(68)).to_equal(64);
		expect(h.w.state.columns.velocity.stored).to_equal(64u << kShift);
	});

	it("keeps the two columns on different functions through any walk of switches", _ {
		for (const KeyboardLayout layout : {KeyboardLayout::Isomorphic, KeyboardLayout::Chord}) {
			Harness h;
			h.w.state.layout = layout;
			std::mt19937 rng{7u + static_cast<uint32_t>(layout)};
			for (int step = 0; step < 300; ++step) {
				const uint8_t x = rng() % 2 == 0 ? kLeft : kRight;
				h.column_next(x, rng() % 2 == 0 ? 1 : -1);
				const auto& c = h.w.state.columns;
				expect(fn(c.left)).not_().to_equal(fn(c.right));
				expect(fn(c.left)).not_().to_equal(fn(kDx));
				expect(fn(c.right)).not_().to_equal(fn(kDx));
				if (layout == KeyboardLayout::Chord) {
					expect(fn(c.left)).not_().to_equal(fn(kChord));
					expect(fn(c.right)).not_().to_equal(fn(kChord));
				}
			}
			expect(h.w.held().empty()).to_be_true();
		}
	});

	it("takes the DX7 column on the right when a DX7 loads, unless the user chose a right column", _ {
		Harness h;
		h.w.dx.dx = true;
		Harness::scene().instrument_changed(true, true);
		expect(fn(h.w.state.columns.right)).to_equal(fn(kDx));
		Harness chosen;
		chosen.column_next(kRight); // the user's choice
		chosen.w.dx.dx = true;
		const KeyboardColumn before = chosen.w.state.columns.right;
		Harness::scene().instrument_changed(true, true);
		expect(fn(chosen.w.state.columns.right)).to_equal(fn(before));
	});

	it("drops the DX7 column when the instrument stops being a DX7", _ {
		Harness h;
		h.w.state.columns.right = kDx;
		h.w.dx.dx = false;
		Harness::scene().instrument_changed(true, false);
		expect(fn(h.w.state.columns.right)).not_().to_equal(fn(kDx));
		expect(fn(h.w.state.columns.right)).not_().to_equal(fn(h.w.state.columns.left));
	});

	it("leaves the columns alone when a non-synth takes the clip", _ {
		Harness h;
		h.w.state.columns.right = kDx;
		Harness::scene().instrument_changed(false, false);
		expect(fn(h.w.state.columns.right)).to_equal(fn(kDx));
	});
});

describe keyboard_velocity_column("keyboard scene: the velocity column", $ {
	it("plays the notes after a tap at that pad's velocity: 15 on the bottom pad to 127 on the top, in steps of 16", _ {
		Harness h;
		for (uint8_t y = 0; y < 8; ++y) {
			h.tap(kLeft, y);
			h.w.events.clear();
			h.tap(3, 3);
			expect(h.w.velocity_of(68)).to_equal(15 + 16 * y);
		}
	});

	it("plays a note at the velocity of the column pad held with it, and keeps that velocity after the pad is let go", _ {
		Harness h;
		h.down(kLeft, 2);
		h.down(3, 3);
		expect(h.w.velocity_of(68)).to_equal(47);
		h.up(kLeft, 2);
		h.up(3, 3);
		h.tap(5, 3);
		expect(h.w.velocity_of(70)).to_equal(47);
		expect(h.w.state.columns.velocity.stored).to_equal(47u << kShift);
	});

	it("plays at 64 until a pad is pressed", _ {
		Harness h;
		h.tap(3, 3);
		expect(h.w.velocity_of(68)).to_equal(64);
	});

	it("moves the top velocity on a VERTICAL turn with the top pad held, and the bottom one with the bottom pad held", _ {
		Harness h;
		h.down(kLeft, 7);
		h.turn(EncoderRole::Vertical, -10);
		h.up(kLeft, 7);
		expect(h.w.state.columns.velocity.max).to_equal(117u << kShift);
		h.tap(kLeft, 7);
		h.tap(3, 3);
		expect(h.w.velocity_of(68)).to_equal(117);
		h.down(kLeft, 0);
		h.turn(EncoderRole::Vertical, 5);
		h.up(kLeft, 0);
		expect(h.w.state.columns.velocity.min).to_equal(20u << kShift);
		h.tap(kLeft, 0);
		h.w.events.clear();
		h.tap(3, 3);
		expect(h.w.velocity_of(68)).to_equal(20);
	});

	it("keeps the maximum between the minimum and 127", _ {
		Harness h;
		h.down(kLeft, 7);
		h.turn(EncoderRole::Vertical, 100);
		expect(h.w.state.columns.velocity.max).to_equal(127u << kShift);
		for (int i = 0; i < 200; ++i) {
			h.turn(EncoderRole::Vertical, -1);
		}
		expect(h.w.state.columns.velocity.max).to_equal(h.w.state.columns.velocity.min);
		h.up(kLeft, 7);
	});

	it("scrolls the layout, not the column, when a middle pad is held for the VERTICAL turn", _ {
		Harness h;
		h.down(kLeft, 3);
		h.turn(EncoderRole::Vertical, 1);
		h.up(kLeft, 3);
		expect(h.w.state.isomorphic.scroll_offset).to_equal(55);
		expect(h.w.state.columns.velocity.max).to_equal(127u << kShift);
		expect(h.w.state.columns.velocity.min).to_equal(15u << kShift);
	});

	it("closes a menu open over the view on the top-left pad, with the community setting on, and does nothing else", _ {
		Harness h;
		h.w.settings.sidebar_menu_exit = true;
		h.w.overlay_open = true;
		h.down(kLeft, 7);
		h.up(kLeft, 7);
		expect(h.w.overlays_closed).to_equal(1);
		expect(h.w.state.columns.velocity.stored).to_equal(64u << kShift);
		h.tap(kLeft, 7); // no menu now: the pad is the velocity column's again
		expect(h.w.state.columns.velocity.stored).to_equal(127u << kShift);
	});

	it("leaves the pad alone when the setting is off, whatever is open", _ {
		Harness h;
		h.w.overlay_open = true;
		h.tap(kLeft, 7);
		expect(h.w.overlays_closed).to_equal(0);
		expect(h.w.state.columns.velocity.stored).to_equal(127u << kShift);
	});
});

describe keyboard_mod_column("keyboard scene: the mod column", $ {
	it("sends the mod wheel the pad's value, which a tap leaves in place", _ {
		Harness h;
		const uint32_t step = (127u << kShift) / 7;
		h.down(kRight, 5);
		expect(h.w.mod_wheel.back()).to_equal(5 * step);
		h.up(kRight, 5);
		expect(h.w.mod_wheel.back()).to_equal(5 * step);
		expect(h.w.state.columns.mod.stored).to_equal(5 * step);
		h.tap(kRight, 0);
		expect(h.w.mod_wheel.back()).to_equal(0u);
		expect(h.w.state.columns.mod.stored).to_equal(0u);
	});

	it("tops out at 127 on the top pad", _ {
		Harness h;
		h.tap(kRight, 7);
		// Seven steps of a seventh of the range: a whole unit short of 127 before rounding.
		expect(h.w.mod_wheel.back() >> kShift).to_equal(126u);
		expect((h.w.mod_wheel.back() + (1u << (kShift - 1))) >> kShift).to_equal(127u);
	});

	it("moves its range on a VERTICAL turn with the top or bottom pad held", _ {
		Harness h;
		h.down(kRight, 7);
		h.turn(EncoderRole::Vertical, -27);
		h.up(kRight, 7);
		expect(h.w.state.columns.mod.max).to_equal(100u << kShift);
		h.down(kRight, 0);
		h.turn(EncoderRole::Vertical, 10);
		h.up(kRight, 0);
		expect(h.w.state.columns.mod.min).to_equal(10u << kShift);
		h.down(kRight, 0);
		h.turn(EncoderRole::Vertical, -50); // the minimum goes down to 0, no lower
		h.up(kRight, 0);
		expect(h.w.state.columns.mod.min).to_equal(0u);
	});

	it("puts the stored mod value back when the column is switched away", _ {
		Harness h;
		h.tap(kRight, 2); // latched
		const uint32_t stored = h.w.state.columns.mod.stored;
		h.w.mod_wheel.clear();
		h.column_next(kRight); // the top pad's press sends its value, the switch sends the latched one again
		expect(h.w.mod_wheel.size()).to_equal(size_t{2});
		expect(h.w.mod_wheel.back()).to_equal(stored);
		expect(h.w.state.columns.mod.display).to_equal(stored);
	});
});

describe keyboard_chord_column("keyboard scene: the chord column", $ {
	it("adds the chord's notes above each note played while its pad is held", _ {
		Harness h;
		h.w.state.columns.left = kChord;
		h.w.state.columns.right = kMod;
		h.down(kLeft, 3); // row 3: major, 0 4 7
		h.down(0, 0);
		expect(text(h.w.held())).to_equal(std::string{"50,54,57"});
		h.up(0, 0);
		h.up(kLeft, 3);
	});

	it("latches a tapped chord for every later note, and a second tap on the same pad lets it go", _ {
		Harness h;
		h.w.state.columns.left = kChord;
		h.w.state.columns.right = kMod;
		h.tap(kLeft, 5); // minor 7th: 0 3 7 10
		expect(h.w.state.columns.chord.default_chord).to_equal(uint8_t{6});
		h.down(0, 0);
		expect(text(h.w.held())).to_equal(std::string{"50,53,57,60"});
		h.up(0, 0);
		h.tap(kLeft, 5);
		expect(h.w.state.columns.chord.default_chord).to_equal(uint8_t{0});
		h.down(0, 0);
		expect(text(h.w.held())).to_equal(std::string{"50"});
		h.up(0, 0);
	});

	it("gives each row its chord: fifth, sus2, minor, major, sus4, minor 7th, dominant 7th, major 7th", _ {
		Harness h;
		h.w.state.columns.left = kChord;
		h.w.state.columns.right = kMod;
		const std::vector<std::string> expected{"50,57", "50,52,57", "50,53,57", "50,54,57",
		                                        "50,55,57", "50,53,57,60", "50,54,57,60", "50,54,57,61"};
		for (uint8_t y = 0; y < 8; ++y) {
			h.tap(kLeft, y);
			h.down(0, 0);
			expect(text(h.w.held())).to_equal(expected[y]);
			h.up(0, 0);
			h.tap(kLeft, y); // the same pad again: unlatched
		}
	});

	it("puts the latched chord back when the column is switched away", _ {
		Harness h;
		h.w.state.columns.left = kChord;
		h.w.state.columns.right = kMod;
		h.tap(kLeft, 3);
		h.column_next(kLeft);
		expect(h.w.state.columns.chord.active_chord).to_equal(h.w.state.columns.chord.default_chord);
	});
});

describe keyboard_chord_memory("keyboard scene: the clip's chord memory column", $ {
	/// @brief A clip showing the chord memory on the left, 61, 63 and 65 held.
	struct Held {
		Harness h;
		Held() {
			h.w.state.columns.left = kMem;
			h.w.state.columns.right = kMod;
			h.down(1, 2);
			h.down(3, 2);
			h.down(5, 2);
		}
	};

	it("stores the notes held into an empty slot when its pad is let go", _ {
		Held s;
		Harness& h = s.h;
		h.tap(kLeft, 1);
		const auto& mem = h.w.state.columns.chord_mem;
		expect(static_cast<int>(mem.note_count[1])).to_equal(3);
		// The slot keeps the notes in the order the pads are followed, which is not the order they were pressed in.
		expect(text(sorted(mem.notes[1], 3))).to_equal(std::string{"61,63,65"});
		expect(static_cast<int>(mem.note_count[0])).to_equal(0);
	});

	it("plays a stored slot's notes while its pad is held, and ends them when it is let go", _ {
		Harness h;
		h.w.state.columns.left = kMem;
		h.w.state.columns.right = kMod;
		h.w.state.columns.chord_mem.note_count[4] = 2;
		h.w.state.columns.chord_mem.notes[4] = {55, 62};
		h.down(kLeft, 4);
		expect(text(h.w.held())).to_equal(std::string{"55,62"});
		h.up(kLeft, 4);
		expect(h.w.held().empty()).to_be_true();
	});

	it("does not overwrite a filled slot, whatever is held, unless SHIFT is down", _ {
		Held s;
		Harness& h = s.h;
		h.w.state.columns.chord_mem.note_count[1] = 1;
		h.w.state.columns.chord_mem.notes[1] = {40};
		h.tap(kLeft, 1);
		expect(static_cast<int>(h.w.state.columns.chord_mem.note_count[1])).to_equal(1);
		expect(static_cast<int>(h.w.state.columns.chord_mem.notes[1][0])).to_equal(40);
	});

	it("overwrites a filled slot with the notes held when SHIFT is down", _ {
		Held s;
		Harness& h = s.h;
		h.w.state.columns.chord_mem.note_count[1] = 1;
		h.w.state.columns.chord_mem.notes[1] = {40};
		(void)h.button(ButtonId::Shift, true);
		h.down(kLeft, 1);
		h.up(kLeft, 1);
		(void)h.button(ButtonId::Shift, false);
		expect(static_cast<int>(h.w.state.columns.chord_mem.note_count[1])).to_equal(3);
		expect(text(sorted(h.w.state.columns.chord_mem.notes[1], 3))).to_equal(std::string{"61,63,65"});
	});

	it("clears a filled slot on SHIFT with no notes held", _ {
		Harness h;
		h.w.state.columns.left = kMem;
		h.w.state.columns.right = kMod;
		h.w.state.columns.chord_mem.note_count[3] = 2;
		h.w.state.columns.chord_mem.notes[3] = {50, 55};
		(void)h.button(ButtonId::Shift, true);
		h.down(kLeft, 3);
		h.up(kLeft, 3);
		(void)h.button(ButtonId::Shift, false);
		expect(static_cast<int>(h.w.state.columns.chord_mem.note_count[3])).to_equal(0);
	});

	it("keeps an empty slot empty when nothing is held", _ {
		Harness h;
		h.w.state.columns.left = kMem;
		h.w.state.columns.right = kMod;
		h.tap(kLeft, 6);
		expect(static_cast<int>(h.w.state.columns.chord_mem.note_count[6])).to_equal(0);
		expect(h.w.started().empty()).to_be_true();
	});

	it("recalls what a slot stored, as the same notes", _ {
		Held s;
		Harness& h = s.h;
		h.tap(kLeft, 1);
		h.up(1, 2);
		h.up(3, 2);
		h.up(5, 2);
		expect(h.w.held().empty()).to_be_true();
		h.down(kLeft, 1);
		expect(text(h.w.held())).to_equal(std::string{"61,63,65"});
		h.up(kLeft, 1);
		expect(h.w.held().empty()).to_be_true();
	});
});

describe keyboard_song_chord_memory("keyboard scene: the song's chord memory column", $ {
	it("stores the notes held in the song's slot, which another clip's keyboard then plays", _ {
		Harness h;
		h.w.state.columns.left = kSongMem;
		h.w.state.columns.right = kMod;
		h.down(1, 2);
		h.down(3, 2);
		h.tap(kLeft, 2);
		h.up(1, 2);
		h.up(3, 2);
		expect(static_cast<int>(h.w.song_chords[2].count)).to_equal(2);
		expect(text(sorted(h.w.song_chords[2].notes, 2))).to_equal(std::string{"61,63"});
		// Another clip: its own, empty, clip memory column, but the same song memory.
		Harness other;
		other.w.song_chords = h.w.song_chords;
		other.w.state.columns.left = kSongMem;
		other.w.state.columns.right = kMod;
		other.down(kLeft, 2);
		expect(text(other.w.held())).to_equal(std::string{"61,63"});
		other.up(kLeft, 2);
	});

	it("clears a slot on SHIFT with no notes held, and overwrites it with notes held and SHIFT down", _ {
		Harness h;
		h.w.state.columns.left = kSongMem;
		h.w.state.columns.right = kMod;
		h.w.song_chords[5] = bind::SongChord{.notes = {70, 74}, .count = 2};
		(void)h.button(ButtonId::Shift, true);
		h.down(kLeft, 5);
		h.up(kLeft, 5);
		(void)h.button(ButtonId::Shift, false);
		expect(static_cast<int>(h.w.song_chords[5].count)).to_equal(0);
		h.w.song_chords[5] = bind::SongChord{.notes = {70, 74}, .count = 2};
		h.down(0, 0);
		h.tap(kLeft, 5); // filled, no SHIFT: kept
		expect(static_cast<int>(h.w.song_chords[5].count)).to_equal(2);
		h.up(0, 0);
	});
});

describe keyboard_scale_column("keyboard scene: the scale column", $ {
	it("sets the song's scale to a pad's scale, and keeps it after the pad is let go", _ {
		Harness h;
		h.w.state.columns.left = kScale;
		h.w.state.columns.right = kMod;
		h.down(kLeft, 1);
		expect(h.w.edits.back()).to_equal(std::string{"set scale"});
		expect(is_scale(h.w.last_scale_set, deluge::music::built_in_scale("minor"))).to_be_true();
		h.up(kLeft, 1);
		expect(h.w.state.columns.scale_mode.current_pad).to_equal(1);
		h.tap(kLeft, 4);
		expect(is_scale(h.w.last_scale_set, deluge::music::built_in_scale("lydian"))).to_be_true();
		expect(h.w.state.columns.scale_mode.current_pad).to_equal(4);
	});

	it("keeps the pad on the scale the song refused", _ {
		Harness h;
		h.w.state.columns.left = kScale;
		h.w.state.columns.right = kMod;
		h.w.accepts_scale = false;
		h.tap(kLeft, 2);
		expect(h.w.state.columns.scale_mode.current_pad).to_equal(-1);
	});

	it("does not offer a scale the chord keyboard cannot play, and sets one it can", _ {
		Harness h;
		h.w.state.layout = KeyboardLayout::Chord;
		h.w.state.columns.left = kScale;
		h.w.state.columns.right = kMod;
		h.w.edits.clear();
		h.tap(kLeft, 7); // melodic minor: not a mode of major
		int sets = 0;
		for (const std::string& e : h.w.edits) {
			sets += e == "set scale" ? 1 : 0;
		}
		expect(sets).to_equal(0);
		h.tap(kLeft, 1); // minor
		expect(is_scale(h.w.last_scale_set, deluge::music::built_in_scale("minor"))).to_be_true();
	});

	it("gives a held pad the next scale no pad shows on a VERTICAL turn, leaving the layout unscrolled", _ {
		Harness h;
		h.w.state.columns.left = kScale;
		h.w.state.columns.right = kMod;
		const auto before = h.w.state.columns.scale_mode.scales;
		h.down(kLeft, 3);
		h.turn(EncoderRole::Vertical, 1);
		h.up(kLeft, 3);
		const auto& after = h.w.state.columns.scale_mode.scales;
		expect(static_cast<int>(after[3] == before[3])).to_equal(0);
		for (size_t a = 0; a < after.size(); ++a) {
			for (size_t b = a + 1; b < after.size(); ++b) {
				expect(static_cast<int>(after[a] == after[b])).to_equal(0);
			}
		}
		expect(h.w.state.isomorphic.scroll_offset).to_equal(50);
	});

	it("keeps a pad's scale on a VERTICAL turn when the song offers no other", _ {
		Harness h;
		h.w.state.columns.left = kScale;
		h.w.state.columns.right = kMod;
		h.w.offered = false;
		const auto before = h.w.state.columns.scale_mode.scales;
		h.down(kLeft, 3);
		h.turn(EncoderRole::Vertical, 1);
		h.up(kLeft, 3);
		expect(static_cast<int>(h.w.state.columns.scale_mode.scales == before)).to_equal(1);
	});
});

describe keyboard_dx_column("keyboard scene: the DX7 column", $ {
	it("switches the operator of a pad off or on when the pad is let go, the top pad being operator 0", _ {
		Harness h;
		h.w.dx.dx = true;
		h.w.state.columns.right = kDx;
		h.down(kRight, 7);
		expect(h.w.dx_toggles.empty()).to_be_true();
		h.up(kRight, 7);
		h.tap(kRight, 2);
		expect(h.w.dx_toggles.size()).to_equal(size_t{2});
		expect(h.w.dx_toggles[0]).to_equal(0);
		expect(h.w.dx_toggles[1]).to_equal(5);
	});

	it("opens the operator's page on SHIFT, and switches nothing", _ {
		Harness h;
		h.w.dx.dx = true;
		h.w.state.columns.right = kDx;
		(void)h.button(ButtonId::Shift, true);
		h.tap(kRight, 4);
		(void)h.button(ButtonId::Shift, false);
		expect(h.w.dx_toggles.empty()).to_be_true();
		expect(h.w.dx_pages.size()).to_equal(size_t{1});
		expect(h.w.dx_pages[0]).to_equal(3);
	});

	it("does nothing when the instrument is not a DX7", _ {
		Harness h;
		h.w.state.columns.right = kDx;
		h.tap(kRight, 4);
		expect(h.w.dx_toggles.empty()).to_be_true();
	});
});

describe keyboard_session_column("keyboard scene: the session macro column", $ {
	it("runs a macro when its pad is let go, with the modifiers held then", _ {
		Harness h;
		deluge::ui::scenes::bind::test::FakeSessionMacros macros;
		h.ports.macros = &macros;
		h.w.state.columns.right = kSession;
		h.down(kRight, 3);
		expect(macros.activations.empty()).to_be_true();
		h.up(kRight, 3);
		expect(macros.activations.size()).to_equal(size_t{1});
		expect(static_cast<int>(macros.activations[0].first)).to_equal(3);
		expect(macros.activations[0].second.shift).to_be_false();
		(void)h.button(ButtonId::Shift, true);
		h.tap(kRight, 5);
		(void)h.button(ButtonId::Shift, false);
		expect(macros.activations.size()).to_equal(size_t{2});
		expect(static_cast<int>(macros.activations[1].first)).to_equal(5);
		expect(macros.activations[1].second.shift).to_be_true();
	});

	it("steps a held macro's kind on a VERTICAL turn", _ {
		Harness h;
		h.w.state.columns.right = kSession;
		h.down(kRight, 2);
		h.turn(EncoderRole::Vertical, -1);
		h.up(kRight, 2);
		expect(h.w.macro_cycles.size()).to_equal(size_t{1});
		expect(static_cast<int>(h.w.macro_cycles[0].first)).to_equal(2);
		expect(h.w.macro_cycles[0].second).to_equal(-1);
	});
});
// clang-format on

DELUGE_SPEC(keyboard_columns_behaviour_spec, keyboard_column_switch, keyboard_velocity_column, keyboard_mod_column,
            keyboard_chord_column, keyboard_chord_memory, keyboard_song_chord_memory, keyboard_scale_column,
            keyboard_dx_column, keyboard_session_column)
