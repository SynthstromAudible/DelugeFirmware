#pragma once

/// @file
/// @brief A patch source's names as the UI shows them: `sourceToStringShort` and `getSourceDisplayName`
///        (`util/functions.cpp`), which `src/ui/scenes` may not include.

import deluge.ui.l10n.id;
import deluge.instruments.classic.patch;

namespace deluge::ui::scenes::services {

/// @brief @p source's four-character name, as the mod matrix's columns and a cable's popup show it.
/// @return Its short name, a string literal, or `"----"` for anything without one.
[[nodiscard]] const char* source_short_name(deluge::instruments::classic::patch::PatchSource source);

/// @brief The string @p source's full name is, as a lone cable's name shows it.
/// @return Its string id, or the unknown source's.
[[nodiscard]] deluge::ui::l10n::TextId source_display_string(deluge::instruments::classic::patch::PatchSource source);

} // namespace deluge::ui::scenes::services
