/// @file
/// @brief The chord column and the two chord memory columns (the clip's and the song's).

#include "project/keyboard_state.h"
#include "ui/scenes/bind/ports/keyboard_columns.h"
#include "ui/scenes/keyboard/columns/columns.h"

#include "base/notify/notice_queue.h"
#include "ui/scenes/keyboard/layout.h"
#include "ui/scenes/keyboard/notes.h"

import std.compat;
import deluge.ui.l10n.id;

import deluge.ui.gfx.color;

namespace deluge::ui::scenes::keyboard {

namespace {

/// @brief A chord the chord column offers: what it adds above the played note, and its name.
struct ColumnChord {
	std::array<uint8_t, project::kChordColumnNotes> offsets;
	l10n::TextId name;
};

/// @brief Row y plays chord y + 1; chord 0 is none.
constexpr std::array<ColumnChord, 9> kColumnChords{{
    {.offsets = {0, 0, 0, 0}, .name = l10n::TextId::None},
    {.offsets = {0, 7, 0, 0}, .name = l10n::TextId::Fifth},
    {.offsets = {0, 2, 7, 0}, .name = l10n::TextId::Sus2},
    {.offsets = {0, 3, 7, 0}, .name = l10n::TextId::Minor},
    {.offsets = {0, 4, 7, 0}, .name = l10n::TextId::Major},
    {.offsets = {0, 5, 7, 0}, .name = l10n::TextId::Sus4},
    {.offsets = {0, 3, 7, 10}, .name = l10n::TextId::Minor7},
    {.offsets = {0, 4, 7, 10}, .name = l10n::TextId::Dominant7},
    {.offsets = {0, 4, 7, 11}, .name = l10n::TextId::Major7},
}};

void set_active(project::ChordColumnState& s, uint8_t chord) {
	s.active_chord = chord;
	s.semitone_offsets = kColumnChords[chord].offsets;
}

void popup_chord(uint8_t chord) {
	deluge::base::notify::notice_string(std::to_underlying(kColumnChords[chord].name));
}

/// @brief A chord memory slot's notes as the press plays them, and the release that stores the held notes.
template <typename Slot>
void memory_pad(const PressedPad& pad, ColumnContext& c, uint8_t& active, Slot slot) {
	NotesState& notes = c.layout.notes();
	const auto y = static_cast<size_t>(pad.y);
	auto [count, stored] = slot.read(y);
	if (pad.active) {
		active = static_cast<uint8_t>(pad.y);
		for (size_t i = 0; i < count && i < stored.size(); ++i) {
			notes.enable(stored[i], c.layout.velocity);
		}
		return;
	}
	active = 0xFF;
	if ((count == 0 || c.shift) && notes.count != 0) {
		const size_t held = std::min<size_t>(notes.count, stored.size());
		for (size_t i = 0; i < held; ++i) {
			stored[i] = notes.notes[i].note;
		}
		slot.write(y, static_cast<uint8_t>(notes.count), stored);
	}
	else if (c.shift) {
		slot.write(y, 0, stored);
	}
}

} // namespace

void ChordColumn::render(PadImage& image, int32_t x, ColumnContext& c) {
	for (int32_t y = 0; y < kHeight; ++y) {
		const bool selected = y + 1 == c.state.chord.active_chord;
		const uint8_t other = selected ? 0xf0 : 0;
		image[y][x] = gfx::Color{.r = other, .g = selected ? uint8_t{0xff} : uint8_t{0x7f}, .b = other};
	}
}

void ChordColumn::leave(ColumnContext& c) {
	set_active(c.state.chord, c.state.chord.default_chord);
}

void ChordColumn::pad(const PressedPad& pad, ColumnContext& c) {
	project::ChordColumnState& s = c.state.chord;
	const auto chord = static_cast<uint8_t>(pad.y + 1);
	if (pad.active) {
		set_active(s, chord);
		popup_chord(s.active_chord);
	}
	else if (!pad.held) {
		s.default_chord = s.default_chord != chord ? chord : 0; // a tap latches the chord, or unlatches it
		set_active(s, s.default_chord);
		popup_chord(s.active_chord);
	}
	else {
		set_active(s, s.default_chord);
	}
}

void ChordMemColumn::render(PadImage& image, int32_t x, ColumnContext& c) {
	const project::ChordMemColumnState& s = c.state.chord_mem;
	for (int32_t y = 0; y < kHeight; ++y) {
		const bool selected = y == s.active;
		const bool filled = s.note_count[y] > 0;
		const uint8_t other = selected ? 0xf0 : 0;
		uint8_t red = 0;
		uint8_t blue = 0;
		if (selected) {
			red = 0xff;
			blue = 0xff;
		}
		else if (filled) {
			red = 0x3f;
			blue = 0x7f;
		}
		image[y][x] = gfx::Color{.r = red, .g = other, .b = blue};
	}
}

void ChordMemColumn::pad(const PressedPad& pad, ColumnContext& c) {
	project::ChordMemColumnState& s = c.state.chord_mem;
	struct {
		project::ChordMemColumnState& s;
		[[nodiscard]] std::pair<uint8_t, std::array<uint8_t, project::kChordMemNotes>> read(size_t y) const {
			return {s.note_count[y], s.notes[y]};
		}
		void write(size_t y, uint8_t count, const std::array<uint8_t, project::kChordMemNotes>& notes) {
			s.note_count[y] = count;
			s.notes[y] = notes;
		}
	} slot{s};
	memory_pad(pad, c, s.active, slot);
}

void SongChordMemColumn::render(PadImage& image, int32_t x, ColumnContext& c) {
	for (int32_t y = 0; y < kHeight; ++y) {
		const bool selected = y == c.state.song_chord_mem.active;
		const bool filled = c.port != nullptr && c.port->song_chord(static_cast<size_t>(y)).count > 0;
		const uint8_t other = selected ? 0xf0 : 0;
		const uint8_t base = selected ? 0xff : (filled ? 0x7f : 0);
		image[y][x] = gfx::Color{.r = other, .g = base, .b = base};
	}
}

void SongChordMemColumn::pad(const PressedPad& pad, ColumnContext& c) {
	if (c.port == nullptr) {
		return;
	}
	struct {
		bind::KeyboardColumns& port;
		[[nodiscard]] std::pair<uint8_t, std::array<uint8_t, bind::kSongChordNotes>> read(size_t y) const {
			const bind::SongChord chord = port.song_chord(y);
			return {chord.count, chord.notes};
		}
		void write(size_t y, uint8_t count, const std::array<uint8_t, bind::kSongChordNotes>& notes) {
			port.set_song_chord(y, bind::SongChord{.notes = notes, .count = count});
		}
	} slot{*c.port};
	memory_pad(pad, c, c.state.song_chord_mem.active, slot);
}

} // namespace deluge::ui::scenes::keyboard
