#pragma once

/// @file
/// @brief The popup an audition raises: the auditioned row's note, with its octave, or its kit's drum's name, owned by
///        the note readout so a release takes it down.

#include "base/notify/notice_queue.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/note_readout.h"
#include "ui/widgets/oled/detail/int_to_string.h"

import std.compat;
import deluge.music.western;
import deluge.ui.gfx.oled.metrics;

namespace deluge::ui::scenes::services {

/// @return @p note's name and octave as the audition popup spells it: the letter, '#' or the flat glyph on a black
///         key as the song spells, then the octave ("C3", "C#3", "Db3"; middle C is C3).
[[nodiscard]] inline std::string note_code_text(const bind::NoteShown& note) {
	const music::western::NoteName name = music::western::note_name(note.note_code, note.sharps);
	std::string text{name.letter};
	if (name.accidental != music::western::Accidental::None) {
		text += name.accidental == music::western::Accidental::Sharp ? '#' : gfx::oled::kFlatGlyph;
	}
	std::array<char, 12> octave{};
	text += widgets::oled::detail::int_to_string(name.octave, 1, octave);
	return text;
}

/// @brief @p note named in a popup that @p readout owns.
inline void show_note_code(NoteReadout& readout, const bind::NoteShown& note) {
	readout.own(base::notify::notice_popup(note_code_text(note), 0, false));
}

/// @brief @p drum named in a popup that stays until replaced, owned by @p session's readout; a MIDI or gate drum
///        flashes its LED (`DrumAlert`).
inline void show_drum(NoteEditSession& session, const bind::DrumShown& drum) {
	session.readout().own(base::notify::notice_popup(drum.name, 0, true));
	session.drum_alert().show(drum.type);
}

/// @brief What an audition names (@p shown): its note, or its drum (`show_drum`); nothing for nothing to name.
inline void show_shown(NoteEditSession& session, const bind::ShownNote& shown) {
	if (!shown.has_value()) {
		return;
	}
	if (const auto* note = std::get_if<bind::NoteShown>(&*shown)) {
		show_note_code(session.readout(), *note);
		return;
	}
	show_drum(session, std::get<bind::DrumShown>(*shown));
}

} // namespace deluge::ui::scenes::services
