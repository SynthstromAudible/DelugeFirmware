#pragma once
/// @file
/// @brief The words the instrument clip scene pops up itself, as main words them: a nudge, a drum's name. Pure
///        functions of values; the edits the host makes raise their own words, and the quantize gesture its own
///        (`services/quantize_gesture.h`).

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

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

/// @brief The drum name popup: the drum's name, or NONE for a row with no drum.
[[nodiscard]] NotePopup drum_name_popup(std::optional<std::string_view> name);

} // namespace deluge::ui::scenes::instrument_clip
