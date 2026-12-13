#pragma once

/// @file
/// @brief The firmware's audition pads: the host's voices and the decisions over them, for the scenes' ports and the
///        legacy views' audition members.

#include "project/clip_address.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/services/auditions.h"

namespace deluge::gui::shell_host {

/// @brief The sound, the recording and the screen around an audition pad (`shell_host/audition_voices.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::AuditionVoices& audition_voices();
/// @brief The firmware's audition decisions: the shell's note-edit session and `audition_voices()`.
[[nodiscard]] deluge::ui::scenes::services::Auditions auditions();
/// @brief The current instrument clip, as the legacy views' audition members name it to `auditions()`.
[[nodiscard]] project::ClipAddress current_audition_clip();

} // namespace deluge::gui::shell_host
