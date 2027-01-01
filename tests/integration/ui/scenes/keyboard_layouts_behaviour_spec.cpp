/// @file
/// @brief The keyboard's layouts: which note each pad plays given the clip's scale, root and scroll, how the turns
///        scroll and zoom them inside their bounds, and how a layout change moves the clip into or out of scale mode.
///
/// Expected notes come from each layout's rule (origin/main:src/deluge/gui/ui/keyboard/layout/*.cpp), worked from the
/// state a case sets, not from what the scene answers.

#include "project/keyboard_state.h"
#include "project/track_kind.h"
#include "support/keyboard_behaviour.h"

#include <algorithm>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

import deluge.music.core;

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.input;
import deluge.ui.shell.gesture;
import deluge.ui.shell.profile;

namespace {

namespace kbd = deluge::ui::test::kbd;
namespace project = deluge::project;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using kbd::Harness;
using project::KeyboardLayout;

/// @brief @p notes as "a,b,c", for a readable failure.
std::string text(const std::vector<int32_t>& notes) {
	std::string out;
	for (const int32_t n : notes) {
		out += (out.empty() ? "" : ",") + std::to_string(n);
	}
	return out;
}

/// @brief The notes pad (x, y) plays when pressed alone, the pad let go after.
std::string played_by(Harness& h, uint8_t x, uint8_t y) {
	h.w.events.clear();
	h.down(x, y);
	std::vector<int32_t> notes = h.w.held();
	h.up(x, y);
	return text(notes);
}

/// @brief The top note the keyboard can play: twelve octaves of notes, 0-143.
constexpr int32_t kTopNote = 144;

/// @brief The layouts' own bounds on their state, as origin/main's `offsetPads` and encoder handlers keep them. The
///        in-key bound is in pad indices (a seven-note scale: seven to the octave).
bool state_in_bounds(const project::KeyboardState& s, KeyboardLayout layout, int32_t scale_notes) {
	switch (layout) {
	case KeyboardLayout::Isomorphic:
		return s.isomorphic.row_interval >= 1 && s.isomorphic.row_interval <= 16 && s.isomorphic.scroll_offset >= 0
		       && s.isomorphic.scroll_offset + 7 * s.isomorphic.row_interval + 15 <= kTopNote;
	case KeyboardLayout::InKey:
		return s.in_key.row_interval >= 1 && s.in_key.row_interval <= 16 && s.in_key.scroll_offset >= 0
		       && s.in_key.scroll_offset + 7 * s.in_key.row_interval + 15 <= 12 * scale_notes;
	case KeyboardLayout::Piano:
		return s.piano.scroll_offset >= 0 && s.piano.scroll_offset <= 9 && s.piano.note_offset >= 0
		       && s.piano.note_offset <= 7;
	case KeyboardLayout::ChordLibrary:
		return s.chord_library.chord_row_offset <= project::kChordLibraryChords - 8;
	case KeyboardLayout::Drums:
		return s.drums.zoom_level >= 0 && s.drums.zoom_level <= 12 && s.drums.scroll_offset >= 0;
	default:
		return true;
	}
}

} // namespace

