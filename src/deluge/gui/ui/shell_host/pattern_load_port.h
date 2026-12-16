#pragma once

/// @file
/// @brief The host's `bind::PatternLoad`: the pattern load browser's reads, through `PatternLoader`, into the current
///        clip as the clip view shows it.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class PatternLoad;
enum class PasteMode : uint8_t;
enum class PatternRow : uint8_t;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's PatternLoad: the pattern load browser's reads, through `patternLoader`.
[[nodiscard]] deluge::ui::scenes::bind::PatternLoad& pattern_load();

/// @brief Bind the pattern loader to the visit about to open: the clip's row and the paste mode.
void bind_pattern_load(deluge::ui::scenes::bind::PatternRow row, deluge::ui::scenes::bind::PasteMode mode);

} // namespace deluge::gui::shell_host
