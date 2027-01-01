/// @file
/// @brief The keyboard scene's gestures: scale mode and the root, notes under a scroll, retriggers, the kit row
///        creator, the colour offset, and the holds that change what a turn does.
///
/// The rules are origin/main:src/deluge/gui/ui/keyboard/keyboard_screen.cpp.

#include "fakes.h"
#include "project/keyboard_state.h"
#include "project/track_kind.h"
#include "support/keyboard_behaviour.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "ui/scenes/bind/ports/clip_notes.h"

import deluge.music.core;

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.input;
import deluge.ui.shell.gesture;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace {

namespace kbd = deluge::ui::test::kbd;
namespace project = deluge::project;
namespace bind = deluge::ui::scenes::bind;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using kbd::Harness;
using project::KeyboardLayout;

std::string text(const std::vector<int32_t>& notes) {
	std::string out;
	for (const int32_t n : notes) {
		out += (out.empty() ? "" : ",") + std::to_string(n);
	}
	return out;
}

/// @brief The edits the fake clip saw, joined.
std::string edits_of(const Harness& h) {
	std::string out;
	for (const std::string& e : h.w.edits) {
		out += e + ";";
	}
	return out;
}

} // namespace

// clang-format off
describe keyboard_scale_button("keyboard scene: the SCALE button", $ {
	it("enters scale mode on the song's root on a tap, and leaves it on the next", _ {
		Harness h;
		h.w.clip.root_note = 3;
		h.press(ButtonId::Scale);
		expect(h.w.clip.in_scale_mode).to_be_true();
		expect(static_cast<int>(h.w.clip.root_note)).to_equal(3);
		expect(edits_of(h)).to_equal(std::string{"enter scale mode;"});
		h.press(ButtonId::Scale);
		expect(h.w.clip.in_scale_mode).to_be_false();
		expect(edits_of(h)).to_equal(std::string{"enter scale mode;exit scale mode;"});
	});

	it("does nothing on a kit, and says so", _ {
		Harness h{project::TrackKind::KIT, 8};
		h.open();
		(void)h.seen();
		h.press(ButtonId::Scale);
		expect(h.w.clip.in_scale_mode).to_be_false();
		expect(h.w.edits.empty()).to_be_true();
		expect(h.seen().size()).to_be_greater_than(size_t{0});
	});

	it("does not toggle scale mode when held past the hold time", _ {
		Harness h;
		h.hold(ButtonId::Scale, 500);
		expect(h.w.clip.in_scale_mode).to_be_false();
		expect(h.w.edits.empty()).to_be_true();
	});

	it("takes a pad pressed while it is held as the root, and plays no note", _ {
		Harness h;
		h.w.clip.in_scale_mode = true;
		(void)h.button(ButtonId::Scale, true);
		h.tap(3, 3); // note 68: G#
		(void)h.button(ButtonId::Scale, false);
		expect(static_cast<int>(h.w.clip.root_note)).to_equal(8);
		expect(h.w.started().empty()).to_be_true();
		expect(h.w.clip.in_scale_mode).to_be_true(); // the release did not toggle it: the hold was used
	});

	it("enters scale mode on the pad's note when the song is not in scale mode", _ {
		Harness h;
		(void)h.button(ButtonId::Scale, true);
		h.tap(3, 3);
		(void)h.button(ButtonId::Scale, false);
		expect(h.w.clip.in_scale_mode).to_be_true();
		expect(static_cast<int>(h.w.clip.root_note)).to_equal(8);
	});

	it("enters scale mode on the note of the one pad held when SCALE is pressed, and ends that note", _ {
		Harness h;
		h.down(3, 3);
		expect(text(h.w.held())).to_equal(std::string{"68"});
		(void)h.button(ButtonId::Scale, true);
		expect(h.w.clip.in_scale_mode).to_be_true();
		expect(static_cast<int>(h.w.clip.root_note)).to_equal(8);
		expect(h.w.held().empty()).to_be_true();
		h.up(3, 3);
		(void)h.button(ButtonId::Scale, false);
		expect(h.w.clip.in_scale_mode).to_be_true();
	});

	it("moves the root a semitone per SELECT detent while held, wrapping inside the octave", _ {
		Harness h;
		h.w.clip.in_scale_mode = true;
		h.w.clip.root_note = 0;
		(void)h.button(ButtonId::Scale, true);
		h.turn(EncoderRole::Select, 2);
		expect(static_cast<int>(h.w.clip.root_note)).to_equal(2);
		h.turn(EncoderRole::Select, -3);
		expect(static_cast<int>(h.w.clip.root_note)).to_equal(11);
		(void)h.button(ButtonId::Scale, false);
		expect(h.w.clip.in_scale_mode).to_be_true(); // the turn used the hold
	});

	it("steps the scale on a SELECT push while held, in scale mode only", _ {
		Harness h;
		(void)h.button(ButtonId::Scale, true);
		(void)h.button(ButtonId::SelectEnc, true);
		(void)h.button(ButtonId::SelectEnc, false);
		h.wait(300);
		(void)h.button(ButtonId::Scale, false);
		expect(edits_of(h)).to_equal(std::string{});
		Harness in_scale;
		in_scale.w.clip.in_scale_mode = true;
		(void)in_scale.button(ButtonId::Scale, true);
		(void)in_scale.button(ButtonId::SelectEnc, true);
		(void)in_scale.button(ButtonId::SelectEnc, false);
		in_scale.wait(300);
		(void)in_scale.button(ButtonId::Scale, false);
		expect(edits_of(in_scale)).to_equal(std::string{"cycle scale;"});
		expect(in_scale.w.clip.in_scale_mode).to_be_true();
	});

	it("keeps scale mode off for a layout that needs it off", _ {
		Harness h;
		h.w.settings.chord_layouts = true;
		h.w.state.layout = KeyboardLayout::Chord;
		h.open();
		expect(static_cast<int>(h.w.state.layout)).to_equal(static_cast<int>(KeyboardLayout::Chord));
		expect(h.w.clip.in_scale_mode).to_be_false();
		h.press(ButtonId::Scale); // a tap would enter it: the chord keyboard refuses
		expect(h.w.clip.in_scale_mode).to_be_false();
	});
});