// clang-format off
describe keyboard_isomorphic("keyboard scene: the isomorphic layout", $ {
	it("plays scroll + x + row_interval * y on each pad", _ {
		Harness h;
		// The defaults: scroll 50, a row a fourth (5) above the one below.
		expect(played_by(h, 0, 0)).to_equal(std::string{"50"});
		expect(played_by(h, 3, 3)).to_equal(std::string{"68"});
		expect(played_by(h, 15, 7)).to_equal(std::string{"100"});
		h.w.state.isomorphic.scroll_offset = 20;
		h.w.state.isomorphic.row_interval = 7;
		expect(played_by(h, 4, 2)).to_equal(std::string{"38"});
	});

	it("starts a pressed pad's note on the press and ends it on the release", _ {
		Harness h;
		h.down(3, 3);
		expect(text(h.w.held())).to_equal(std::string{"68"});
		expect(Harness::scene().gestures().has(deluge::ui::shell::Gesture::Auditioning)).to_be_true();
		expect(h.w.events.size()).to_equal(size_t{1});
		expect(h.w.events[0].velocity).to_equal(64);
		h.up(3, 3);
		expect(text(h.w.held())).to_equal(std::string{});
		expect(Harness::scene().gestures().has(deluge::ui::shell::Gesture::Auditioning)).to_be_false();
		expect(h.w.events.size()).to_equal(size_t{2});
		expect(h.w.events[1].on).to_be_false();
	});

	it("plays pads together and lets each go on its own release", _ {
		Harness h;
		h.down(0, 0);
		h.down(2, 1);
		expect(text(h.w.held())).to_equal(std::string{"50,57"});
		h.up(0, 0);
		expect(text(h.w.held())).to_equal(std::string{"57"});
		h.up(2, 1);
		expect(h.w.held().empty()).to_be_true();
	});

	it("plays a note once when two pads share it, and lets it go with the last of them", _ {
		Harness h;
		// (5, 0) and (0, 1) are both 55 at a row interval of 5.
		h.down(5, 0);
		h.down(0, 1);
		expect(text(h.w.held())).to_equal(std::string{"55"});
		h.up(5, 0);
		expect(text(h.w.held())).to_equal(std::string{"55"});
		h.up(0, 1);
		expect(h.w.held().empty()).to_be_true();
	});

	it("follows ten pads at once and ignores an eleventh", _ {
		Harness h;
		for (uint8_t i = 0; i < 11; ++i) {
			h.down(i, 0);
		}
		expect(h.w.held().size()).to_equal(size_t{10});
		expect(text(h.w.held())).to_equal(std::string{"50,51,52,53,54,55,56,57,58,59"});
		for (uint8_t i = 0; i < 11; ++i) {
			h.up(i, 0);
		}
		expect(h.w.held().empty()).to_be_true();
	});

	it("scrolls one note per HORIZONTAL detent and one row per VERTICAL detent", _ {
		Harness h;
		h.turn(EncoderRole::Horizontal, 1);
		expect(h.w.state.isomorphic.scroll_offset).to_equal(51);
		h.turn(EncoderRole::Vertical, 1);
		expect(h.w.state.isomorphic.scroll_offset).to_equal(56);
		h.turn(EncoderRole::Vertical, -2);
		expect(h.w.state.isomorphic.scroll_offset).to_equal(46);
		expect(played_by(h, 0, 0)).to_equal(std::string{"46"});
	});

	it("refuses a scroll that would show the top row only in part, at both ends", _ {
		Harness h;
		// Highest scroll: the top-right pad is the last note, 143: 144 - (7 * 5 + 15) = 94.
		for (int i = 0; i < 60; ++i) {
			h.turn(EncoderRole::Horizontal, 1);
		}
		expect(h.w.state.isomorphic.scroll_offset).to_equal(94);
		// The top-right pad is note 144, one past the keyboard: it plays nothing, and its neighbour the top note.
		expect(played_by(h, 15, 7)).to_equal(std::string{});
		expect(played_by(h, 14, 7)).to_equal(std::string{"143"});
	});

	it("keeps the bottom of the range at note 0", _ {
		Harness h;
		h.w.state.isomorphic.scroll_offset = 3;
		h.turn(EncoderRole::Horizontal, -10);
		expect(h.w.state.isomorphic.scroll_offset).to_equal(3);
		h.turn(EncoderRole::Horizontal, -1);
		h.turn(EncoderRole::Horizontal, -1);
		h.turn(EncoderRole::Horizontal, -1);
		h.turn(EncoderRole::Horizontal, -1);
		expect(h.w.state.isomorphic.scroll_offset).to_equal(0);
	});

	it("moves the row interval on SHIFT + HORIZONTAL, within 1 to 16, and leaves the scroll where it was", _ {
		Harness h;
		(void)h.button(ButtonId::Shift, true);
		h.turn(EncoderRole::Horizontal, 2);
		expect(h.w.state.isomorphic.row_interval).to_equal(7);
		expect(h.w.state.isomorphic.scroll_offset).to_equal(50);
		h.turn(EncoderRole::Horizontal, 100);
		expect(h.w.state.isomorphic.row_interval).to_equal(16);
		h.turn(EncoderRole::Horizontal, -100);
		expect(h.w.state.isomorphic.row_interval).to_equal(1);
		(void)h.button(ButtonId::Shift, false);
		// The interval of 16 pulled the scroll back to its highest, 144 - (7 * 16 + 15) = 17; then rows are a note apart.
		expect(h.w.state.isomorphic.scroll_offset).to_equal(17);
		expect(played_by(h, 0, 4)).to_equal(std::string{"21"});
	});

	it("pulls the scroll back in range when a wider row interval would push the top row off the keyboard", _ {
		Harness h;
		h.w.state.isomorphic.scroll_offset = 94;
		(void)h.button(ButtonId::Shift, true);
		h.turn(EncoderRole::Horizontal, 5); // 5 -> 10: the highest scroll is 144 - (7 * 10 + 15) = 59
		(void)h.button(ButtonId::Shift, false);
		expect(h.w.state.isomorphic.row_interval).to_equal(10);
		expect(h.w.state.isomorphic.scroll_offset).to_equal(59);
	});

});

