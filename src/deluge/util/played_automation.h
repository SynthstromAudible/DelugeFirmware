#pragma once

/// @file
/// @brief Played automation's notice to the knobs, raised by whatever writes a param as the song plays. Header in
///        `util/` on `sound_menu_open.h`'s terms; the body is the host's, `gui/ui/shell_host/played_automation.cpp`.

#include "project/owner_key.h"

namespace deluge::gui::ui {

/// @brief A param of @p owner changed as the song played: when the knobs or the open sound menu edit @p owner, post the
///        notice and wake the knobs, whose next tick shows the change and sends MIDI follow's feedback for it. Safe on
///        the audio tier.
/// @param owner             The changed param's owner, with the clip whose override it is.
/// @param update_mod_levels Whether the change can move the knobs' levels.
void notify_param_automation(const project::OwnerKey& owner, bool update_mod_levels = true);

} // namespace deluge::gui::ui
