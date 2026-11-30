#include "gui/ui/keyboard/keyboard_state_bridge.h"

#include <algorithm>

namespace deluge::gui::ui::keyboard {

namespace {

using project::KeyboardColumn;
namespace lc = layout;

static_assert(static_cast<uint8_t>(project::KeyboardLayout::Isomorphic) == KeyboardLayoutTypeIsomorphic);
static_assert(static_cast<uint8_t>(project::KeyboardLayout::InKey) == KeyboardLayoutTypeInKey);
static_assert(static_cast<uint8_t>(project::KeyboardLayout::Piano) == KeyboardLayoutTypePiano);
static_assert(static_cast<uint8_t>(project::KeyboardLayout::Chord) == KeyboardLayoutTypeChord);
static_assert(static_cast<uint8_t>(project::KeyboardLayout::ChordLibrary) == KeyboardLayoutTypeChordLibrary);
static_assert(static_cast<uint8_t>(project::KeyboardLayout::Drums) == KeyboardLayoutTypeDrums);
static_assert(static_cast<uint8_t>(project::KeyboardLayout::Norns) == KeyboardLayoutTypeNorns);
static_assert(static_cast<int8_t>(KeyboardColumn::Velocity) == lc::VELOCITY);
static_assert(static_cast<int8_t>(KeyboardColumn::Mod) == lc::MOD);
static_assert(static_cast<int8_t>(KeyboardColumn::Chord) == lc::CHORD);
static_assert(static_cast<int8_t>(KeyboardColumn::SongChordMem) == lc::SONG_CHORD_MEM);
static_assert(static_cast<int8_t>(KeyboardColumn::ChordMem) == lc::CHORD_MEM);
static_assert(static_cast<int8_t>(KeyboardColumn::ScaleMode) == lc::SCALE_MODE);
static_assert(static_cast<int8_t>(KeyboardColumn::Dx) == lc::DX);
static_assert(static_cast<int8_t>(KeyboardColumn::Session) == lc::SESSION);
static_assert(project::kKeyboardColumnValueShift == controls::kVelModShift);
static_assert(project::kChordMemNotes == controls::kMaxNotesChordMem);
static_assert(project::kChordColumnNotes == MAX_CHORD_NOTES);
static_assert(project::kChordLibraryChords == static_cast<size_t>(kUniqueChords));

} // namespace

project::KeyboardState KeyboardStateBridge::read(const KeyboardState& s) {
	project::KeyboardState p;
	p.layout = static_cast<project::KeyboardLayout>(s.currentLayout);
	p.isomorphic = {.scroll_offset = s.isomorphic.scrollOffset, .row_interval = s.isomorphic.rowInterval};
	p.drums = {.scroll_offset = s.drums.scroll_offset, .zoom_level = s.drums.zoom_level};
	p.in_key = {.scroll_offset = s.inKey.scrollOffset, .row_interval = s.inKey.rowInterval};
	p.piano = {.scroll_offset = s.piano.scrollOffset, .note_offset = s.piano.noteOffset};
	p.chord = {.note_offset = s.chord.noteOffset,
	           .mod_offset = s.chord.modOffset,
	           .scale_offset = s.chord.scaleOffset,
	           .auto_voice_leading = s.chord.autoVoiceLeading};
	p.chord_library.row_interval = s.chordLibrary.rowInterval;
	p.chord_library.scroll_offset = s.chordLibrary.scrollOffset;
	p.chord_library.note_offset = s.chordLibrary.noteOffset;
	p.chord_library.row_colour_multiplier = s.chordLibrary.rowColorMultiplier;
	std::ranges::copy(s.chordLibrary.chordList.voicingOffset, p.chord_library.voicing_offset.begin());
	p.chord_library.chord_row_offset = s.chordLibrary.chordList.chordRowOffset;

	const lc::ColumnControlState& c = s.columnControl;
	p.columns.velocity = {.stored = c.velocityColumn.storedVelocity,
	                      .display = c.velocityColumn.vDisplay,
	                      .min = c.velocityColumn.velocityMin,
	                      .max = c.velocityColumn.velocityMax};
	p.columns.mod = {.stored = c.modColumn.storedMod,
	                 .display = c.modColumn.modDisplay,
	                 .min = c.modColumn.modMin,
	                 .max = c.modColumn.modMax};
	std::ranges::copy(c.chordColumn.chordSemitoneOffsets, p.columns.chord.semitone_offsets.begin());
	p.columns.chord.active_chord = static_cast<uint8_t>(c.chordColumn.activeChord);
	p.columns.chord.default_chord = static_cast<uint8_t>(c.chordColumn.defaultChord);
	std::ranges::copy(c.chordMemColumn.chordMemNoteCount, p.columns.chord_mem.note_count.begin());
	for (size_t slot = 0; slot < project::kChordMemSlots; ++slot) {
		std::ranges::copy(c.chordMemColumn.chordMem[slot], p.columns.chord_mem.notes[slot].begin());
	}
	p.columns.chord_mem.active = c.chordMemColumn.activeChordMem;
	p.columns.song_chord_mem.active = c.songChordMemColumn.activeChordMem;
	p.columns.scale_mode.current_pad = c.scaleModeColumn.currentScalePad;
	p.columns.scale_mode.previous_scale = c.scaleModeColumn.previousScale;
	std::ranges::copy(c.scaleModeColumn.scaleModes, p.columns.scale_mode.scales.begin());
	p.columns.left = static_cast<KeyboardColumn>(c.leftColFunc);
	p.columns.last_left = static_cast<KeyboardColumn>(c.lastLeftFunc);
	p.columns.right = static_cast<KeyboardColumn>(c.rightColFunc);
	p.columns.right_set_at_runtime = c.rightColSetAtRuntime;
	return p;
}

void KeyboardStateBridge::write(const project::KeyboardState& p, KeyboardState& s) {
	s.currentLayout = static_cast<KeyboardLayoutType>(p.layout);
	s.isomorphic.scrollOffset = p.isomorphic.scroll_offset;
	s.isomorphic.rowInterval = p.isomorphic.row_interval;
	s.drums.scroll_offset = p.drums.scroll_offset;
	s.drums.zoom_level = p.drums.zoom_level;
	s.inKey.scrollOffset = p.in_key.scroll_offset;
	s.inKey.rowInterval = p.in_key.row_interval;
	s.piano.scrollOffset = p.piano.scroll_offset;
	s.piano.noteOffset = p.piano.note_offset;
	s.chord.noteOffset = p.chord.note_offset;
	s.chord.modOffset = p.chord.mod_offset;
	s.chord.scaleOffset = p.chord.scale_offset;
	s.chord.autoVoiceLeading = p.chord.auto_voice_leading;
	s.chordLibrary.rowInterval = p.chord_library.row_interval;
	s.chordLibrary.scrollOffset = p.chord_library.scroll_offset;
	s.chordLibrary.noteOffset = p.chord_library.note_offset;
	s.chordLibrary.rowColorMultiplier = p.chord_library.row_colour_multiplier;
	std::ranges::copy(p.chord_library.voicing_offset, s.chordLibrary.chordList.voicingOffset);
	s.chordLibrary.chordList.chordRowOffset = p.chord_library.chord_row_offset;

	lc::ColumnControlState& c = s.columnControl;
	c.velocityColumn.storedVelocity = p.columns.velocity.stored;
	c.velocityColumn.vDisplay = p.columns.velocity.display;
	c.velocityColumn.velocityMin = p.columns.velocity.min;
	c.velocityColumn.velocityMax = p.columns.velocity.max;
	c.velocityColumn.velocityStep = (p.columns.velocity.max - p.columns.velocity.min) / 7;
	c.modColumn.storedMod = p.columns.mod.stored;
	c.modColumn.modDisplay = p.columns.mod.display;
	c.modColumn.modMin = p.columns.mod.min;
	c.modColumn.modMax = p.columns.mod.max;
	c.modColumn.modStep = (p.columns.mod.max - p.columns.mod.min) / 7;
	std::ranges::copy(p.columns.chord.semitone_offsets, c.chordColumn.chordSemitoneOffsets);
	c.chordColumn.activeChord = static_cast<controls::ChordModeChord>(p.columns.chord.active_chord);
	c.chordColumn.defaultChord = static_cast<controls::ChordModeChord>(p.columns.chord.default_chord);
	std::ranges::copy(p.columns.chord_mem.note_count, c.chordMemColumn.chordMemNoteCount);
	for (size_t slot = 0; slot < project::kChordMemSlots; ++slot) {
		std::ranges::copy(p.columns.chord_mem.notes[slot], c.chordMemColumn.chordMem[slot]);
	}
	c.chordMemColumn.activeChordMem = p.columns.chord_mem.active;
	c.songChordMemColumn.activeChordMem = p.columns.song_chord_mem.active;
	c.scaleModeColumn.currentScalePad = p.columns.scale_mode.current_pad;
	c.scaleModeColumn.previousScale = p.columns.scale_mode.previous_scale;
	std::ranges::copy(p.columns.scale_mode.scales, c.scaleModeColumn.scaleModes);
	c.leftColFunc = static_cast<lc::ColumnControlFunction>(p.columns.left);
	c.lastLeftFunc = static_cast<lc::ColumnControlFunction>(p.columns.last_left);
	c.rightColFunc = static_cast<lc::ColumnControlFunction>(p.columns.right);
	c.rightColSetAtRuntime = p.columns.right_set_at_runtime;
	c.leftCol = c.getColumnForFunc(c.leftColFunc);
	c.rightCol = c.getColumnForFunc(c.rightColFunc);
}

project::KeyboardState to_project(const KeyboardState& state) {
	return KeyboardStateBridge::read(state);
}

void from_project(const project::KeyboardState& plain, KeyboardState& state) {
	KeyboardStateBridge::write(plain, state);
}

} // namespace deluge::gui::ui::keyboard
