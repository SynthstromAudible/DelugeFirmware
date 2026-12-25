#pragma once
import std.compat;

namespace deluge::ui::scenes {

/// @brief The scenes layer's l10n bridge: resolve a string id to display text.
///
/// `l10n::getView(static_cast<l10n::String>(string_id))`. Matches `ui::shell::TextLookup`, so this
/// is what `deluge_profile()` (`ui/scenes/profile.h`) fills the shell's `BoardProfile::text` hook with.
/// @param string_id The `l10n::String` id, as a menu node carries it, or the id of a `base::notify::Message`
///                  (`base::notify::id_of`), which resolves to its string. Ids are never saved: they may change from
///                  one build to the next.
/// @return The resolved text.
std::string_view text_lookup(uint16_t string_id);

/// @brief The scenes layer's error-code bridge: resolve an `Error` value to display text.
///
/// `services::error_message` (`services/error_messages.h`), the map the legacy display shows its errors through too.
/// Matches `ui::shell::ErrorLookup`, so this is what `deluge_profile()` fills the shell's `BoardProfile::error_text`
/// hook with.
/// @param error_code The `Error` value, as an `int16_t` (`ui::shell::ErrorLookup`'s signature).
/// @return The resolved text.
std::string_view error_lookup(int16_t error_code);

} // namespace deluge::ui::scenes
