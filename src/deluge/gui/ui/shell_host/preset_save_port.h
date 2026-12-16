#pragma once

/// @file
/// @brief The host's `PresetSave`: the preset and kit-row saves, through `documentSaver`. See
///        `ui/scenes/bind/ports/preset_save.h`.

#include <cstdint>

namespace deluge::storage::save {
struct DocumentJob;
} // namespace deluge::storage::save

namespace deluge::ui::scenes::bind {
class PresetSave;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's PresetSave: the preset and kit-row saves, through `documentSaver`.
[[nodiscard]] deluge::ui::scenes::bind::PresetSave& preset_save();

/// @brief Bind the preset saver to what the save browser about to open saves: the instrument, or a kit row's sound.
void bind_preset_save(const deluge::storage::save::DocumentJob& job);

} // namespace deluge::gui::shell_host