describe keyboard_held_notes("keyboard scene: notes under turns and retriggers", $ {
	it("moves a held pad's note with the scroll: the old note ends, the new one starts", _ {
		Harness h;
		h.down(0, 0);
		h.turn(EncoderRole::Horizontal, 1);
		expect(text(h.w.held())).to_equal(std::string{"51"});
		h.turn(EncoderRole::Vertical, 1);
		expect(text(h.w.held())).to_equal(std::string{"56"});
		h.up(0, 0);
		expect(h.w.held().empty()).to_be_true();
		expect(text(h.w.started())).to_equal(std::string{"50,51,56"});
	});

	it("ends and restarts a note a second pad plays again", _ {
		Harness h;
		h.down(5, 0); // 55
		h.down(0, 1); // 55 again
		using bind::NoteOnCause;
		expect(h.w.events.size()).to_equal(size_t{3});
		expect(h.w.events[0].on).to_be_true();
		expect(static_cast<int>(h.w.events[0].cause)).to_equal(static_cast<int>(NoteOnCause::SolePress));
		expect(h.w.events[1].on).to_be_false();
		expect(h.w.events[2].on).to_be_true();
		expect(static_cast<int>(h.w.events[2].cause)).to_equal(static_cast<int>(NoteOnCause::Retrigger));
	});

	it("starts a lone pad as the sole press, and the pads of a chord as plain presses", _ {
		Harness h;
		h.down(0, 0);
		expect(static_cast<int>(h.w.events[0].cause)).to_equal(static_cast<int>(bind::NoteOnCause::SolePress));
		h.down(1, 0);
		expect(static_cast<int>(h.w.events[1].cause)).to_equal(static_cast<int>(bind::NoteOnCause::Press));
		h.up(0, 0);
		h.up(1, 0);
	});

	it("ends every note when the session is left for another view", _ {
		Harness h;
		h.down(0, 0);
		h.down(1, 0);
		Harness::scene().exit_audition();
		expect(h.w.held().empty()).to_be_true();
		expect(Harness::scene().gestures().has(deluge::ui::shell::Gesture::Auditioning)).to_be_false();
	});

	it("keeps a pad whose note does not sound from ending anything it never started", _ {
		Harness h;
		h.w.notes_sound = false;
		h.down(0, 0);
		expect(Harness::scene().gestures().has(deluge::ui::shell::Gesture::Auditioning)).to_be_false();
		h.up(0, 0);
		expect(h.w.held().empty()).to_be_true();
	});
});