describe keyboard_in_key("keyboard scene: the in-key layout", $ {
	it("plays the scale's notes only: pad index n is octave n / count, degree n % count", _ {
		Harness h;
		h.w.state.layout = KeyboardLayout::InKey;
		h.w.clip.in_scale_mode = true;
		// C major, scroll 21 (three octaves of seven), a row three degrees up. Pad index = 21 + x + 3y.
		expect(played_by(h, 0, 0)).to_equal(std::string{"36"});  // index 21: octave 3, degree 0
		expect(played_by(h, 2, 1)).to_equal(std::string{"45"});  // index 26: octave 3, degree 5 = A
		expect(played_by(h, 7, 0)).to_equal(std::string{"48"});  // index 28: octave 4, degree 0
		expect(played_by(h, 15, 7)).to_equal(std::string{"98"}); // index 57: octave 8, degree 1 = 2
	});

	it("adds the song's root to every note", _ {
		Harness h;
		h.w.state.layout = KeyboardLayout::InKey;
		h.w.clip.in_scale_mode = true;
		h.w.clip.root_note = 2; // D major: the same degrees, two semitones up
		expect(played_by(h, 0, 0)).to_equal(std::string{"38"});
		expect(played_by(h, 2, 1)).to_equal(std::string{"47"});
	});

	it("follows a scale of another size: five to the octave for a pentatonic", _ {
		Harness h;
		h.w.state.layout = KeyboardLayout::InKey;
		h.w.clip.in_scale_mode = true;
		h.w.clip.scale_notes = deluge::music::PitchClassSet{0, 3, 5, 7, 10};
		h.w.state.in_key.scroll_offset = 10; // two octaves of five
		expect(played_by(h, 0, 0)).to_equal(std::string{"24"});  // index 10: octave 2, degree 0
		expect(played_by(h, 1, 0)).to_equal(std::string{"27"});  // degree 1 = a minor third
		expect(played_by(h, 4, 0)).to_equal(std::string{"34"});  // index 14: octave 2, degree 4 = 10
		expect(played_by(h, 5, 0)).to_equal(std::string{"36"});  // index 15: octave 3, degree 0
	});

	it("plays only notes of the scale, from every pad", _ {
		Harness h;
		h.w.state.layout = KeyboardLayout::InKey;
		h.w.clip.in_scale_mode = true;
		h.w.clip.root_note = 5;
		const deluge::music::PitchClassSet scale = h.w.clip.scale_notes;
		for (uint8_t y = 0; y < 8; ++y) {
			for (uint8_t x = 0; x < 16; ++x) {
				h.down(x, y);
				for (const int32_t n : h.w.held()) {
					expect(scale.contains(static_cast<uint8_t>(deluge::music::pitch_class(n - 5)))).to_be_true();
				}
				h.up(x, y);
			}
		}
	});

	it("scrolls one scale degree per HORIZONTAL detent and one row per VERTICAL detent", _ {
		Harness h;
		h.w.state.layout = KeyboardLayout::InKey;
		h.w.clip.in_scale_mode = true;
		h.turn(EncoderRole::Horizontal, 1);
		expect(h.w.state.in_key.scroll_offset).to_equal(22);
		h.turn(EncoderRole::Vertical, 1);
		expect(h.w.state.in_key.scroll_offset).to_equal(25);
		expect(played_by(h, 0, 0)).to_equal(std::string{"43"}); // index 25: octave 3, degree 4 = G
	});
});

