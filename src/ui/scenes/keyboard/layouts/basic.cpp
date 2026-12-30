#include "ui/scenes/keyboard/layouts/basic.h"
#include "base/notify/notice_queue.h"
#include "ui/scenes/keyboard/layout.h"
#include "ui/scenes/keyboard/notes.h"

import std.compat;

import deluge.music.core;
import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.base.numeric.divide;
import deluge.base.numeric.int_limits;
import deluge.base.text.number_format;

namespace deluge::ui::scenes::keyboard {

namespace {

namespace colors = deluge::ui::gfx::colors;

/// @brief Each octave's notes a held pad plays, as the note's place above the root.
std::array<bool, music::kStepsPerOctave> octave_active(const NotesState& notes, int32_t root) {
	std::array<bool, music::kStepsPerOctave> out{};
	for (uint8_t i = 0; i < notes.count; ++i) {
		out[music::pitch_class(notes.notes[i].note - root)] = true;
	}
	return out;
}

/// @brief The scale's notes in one octave, or none outside scale mode.
music::PitchClassSet octave_scale(bool scale_mode, music::PitchClassSet scale) {
	music::PitchClassSet out;
	if (scale_mode) {
		out = scale;
	}
	return out;
}

/// @brief The row-step popup a SHIFT + horizontal turn shows.
void row_step_popup(int32_t interval) {
	Layout::popup("Row step: " + deluge::base::text::int_text(interval));
}

} // namespace

void Layout::popup(std::string_view text) {
	deluge::base::notify::notice_text(text);
}

// --- isomorphic ---

void IsomorphicLayout::evaluate(std::span<const PressedPad> presses) {
	notes_ = NotesState{};
	for (const PressedPad& p : presses) {
		if (p.active && p.x < kWidth) {
			enable_note(static_cast<uint8_t>(note_at(p.x, p.y)), velocity);
		}
	}
	// Last, so the columns read the notes the pads play.
	evaluate_columns(presses);
}

void IsomorphicLayout::vertical(int32_t offset) {
	if (columns_take_vertical(offset)) {
		return;
	}
	offset_pads(offset * state().isomorphic.row_interval, false);
}

void IsomorphicLayout::horizontal(int32_t offset, bool shift, std::span<const PressedPad>, bool) {
	if (columns_take_horizontal(offset, shift)) {
		return;
	}
	offset_pads(offset, shift);
}

void IsomorphicLayout::offset_pads(int32_t offset, bool shift) {
	project::KeyboardIsomorphicState& s = state().isomorphic;
	if (shift) {
		s.row_interval = std::clamp(s.row_interval + offset, kMinRowInterval, kMaxRowInterval);
		row_step_popup(s.row_interval);
		offset = 0; // the scroll is only put back in range
	}
	// The highest scroll that shows a whole top row at this interval.
	const int32_t highest = highest_clip_note() - ((kHeight - 1) * s.row_interval + kWidth - 1);
	s.scroll_offset = std::clamp(s.scroll_offset, lowest_clip_note(), highest);
	const int32_t next = s.scroll_offset + offset;
	if (next >= lowest_clip_note() && next <= highest) {
		s.scroll_offset = next;
	}
	precalculate();
}

void IsomorphicLayout::precalculate() {
	const project::KeyboardIsomorphicState& s = state().isomorphic;
	for (int32_t i = 0; i < kHeight * s.row_interval + kWidth; ++i) {
		colours_[i] = note_colour(s.scroll_offset + i);
	}
}

void IsomorphicLayout::render(PadImage& image) {
	const std::array<bool, music::kStepsPerOctave> active = octave_active(notes_, root_note());
	const music::PitchClassSet in_scale = octave_scale(scale_mode(), scale_notes());
	for (int32_t y = 0; y < kHeight; ++y) {
		int32_t note = note_at(0, y);
		int32_t colour_index = note - state().isomorphic.scroll_offset;
		int32_t in_octave = music::pitch_class(note - root_note());
		for (int32_t x = 0; x < kWidth; x++) {
			gfx::Color& pad = image[y][x];
			if (active[in_octave] || in_octave == 0) {
				pad = colours_[colour_index];
			}
			// The top of the scroll range reaches one past the highlights.
			else if (highlights_incoming() && note < kHighestKeyboardNote && highlighted(note) != 0) {
				pad = colours_[colour_index].adjust(highlighted(note), 1);
			}
			else if (in_scale.contains(in_octave)) {
				pad = colours_[colour_index].for_tail();
			}
			else {
				pad = colors::black;
			}
			// A sound editor page picking a note range brightens the notes inside it.
			if (in_open_range(note)) {
				for (int32_t c = 0; c < 3; c++) {
					pad[c] = static_cast<uint8_t>(
					    std::min<int32_t>(static_cast<int32_t>(pad[c]) + 35, base::numeric::kMaxOf<uint8_t>));
				}
			}
			++note;
			++colour_index;
			in_octave = music::pitch_class(in_octave + 1);
		}
	}
}

// --- in key ---

int32_t InKeyLayout::note_from_pad_index(int32_t pad_index) const {
	const base::numeric::Quotient q = base::numeric::divide(pad_index, scale_note_count());
	return static_cast<uint16_t>(music::octave_steps(static_cast<uint8_t>(q.quotient)) + root_note()
	                             + scale_notes().at(static_cast<uint8_t>(q.remainder)));
}

int32_t InKeyLayout::pad_index_from_note(int32_t note) const {
	const music::PitchClassSet scale = scale_notes();
	const uint8_t count = scale_note_count();
	const int32_t root = root_note();
	uint8_t place = 0;
	for (uint8_t i = 0; i < count; ++i) {
		if (scale.at(i) == music::pitch_class(note - root)) {
			place = i;
			break;
		}
	}
	const int32_t octave = music::octave_of(note - root);
	return static_cast<uint16_t>(std::max<int32_t>(octave * count + place, 0));
}

void InKeyLayout::evaluate(std::span<const PressedPad> presses) {
	notes_ = NotesState{};
	for (const PressedPad& p : presses) {
		if (p.active && p.x < kWidth) {
			enable_note(static_cast<uint8_t>(note_from_pad_index(static_cast<uint16_t>(pad_index_at(p.x, p.y)))),
			            velocity);
		}
	}
	evaluate_columns(presses);
}

void InKeyLayout::vertical(int32_t offset) {
	if (columns_take_vertical(offset)) {
		return;
	}
	offset_pads(offset * state().in_key.row_interval, false);
}

void InKeyLayout::horizontal(int32_t offset, bool shift, std::span<const PressedPad>, bool) {
	if (columns_take_horizontal(offset, shift)) {
		return;
	}
	offset_pads(offset, shift);
}

void InKeyLayout::offset_pads(int32_t offset, bool shift) {
	project::KeyboardInKeyState& s = state().in_key;
	if (shift) {
		s.row_interval = std::clamp(s.row_interval + offset, kMinRowInterval, kMaxRowInterval);
		row_step_popup(s.row_interval);
		offset = 0;
	}
	const int32_t lowest = pad_index_from_note(lowest_clip_note());
	const int32_t highest = pad_index_from_note(highest_clip_note()) - ((kHeight - 1) * s.row_interval + kWidth - 1);
	s.scroll_offset = std::clamp(s.scroll_offset, lowest, highest);
	const int32_t next = s.scroll_offset + offset;
	if (next >= lowest && next <= highest) {
		s.scroll_offset = next;
	}
	precalculate();
}

void InKeyLayout::precalculate() {
	const project::KeyboardInKeyState& s = state().in_key;
	for (int32_t i = 0; i < kHeight * s.row_interval + kWidth; ++i) {
		colours_[i] = note_colour(note_from_pad_index(static_cast<uint16_t>(s.scroll_offset + i)));
	}
}

void InKeyLayout::render(PadImage& image) {
	const std::array<bool, music::kStepsPerOctave> active = octave_active(notes_, root_note());
	for (int32_t y = 0; y < kHeight; ++y) {
		for (int32_t x = 0; x < kWidth; x++) {
			const auto pad_index = static_cast<uint16_t>(pad_index_at(x, y));
			const int32_t note = note_from_pad_index(pad_index);
			const int32_t in_scale = music::pitch_class(note - root_note());
			const gfx::Color source = colours_[pad_index - state().in_key.scroll_offset];
			gfx::Color& pad = image[y][x];
			if (in_scale == 0 && active[in_scale]) {
				pad = source.adjust(255, 1);
			}
			else if (highlights_incoming() && note < kHighestKeyboardNote && highlighted(note) != 0) {
				pad = source.adjust(highlighted(note), 1);
			}
			else if (in_scale == 0) {
				pad = source.adjust(255, 2);
			}
			else if (active[in_scale]) {
				pad = source.adjust(127, 3);
			}
			else {
				pad = gfx::Color::monochrome(1);
			}
		}
	}
}

// --- piano ---

namespace {
/// @brief Each pad's interval, 1 to 12, by its place in a run of seven; 0 for no key. Even rows white, odd black.
constexpr std::array<std::array<int32_t, 7>, 2> kPianoIntervals{{
    {0, 2, 4, 0, 7, 9, 11},  // black keys
    {1, 3, 5, 6, 8, 10, 12}, // white keys
}};
} // namespace

int32_t PianoLayout::interval_at(int32_t x, int32_t y) const {
	const int32_t place = (x + state().piano.note_offset) % 7;
	return static_cast<uint16_t>(y % 2 == 0 ? kPianoIntervals[1][place] : kPianoIntervals[0][place]);
}

int32_t PianoLayout::note_at(int32_t x, int32_t y) const {
	return static_cast<uint16_t>(
	    music::octave_steps(state().piano.scroll_offset + (y / 2) + ((x + state().piano.note_offset) / 7))
	    + interval_at(x, y) - 1);
}

void PianoLayout::evaluate(std::span<const PressedPad> presses) {
	notes_ = NotesState{};
	for (const PressedPad& p : presses) {
		if (p.active && p.x < kWidth && interval_at(p.x, p.y) != 0) {
			enable_note(static_cast<uint8_t>(note_at(p.x, p.y)), velocity);
		}
	}
	evaluate_columns(presses);
}

void PianoLayout::vertical(int32_t offset) {
	if (columns_take_vertical(offset)) {
		return;
	}
	project::KeyboardPianoState& s = state().piano;
	const int32_t next = s.scroll_offset + offset;
	if (next >= kLowestOctave && next <= kHighestOctave) {
		s.scroll_offset = next;
	}
	precalculate();
}

void PianoLayout::horizontal(int32_t offset, bool shift, std::span<const PressedPad>, bool) {
	if (columns_take_horizontal(offset, shift)) {
		return;
	}
	project::KeyboardPianoState& s = state().piano;
	const int32_t next = s.note_offset + offset;
	if (next >= 0 && next <= kHighestNoteOffset) {
		s.note_offset = next;
	}
}

void PianoLayout::precalculate() {
	for (int32_t i = 0; i <= kOctaves; ++i) {
		colours_[i] = note_colour((state().piano.scroll_offset + i) * kColourStep);
	}
}

void PianoLayout::render(PadImage& image) {
	const std::array<bool, music::kStepsPerOctave> active = octave_active(notes_, root_note());
	const music::PitchClassSet in_scale = octave_scale(scale_mode(), scale_notes());
	for (int32_t y = 0; y < kHeight; ++y) {
		for (int32_t x = 0; x < kWidth; x++) {
			gfx::Color& pad = image[y][x];
			if (interval_at(x, y) == 0) {
				pad = colors::black;
				continue;
			}
			const int32_t note = note_at(x, y);
			const int32_t in_octave = music::pitch_class(note - root_note());
			const gfx::Color source = colours_[y / 2];
			if (in_octave == 0 && active[in_octave]) {
				pad = source.adjust(255, 1);
			}
			// The top octaves go past the end of the highlights.
			else if (highlights_incoming() && note < kHighestKeyboardNote && highlighted(note) != 0) {
				pad = source.adjust(highlighted(note), 1);
			}
			else if (in_octave == 0) {
				pad = source.adjust(255, 2);
			}
			else if (active[in_octave]) {
				pad = source.adjust(127, 1);
			}
			else if (in_scale.contains(in_octave) || !scale_mode()) {
				pad = source.adjust(186, 3);
			}
			else {
				pad = source.adjust(64, 3);
			}
		}
	}
}

// --- norns ---

void NornsLayout::evaluate(std::span<const PressedPad> presses) {
	notes_ = NotesState{};
	for (const PressedPad& p : presses) {
		if (p.active) {
			notes_.enable(static_cast<uint8_t>(p.x + p.y * kWidth), default_velocity());
		}
	}
}

void NornsLayout::render(PadImage& image) {
	for (int32_t y = 0; y < kHeight; ++y) {
		for (int32_t x = 0; x < kWidth; x++) {
			const uint8_t lit = norns(x + y * kWidth);
			image[y][x] = lit != 0 ? colors::white_full.adjust(lit, 1) : colors::black;
		}
	}
}

} // namespace deluge::ui::scenes::keyboard