describe keyboard_modifiers("keyboard scene: what the held buttons change", $ {
	it("moves the clip's colours on SHIFT + VERTICAL, and not the scroll", _ {
		Harness h;
		(void)h.button(ButtonId::Shift, true);
		h.turn(EncoderRole::Vertical, 2);
		(void)h.button(ButtonId::Shift, false);
		expect(h.w.clip.colour_offset).to_equal(2);
		expect(h.w.state.isomorphic.scroll_offset).to_equal(50);
	});

	it("scrolls instead on SHIFT + VERTICAL while a pad is held", _ {
		Harness h;
		h.down(0, 0);
		(void)h.button(ButtonId::Shift, true);
		h.turn(EncoderRole::Vertical, 1);
		(void)h.button(ButtonId::Shift, false);
		expect(h.w.clip.colour_offset).to_equal(0);
		expect(h.w.state.isomorphic.scroll_offset).to_equal(55);
		h.up(0, 0);
	});

	it("zooms velocity drums on HORIZONTAL with the horizontal encoder pressed", _ {
		Harness h{project::TrackKind::KIT, 20};
		h.open();
		(void)h.button(ButtonId::XEnc, true);
		h.turn(EncoderRole::Horizontal, 1);
		(void)h.button(ButtonId::XEnc, false);
		expect(h.w.state.drums.zoom_level).to_equal(9);
		expect(h.w.state.drums.scroll_offset).to_equal(0);
	});

	it("steps the voicing of each held chord on HORIZONTAL with the encoder pressed, within the voicings it has", _ {
		Harness h;
		h.w.settings.chord_layouts = true;
		h.w.state.layout = KeyboardLayout::ChordLibrary;
		h.down(0, 2); // chord 2 of the library
		(void)h.button(ButtonId::XEnc, true);
		h.turn(EncoderRole::Horizontal, 1);
		expect(static_cast<int>(h.w.state.chord_library.voicing_offset[2])).to_equal(1);
		h.turn(EncoderRole::Horizontal, 100);
		expect(static_cast<int>(h.w.state.chord_library.voicing_offset[2])).to_be_less_than(4);
		h.turn(EncoderRole::Horizontal, -100);
		expect(static_cast<int>(h.w.state.chord_library.voicing_offset[2])).to_equal(0);
		(void)h.button(ButtonId::XEnc, false);
		h.up(0, 2);
	});

	it("leaves BACK with the horizontal encoder held to the shell: the keyboard keeps no clear of its own", _ {
		Harness h;
		(void)h.button(ButtonId::XEnc, true);
		const deluge::ui::shell::Result r = h.button(ButtonId::Back, true);
		expect(r.handled).to_be_false();
		(void)h.button(ButtonId::Back, false);
		(void)h.button(ButtonId::XEnc, false);
	});
});

describe keyboard_kit_rows("keyboard scene: LOAD and KIT with a kit pad held", $ {
	it("makes a row for the held drum and lets the pad go", _ {
		Harness h{project::TrackKind::KIT, 8};
		h.open();
		h.down(0, 0);
		expect(h.w.held().size()).to_equal(size_t{1});
		(void)h.button(ButtonId::Load, true);
		(void)h.button(ButtonId::Load, false);
		expect(edits_of(h)).to_equal(std::string{"add kit row;"});
		expect(h.w.held().empty()).to_be_true();
		h.up(0, 0);
	});

	it("does nothing to a synth's held pad", _ {
		Harness h;
		h.down(0, 0);
		(void)h.button(ButtonId::Kit, true);
		(void)h.button(ButtonId::Kit, false);
		expect(edits_of(h)).to_equal(std::string{});
		h.up(0, 0);
	});

	it("makes no row without a pad held", _ {
		Harness h{project::TrackKind::KIT, 8};
		h.open();
		(void)h.button(ButtonId::Load, true);
		(void)h.button(ButtonId::Load, false);
		expect(edits_of(h)).to_equal(std::string{});
	});
});

describe keyboard_leaving("keyboard scene: leaving the view", $ {
	it("does not leave on a KEYBOARD release that cycled the layout, and leaves on the next unused one", _ {
		Harness h;
		bind::test::RecordingRootViews views;
		h.ports.root_views = &views;
		h.open();
		h.cycle_layout();
		expect(views.calls.empty()).to_be_true();
		(void)h.button(ButtonId::Keyboard, true);
		(void)h.button(ButtonId::Keyboard, false);
		expect(views.calls.size()).to_equal(size_t{1});
		expect(views.calls[0]).to_equal(std::string{"instrument clip"});
	});

	it("does not leave for SESSION while a pad is held, or while SCALE is", _ {
		Harness h;
		bind::test::RecordingRootViews views;
		h.ports.root_views = &views;
		h.down(0, 0);
		(void)h.button(ButtonId::Session, true);
		(void)h.button(ButtonId::Session, false);
		h.up(0, 0);
		(void)h.button(ButtonId::Scale, true);
		(void)h.button(ButtonId::Session, true);
		(void)h.button(ButtonId::Session, false);
		(void)h.button(ButtonId::Scale, false);
		for (const std::string& call : views.calls) {
			expect(call).not_().to_equal(std::string{"session"});
		}
	});
});
// clang-format on

DELUGE_SPEC(keyboard_scene_behaviour_spec, keyboard_scale_button, keyboard_held_notes, keyboard_modifiers,
            keyboard_kit_rows, keyboard_leaving)