describe keyboard_piano("keyboard scene: the piano layout", $ {
	it("puts the white keys on the even rows and the black keys on the odd rows, two rows to the octave", _ {
		Harness h;
		h.w.state.layout = KeyboardLayout::Piano;
		// Scroll 3: the octave from note 36. Row 0: C D E F G A B; row 1: C# D# . F# G# A#.
		expect(played_by(h, 0, 0)).to_equal(std::string{"36"});
		expect(played_by(h, 1, 0)).to_equal(std::string{"38"});
		expect(played_by(h, 2, 0)).to_equal(std::string{"40"});
		expect(played_by(h, 3, 0)).to_equal(std::string{"41"});
		expect(played_by(h, 6, 0)).to_equal(std::string{"47"});
		expect(played_by(h, 7, 0)).to_equal(std::string{"48"}); // the next octave's C
		expect(played_by(h, 1, 1)).to_equal(std::string{"37"});
		expect(played_by(h, 2, 1)).to_equal(std::string{"39"});
		expect(played_by(h, 4, 1)).to_equal(std::string{"42"});
		expect(played_by(h, 0, 2)).to_equal(std::string{"48"}); // two rows up: an octave up
	});

	it("plays nothing on a pad with no key: between E and F, between B and C", _ {
		Harness h;
		h.w.state.layout = KeyboardLayout::Piano;
		expect(played_by(h, 0, 1)).to_equal(std::string{});
		expect(played_by(h, 3, 1)).to_equal(std::string{});
		expect(h.w.events.empty()).to_be_true();
	});

	it("moves a whole octave per VERTICAL detent within 0 to 9, and a key per HORIZONTAL detent within 0 to 7", _ {
		Harness h;
		h.w.state.layout = KeyboardLayout::Piano;
		h.turn(EncoderRole::Vertical, 1);
		expect(h.w.state.piano.scroll_offset).to_equal(4);
		for (int i = 0; i < 50; ++i) {
			h.turn(EncoderRole::Vertical, 1);
		}
		expect(h.w.state.piano.scroll_offset).to_equal(9);
		for (int i = 0; i < 50; ++i) {
			h.turn(EncoderRole::Vertical, -1);
		}
		expect(h.w.state.piano.scroll_offset).to_equal(0);
		h.turn(EncoderRole::Horizontal, 1);
		expect(h.w.state.piano.note_offset).to_equal(1);
		for (int i = 0; i < 20; ++i) {
			h.turn(EncoderRole::Horizontal, 1);
		}
		expect(h.w.state.piano.note_offset).to_equal(7);
		for (int i = 0; i < 20; ++i) {
			h.turn(EncoderRole::Horizontal, -1);
		}
		expect(h.w.state.piano.note_offset).to_equal(0);
	});

	it("shifts the keys along the row with the horizontal offset: one key over, the next white key", _ {
		Harness h;
		h.w.state.layout = KeyboardLayout::Piano;
		h.w.state.piano.note_offset = 1;
		expect(played_by(h, 0, 0)).to_equal(std::string{"38"}); // D
		expect(played_by(h, 6, 0)).to_equal(std::string{"48"}); // x + offset = 7: the next C
	});
});

