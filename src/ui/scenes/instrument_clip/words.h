#pragma once
/// @file
/// @brief The words the instrument clip scene pops up itself, as main words them: a nudge. Pure
///        functions of values; the edits the host makes raise their own words, and the quantize gesture its own
///        (`services/quantize_gesture.h`).

#include <cstdint>
#include <string>

namespace deluge::ui::scenes::instrument_clip {

/// @brief A popup's words and its legacy `PopupType`, as a bare number (`shell/notices.h`).
struct NotePopup {
	std::string text;
	uint8_t popup_type = 1;
	bool operator==(const NotePopup&) const = default;
};

/// @brief The nudge popup: with several notes held, which way they moved; with one, its offset in ticks from where
///        it was ("Note nudge: 12").
/// @param several More than one note is held.
/// @param offset The one note's offset, in ticks, or the direction the notes moved.
[[nodiscard]] NotePopup nudge_popup(bool several, int32_t offset);

} // namespace deluge::ui::scenes::instrument_clip
