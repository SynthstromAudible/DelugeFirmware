#pragma once

/// @file
/// @brief The firmware's audition pads: the host's voices and the decisions over them, for the scenes' ports and the
///        legacy views' audition members.

#include "project/clip_address.h"

#include "project/note_params.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/services/auditions.h"
import std.compat;

namespace deluge::gui::shell_host {

/// @brief The sound, the recording and the screen around an audition pad (`shell_host/audition_voices.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::AuditionVoices& audition_voices();
/// @brief The firmware's audition decisions: the shell's note-edit session and `audition_voices()`.
[[nodiscard]] deluge::ui::scenes::services::Auditions auditions();
/// @brief The current instrument clip, as the legacy views' audition members name it to `auditions()`.
[[nodiscard]] project::ClipAddress current_audition_clip();

/// @name The current clip's pad rows named to the note-edit session: by the row's id, or on a melodic clip with no
///       row there, by the pitch the pad row shows
/// @{
/// @return What pad row @p y shows: its row, or a melodic clip's pitch with no row (a kit's pad row with none names
///         no row's id).
[[nodiscard]] project::RowAddress shown_row_address(uint8_t y);
/// @brief The pad row @p row shows on the current clip, which may be off screen: the selected row's own; a kit row's
///        place less the clip's scroll; a melodic row or pitch through the clip's pitch-to-row mapping.
/// @return The pad row; none for a row the current clip does not hold.
[[nodiscard]] std::optional<int32_t> row_display_y(const project::RowAddress& row);
/// @brief Pad row @p y selected, without an audition.
void select_shown_row(uint8_t y);
/// @brief The Play Direction a menu shows read again for the row now selected, as an audition on another row
///        leaves it: the note-row editor's, or a sound menu's on the auditioned row's direction.
void refresh_row_direction_menu();
/// @brief The selection named again from what its pad row shows now: a pitch's row once it is made.
void reselect_shown_row();
/// @brief Pad row @p y's audition held on the row it shows, its drum held in the model.
void hold_shown_row(uint8_t y);
/// @brief Pad row @p y's held audition taken up again on the row it shows now, after its drum or pitch changed, and
///        sounded.
void resume_shown_row(uint8_t y);
/// @return What pad row @p y's audition names, if the current UI is a clip screen: a melodic clip's pitch (none on a
///         chord keyboard, which names its chord), or a kit's selected drum (none with none selected).
[[nodiscard]] deluge::ui::scenes::bind::ShownNote shown_note(uint8_t y);
/// @}

} // namespace deluge::gui::shell_host