describe keyboard_norns("keyboard scene: the norns layout", $ {
	it("plays pad number x + 16 * y at the clip's default velocity, and does not scroll", _ {
		Harness h;
		h.w.state.layout = KeyboardLayout::Norns;
		h.w.clip.default_velocity = 90;
		h.down(3, 2);
		expect(text(h.w.held())).to_equal(std::string{"35"});
		expect(h.w.velocity_of(35)).to_equal(90);
		h.up(3, 2);
		h.turn(EncoderRole::Horizontal, 3);
		h.turn(EncoderRole::Vertical, 3);
		expect(played_by(h, 3, 2)).to_equal(std::string{"35"});
	});
});

describe keyboard_velocity_drums("keyboard scene: velocity drums", $ {
	it("plays a kit row per pad: at the default zoom each 4x4 block of pads is one row", _ {
		Harness h{project::TrackKind::KIT, 8};
		h.open();
		expect(static_cast<int>(h.w.state.layout)).to_equal(static_cast<int>(KeyboardLayout::Drums));
		expect(played_by(h, 0, 0)).to_equal(std::string{"0"});
		expect(played_by(h, 3, 3)).to_equal(std::string{"0"});
		expect(played_by(h, 4, 0)).to_equal(std::string{"1"});
		expect(played_by(h, 12, 0)).to_equal(std::string{"3"});
		expect(played_by(h, 0, 4)).to_equal(std::string{"4"});
		expect(played_by(h, 15, 7)).to_equal(std::string{"7"});
	});

	it("plays nothing on a pad past the kit's last row", _ {
		Harness h{project::TrackKind::KIT, 3};
		h.open();
		expect(played_by(h, 8, 0)).to_equal(std::string{"2"});
		expect(played_by(h, 12, 0)).to_equal(std::string{});
		expect(played_by(h, 0, 4)).to_equal(std::string{});
	});

	it("plays softer at the bottom-left of a pad and louder at the top-right, rising along each row and up each column", _ {
		Harness h{project::TrackKind::KIT, 8};
		h.open();
		int32_t previous = 0;
		for (uint8_t x = 0; x < 4; ++x) {
			h.w.events.clear();
			h.tap(x, 0);
			const int32_t v = h.w.velocity_of(0);
			expect(v).to_be_greater_than(previous);
			previous = v;
		}
		previous = 0;
		for (uint8_t y = 0; y < 4; ++y) {
			h.w.events.clear();
			h.tap(0, y);
			const int32_t v = h.w.velocity_of(0);
			expect(v).to_be_greater_than(previous);
			previous = v;
		}
		h.w.events.clear();
		h.tap(3, 3);
		expect(h.w.velocity_of(0)).to_equal(127); // the whole 255 range, halved
	});

	it("plays every pad of a one-pad-per-row zoom at the device's default velocity", _ {
		Harness h{project::TrackKind::KIT, 20};
		h.w.state.drums.zoom_level = 0;
		h.w.settings.default_velocity = 80;
		h.open();
		h.tap(5, 0);
		expect(h.w.velocity_of(5)).to_equal(80);
	});

	it("selects the drum a fresh press plays", _ {
		Harness h{project::TrackKind::KIT, 8};
		h.open();
		h.down(4, 0);
		h.down(0, 4);
		// Each evaluation while a press is fresh selects again, so both are among the selections.
		expect(std::ranges::count(h.w.selected_drums, 1)).to_be_greater_than(0);
		expect(std::ranges::count(h.w.selected_drums, 4)).to_be_greater_than(0);
	});

	it("scrolls a pad row of drums per VERTICAL detent and a drum per HORIZONTAL, inside the kit", _ {
		Harness h{project::TrackKind::KIT, 20};
		h.open();
		h.turn(EncoderRole::Horizontal, 1);
		expect(h.w.state.drums.scroll_offset).to_equal(1);
		h.turn(EncoderRole::Vertical, 1);
		expect(h.w.state.drums.scroll_offset).to_equal(5); // four drums to a pad row
		h.turn(EncoderRole::Vertical, 100);
		expect(h.w.state.drums.scroll_offset).to_equal(12); // 20 rows less the 8 on screen
		h.turn(EncoderRole::Vertical, -100);
		expect(h.w.state.drums.scroll_offset).to_equal(0);
		expect(played_by(h, 0, 0)).to_equal(std::string{"0"});
		h.turn(EncoderRole::Horizontal, 3);
		expect(played_by(h, 0, 0)).to_equal(std::string{"3"});
	});

	it("zooms on SHIFT + HORIZONTAL between 0 and 12, and not past either end", _ {
		Harness h{project::TrackKind::KIT, 20};
		h.open();
		(void)h.button(ButtonId::Shift, true);
		h.turn(EncoderRole::Horizontal, 1);
		expect(h.w.state.drums.zoom_level).to_equal(9);
		h.turn(EncoderRole::Horizontal, 10); // past the top: refused
		expect(h.w.state.drums.zoom_level).to_equal(9);
		h.turn(EncoderRole::Horizontal, 3);
		expect(h.w.state.drums.zoom_level).to_equal(12);
		h.turn(EncoderRole::Horizontal, -13); // past the bottom: refused
		expect(h.w.state.drums.zoom_level).to_equal(12);
		h.turn(EncoderRole::Horizontal, -12);
		expect(h.w.state.drums.zoom_level).to_equal(0);
		h.turn(EncoderRole::Horizontal, -1);
		expect(h.w.state.drums.zoom_level).to_equal(0);
		(void)h.button(ButtonId::Shift, false);
	});
});

