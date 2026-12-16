#pragma once

/// @file
/// @brief The host's ClipFacts, built in `shell_host/clip_facts.cpp`.

#include <cstdint>

class AudioClip;

namespace deluge::project {
struct ClipAddress;
} // namespace deluge::project

namespace deluge::ui::scenes::bind {
class ClipFacts;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's ClipFacts.
[[nodiscard]] const deluge::ui::scenes::bind::ClipFacts& clip_facts();

/// @brief The audio clip @p clip addresses in the current song, or null: shared by the clip port and the waveforms.
[[nodiscard]] ::AudioClip* audio_clip_at(project::ClipAddress clip);

} // namespace deluge::gui::shell_host
