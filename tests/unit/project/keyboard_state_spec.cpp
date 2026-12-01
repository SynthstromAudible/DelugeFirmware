#include "project/keyboard_state.h"

#include <cppspec.hpp>

#include <type_traits>

using namespace deluge::project;

// clang-format off
describe keyboard_state("a clip's keyboard state as plain model data", ${
	it("is plain data a clip's clone copies whole", _ {
		expect(std::is_trivially_copyable_v<KeyboardState>).to_equal(true);
		KeyboardState original;
		original.columns.chord_mem.notes[2][1] = 64;
		original.columns.left = KeyboardColumn::ChordMem;
		KeyboardState copy = original;
		copy.columns.chord_mem.notes[2][1] = 65;
		expect(static_cast<int>(original.columns.chord_mem.notes[2][1])).to_equal(64);
		expect(copy.columns.left == KeyboardColumn::ChordMem).to_equal(true);
	});

	it("starts as a new clip's keyboard did", _ {
		const KeyboardState s;
		expect(s.isomorphic.scroll_offset).to_equal(50);
		expect(s.isomorphic.row_interval).to_equal(5);
		expect(s.in_key.scroll_offset).to_equal(21);
		expect(s.in_key.row_interval).to_equal(3);
		expect(s.piano.scroll_offset).to_equal(3);
		expect(s.drums.zoom_level).to_equal(8);
		expect(s.chord.note_offset).to_equal(48);
		expect(s.chord_library.note_offset).to_equal(48);
		expect(s.chord_library.row_colour_multiplier).to_equal(5);
		expect(s.columns.velocity.stored).to_equal(64u << 24);
		expect(s.columns.mod.stored).to_equal(0u);
		expect(static_cast<int>(s.columns.chord_mem.active)).to_equal(0xFF);
		expect(s.columns.scale_mode.current_pad).to_equal(-1);
		expect(s.columns.left == KeyboardColumn::Velocity).to_equal(true);
		expect(s.columns.right == KeyboardColumn::Mod).to_equal(true);
	});
});
// clang-format on

CPPSPEC_SPEC(keyboard_state)