describe keyboard_layout_cycle("keyboard scene: cycling the layout", $ {
	it("walks isomorphic, in key, piano and back for a synth, skipping drums and the layouts the settings hide", _ {
		Harness h;
		h.open();
		expect(static_cast<int>(h.w.state.layout)).to_equal(static_cast<int>(KeyboardLayout::Isomorphic));
		h.cycle_layout();
		expect(static_cast<int>(h.w.state.layout)).to_equal(static_cast<int>(KeyboardLayout::InKey));
		h.cycle_layout();
		expect(static_cast<int>(h.w.state.layout)).to_equal(static_cast<int>(KeyboardLayout::Piano));
		h.cycle_layout();
		expect(static_cast<int>(h.w.state.layout)).to_equal(static_cast<int>(KeyboardLayout::Isomorphic));
		h.cycle_layout(-1);
		expect(static_cast<int>(h.w.state.layout)).to_equal(static_cast<int>(KeyboardLayout::Piano));
	});

	it("takes the chord layouts and norns into the cycle when their settings are on", _ {
		Harness h;
		h.w.settings.chord_layouts = true;
		h.w.settings.norns_layout = true;
		h.open();
		std::vector<int> seen;
		for (int i = 0; i < 7; ++i) {
			seen.push_back(static_cast<int>(h.w.state.layout));
			h.cycle_layout();
		}
		const std::vector<int> expected{0, 1, 2, 3, 4, 6, 0}; // drums are a kit's
		expect(text(std::vector<int32_t>(seen.begin(), seen.end()))).to_equal(text(std::vector<int32_t>(expected.begin(), expected.end())));
	});

	it("skips a layout the instrument cannot show whichever way the turn goes, so a long turn lands on one it can", _ {
		Harness h;
		h.open();
		h.cycle_layout(5); // index 5 is drums: a synth's search goes on past norns (hidden) to isomorphic
		expect(static_cast<int>(h.w.state.layout)).to_equal(static_cast<int>(KeyboardLayout::Isomorphic));
		h.cycle_layout(-4); // index -4 wraps to norns (hidden), then down past drums and the hidden chord layouts to piano
		expect(static_cast<int>(h.w.state.layout)).to_equal(static_cast<int>(KeyboardLayout::Piano));
	});

	it("keeps a kit on velocity drums", _ {
		Harness h{project::TrackKind::KIT, 8};
		h.open();
		h.cycle_layout();
		h.cycle_layout(-1);
		expect(static_cast<int>(h.w.state.layout)).to_equal(static_cast<int>(KeyboardLayout::Drums));
	});

	it("opens a clip saved on a layout its instrument cannot show on the first it can", _ {
		Harness synth;
		synth.w.state.layout = KeyboardLayout::Drums;
		synth.open();
		expect(static_cast<int>(synth.w.state.layout)).to_equal(static_cast<int>(KeyboardLayout::Isomorphic));
		Harness kit{project::TrackKind::KIT, 8};
		kit.w.state.layout = KeyboardLayout::Piano;
		kit.open();
		expect(static_cast<int>(kit.w.state.layout)).to_equal(static_cast<int>(KeyboardLayout::Drums));
	});

	it("enters scale mode for the in-key layout and leaves it for the chord keyboard", _ {
		Harness h;
		h.w.settings.chord_layouts = true;
		h.open();
		expect(h.w.clip.in_scale_mode).to_be_false();
		h.cycle_layout(); // in key: needs scale mode
		expect(h.w.clip.in_scale_mode).to_be_true();
		h.cycle_layout(); // piano: leaves the mode as it is
		expect(h.w.clip.in_scale_mode).to_be_true();
		h.cycle_layout(); // the chord keyboard: needs it off
		expect(static_cast<int>(h.w.state.layout)).to_equal(static_cast<int>(KeyboardLayout::Chord));
		expect(h.w.clip.in_scale_mode).to_be_false();
	});

	it("leaves no note sounding after a layout change under a held pad", _ {
		Harness h;
		h.open();
		h.down(3, 3);
		expect(text(h.w.held())).to_equal(std::string{"68"});
		h.cycle_layout();
		h.up(3, 3);
		expect(h.w.held().empty()).to_be_true();
	});

	it("writes the layout it chose back to the clip", _ {
		Harness h;
		h.open();
		const int32_t writes = h.w.state_writes;
		h.cycle_layout();
		expect(h.w.state_writes).to_be_greater_than(writes);
	});
});

