#pragma once

/// @file
/// @brief The popups a clip screen's arms raise, from what the clip screen port says they did: what CLEAR cleared,
///        the CC a gold knob's selection landed on, and a pattern browser refused.

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "ui/scenes/bind/ports/clip_commands.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/error_code.h"

import std.compat;
import deluge.music.core;

namespace deluge::ui::scenes::services {

namespace detail {
inline void clip_popup(l10n::String text) {
	(void)base::notify::notice_popup(static_cast<uint16_t>(std::to_underlying(text)), 0, false);
}
} // namespace detail

/// @brief What a new instrument for a clip is.
enum class NewInstrumentKind : uint8_t { Kit, FmSynth, Synth };

/// @brief A new instrument could not be named: every number is taken.
inline void show_no_unused_instrument_number() {
	detail::clip_popup(l10n::String::STRING_FOR_NO_FURTHER_UNUSED_INSTRUMENT_NUMBERS);
}

/// @brief A new instrument was made for the clip: said on the console.
inline void show_new_instrument(NewInstrumentKind kind) {
	l10n::String text = l10n::String::STRING_FOR_NEW_SYNTH_CREATED;
	if (kind == NewInstrumentKind::Kit) {
		text = l10n::String::STRING_FOR_NEW_KIT_CREATED;
	}
	else if (kind == NewInstrumentKind::FmSynth) {
		text = l10n::String::STRING_FOR_NEW_FM_SYNTH_CREATED;
	}
	base::notify::notice_string(static_cast<uint16_t>(std::to_underlying(text)), base::notify::Notice::Kind::Console);
}

/// @brief The scale could not change: a clip's notes do not fit the new one.
inline void show_cant_change_scale() {
	detail::clip_popup(l10n::String::STRING_FOR_CANT_CHANGE_SCALE);
}

/// @brief @p scale's name, as a scale is chosen.
inline void show_scale_name(music::ScaleChoice scale) {
	// The registry's names are string literals, so the view's data is a terminated string.
	(void)base::notify::notice_popup(music::choice_name(music::built_in_scales(), scale).data(), 0, false);
}

/// @brief What CLEAR cleared: the notes alone, or the clip.
inline void show_clip_cleared(bind::ClearedWhat what) {
	detail::clip_popup(what == bind::ClearedWhat::Notes ? l10n::String::STRING_FOR_NOTES_CLEARED
	                                                    : l10n::String::STRING_FOR_CLIP_CLEARED);
}

/// @brief A gold knob's CC selection turn: the CC's name, "(automated)" under it where the clip automates it, in the
///        popup's 30 characters; or that no unused CC is left.
inline void show_midi_cc(const bind::MidiCcTurn& turn) {
	if (!turn.has_value()) {
		detail::clip_popup(l10n::String::STRING_FOR_NO_FURTHER_UNUSED_MIDI_PARAMS);
		return;
	}
	if (!turn->has_value()) {
		return;
	}
	constexpr size_t kPopupChars = 30;
	std::string text = (*turn)->name;
	if ((*turn)->automated) {
		text += "\n(automated)";
	}
	if (text.size() > kPopupChars) {
		text.resize(kPopupChars);
	}
	(void)base::notify::notice_popup(text, 0, true);
}

/// @brief A pattern browser's opening: the popup for a kit with no drum selected, if it was refused.
inline void show_pattern_refusal(const std::expected<bool, bind::PatternRefusal>& opened) {
	if (!opened.has_value()) {
		detail::clip_popup(l10n::String::STRING_FOR_PATTERN_NODRUM);
	}
}

/// @brief A doubling of a clip's length: "Clip multiplied" on the console, the limit's popup at the longest a clip may
///        be, or the error it ran into; nothing for no clip.
inline void show_double(const bind::DoubleResult& doubled) {
	if (doubled.has_value()) {
		base::notify::notice_text("Clip multiplied", base::notify::Notice::Kind::Console);
		return;
	}
	switch (doubled.error().why) {
	case bind::DoubleRefusal::NothingThere:
		return;
	case bind::DoubleRefusal::MaxLength:
		detail::clip_popup(l10n::String::STRING_FOR_MAXIMUM_LENGTH_REACHED);
		return;
	case bind::DoubleRefusal::Failed:
		base::notify::notice_error_code(doubled.error().error.code);
		return;
	}
}

/// @brief What SHIFT + KIT + SAVE's sweep of empty rows did, said: nothing when it was no kit's.
inline void show_row_sweep(bind::RowSweep sweep) {
	switch (sweep) {
	case bind::RowSweep::NotAKit:
		return;
	case bind::RowSweep::NoNotes:
		detail::clip_popup(l10n::String::STRING_FOR_AT_LEAST_ONE_ROW_NEEDS_TO_HAVE_NOTES);
		return;
	case bind::RowSweep::Deleted:
		detail::clip_popup(l10n::String::STRING_FOR_DELETED_UNUSED_ROWS);
		return;
	}
}

/// @brief The error @p done ran into said; nothing for none.
template <typename T>
void show_error(const std::expected<T, bind::ErrorCode>& done) {
	if (!done.has_value()) {
		base::notify::notice_error_code(done.error().code);
	}
}

/// @brief @p error said; nothing for none.
inline void show_error(const std::optional<bind::ErrorCode>& error) {
	if (error.has_value()) {
		base::notify::notice_error_code(error->code);
	}
}

} // namespace deluge::ui::scenes::services
