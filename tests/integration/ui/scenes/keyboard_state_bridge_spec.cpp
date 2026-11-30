/// @file
/// @brief The clip's legacy keyboard state and `project::KeyboardState` convert both ways without losing a field, so
///        the ports can hand the scene plain data while the legacy keyboard still keeps the clip's.

#include "gui/ui/keyboard/keyboard_state_bridge.h"
#include "gui/ui/keyboard/state_data.h"
#include "storage/flash_storage.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

namespace kb = deluge::gui::ui::keyboard;
using deluge::project::KeyboardColumn;
using PlainLayout = deluge::project::KeyboardLayout;

namespace {

/// @brief A state with every field away from its default.
deluge::project::KeyboardState varied() {
	deluge::project::KeyboardState s;
	s.layout = PlainLayout::ChordLibrary;
	s.isomorphic = {.scroll_offset = 41, .row_interval = 7};
	s.drums = {.scroll_offset = 3, .zoom_level = 4};
	s.in_key = {.scroll_offset = 9, .row_interval = 4};
	s.piano = {.scroll_offset = 5, .note_offset = 2};
	s.chord = {.note_offset = 36, .mod_offset = 1, .scale_offset = 2, .auto_voice_leading = true};
	s.chord_library.row_interval = 7;
	s.chord_library.scroll_offset = 2;
	s.chord_library.note_offset = 40;
	s.chord_library.row_colour_multiplier = 3;
	s.chord_library.voicing_offset[4] = 2;
	s.chord_library.chord_row_offset = 6;
	s.columns.velocity = {.stored = 100u << 24, .display = 90u << 24, .min = 20u << 24, .max = 110u << 24};
	s.columns.mod = {.stored = 30u << 24, .display = 20u << 24, .min = 5u << 24, .max = 100u << 24};
	s.columns.chord = {.semitone_offsets = {4, 7, 11, 0}, .active_chord = 4, .default_chord = 3};
	s.columns.chord_mem.note_count[1] = 3;
	s.columns.chord_mem.notes[1] = {60, 64, 67};
	s.columns.chord_mem.active = 1;
	s.columns.song_chord_mem.active = 2;
	s.columns.scale_mode.current_pad = 3;
	s.columns.scale_mode.previous_scale = deluge::music::DORIAN_SCALE;
	s.columns.scale_mode.scales[0] = deluge::music::LYDIAN_SCALE;
	s.columns.left = KeyboardColumn::ChordMem;
	s.columns.last_left = KeyboardColumn::Chord;
	s.columns.right = KeyboardColumn::ScaleMode;
	s.columns.right_set_at_runtime = true;
	return s;
}

} // namespace

// clang-format off
describe keyboard_state_bridge("the clip's keyboard state, legacy and plain", $ {
	it("reads a new clip's legacy state as the plain defaults, its layout the device's", _ {
		const kb::KeyboardState legacy;
		deluge::project::KeyboardState expected;
		expected.layout = static_cast<PlainLayout>(FlashStorage::defaultKeyboardLayout);
		expect(kb::to_project(legacy) == expected).to_equal(true);
	});

	it("writes a plain state into the legacy one and reads it back the same", _ {
		kb::KeyboardState legacy;
		kb::from_project(varied(), legacy);
		expect(kb::to_project(legacy) == varied()).to_equal(true);
	});

	it("points the legacy columns at the functions the plain state names", _ {
		kb::KeyboardState legacy;
		kb::from_project(varied(), legacy);
		expect(legacy.columnControl.leftCol == legacy.columnControl.getColumnForFunc(legacy.columnControl.leftColFunc)).to_equal(true);
		expect(legacy.columnControl.rightCol == legacy.columnControl.getColumnForFunc(legacy.columnControl.rightColFunc)).to_equal(true);
		expect(static_cast<int>(legacy.columnControl.leftColFunc)).to_equal(static_cast<int>(KeyboardColumn::ChordMem));
	});
});
// clang-format on

DELUGE_SPEC(keyboard_state_bridge_spec, keyboard_state_bridge)