describe keyboard_random_walk("keyboard scene: scroll and zoom stay inside their bounds under any gesture walk", $ {
	it("keeps every layout's scroll, interval and zoom in range, and every pad on a note of the keyboard", _ {
		for (const KeyboardLayout layout :
		     {KeyboardLayout::Isomorphic, KeyboardLayout::InKey, KeyboardLayout::Piano, KeyboardLayout::ChordLibrary,
		      KeyboardLayout::Drums}) {
			const bool kit = layout == KeyboardLayout::Drums;
			Harness h{kit ? project::TrackKind::KIT : project::TrackKind::SYNTH, kit ? 37 : 0};
			h.w.clip.in_scale_mode = layout == KeyboardLayout::InKey;
			h.w.state.layout = layout;
			std::mt19937 rng{20261220u + static_cast<uint32_t>(layout)};
			for (int step = 0; step < 400; ++step) {
				const bool shift = rng() % 4 == 0;
				const EncoderRole role = rng() % 2 == 0 ? EncoderRole::Vertical : EncoderRole::Horizontal;
				const int32_t detents = static_cast<int32_t>(rng() % 7) - 3;
				// The in-key layout's interval is kept short: origin/main's bound on the scroll goes negative for a
				// long interval over a seven-note scale.
				if (layout == KeyboardLayout::InKey && shift && h.w.state.in_key.row_interval + detents > 8) {
					continue;
				}
				(void)h.button(ButtonId::Shift, shift);
				h.turn(role, detents);
				(void)h.button(ButtonId::Shift, false);
				expect(state_in_bounds(h.w.state, layout, 7)).to_be_true(std::to_string(step));
				if (layout != KeyboardLayout::ChordLibrary && layout != KeyboardLayout::Drums) {
					for (const auto [x, y] : {std::pair<uint8_t, uint8_t>{0, 0}, {15, 7}}) {
						h.down(x, y);
						for (const int32_t n : h.w.held()) {
							expect(n).to_be_between(0, kTopNote - 1);
						}
						h.up(x, y);
					}
				}
			}
			expect(h.w.held().empty()).to_be_true();
		}
	});
});
// clang-format on

DELUGE_SPEC(keyboard_layouts_behaviour_spec, keyboard_isomorphic, keyboard_in_key, keyboard_piano, keyboard_norns,
            keyboard_velocity_drums, keyboard_layout_cycle, keyboard_random_walk)
