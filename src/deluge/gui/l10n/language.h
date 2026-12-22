#pragma once
// The legacy names of deluge.ui.l10n's locale (src/ui/l10n), until the migration's last wave: `Language` is `Locale`,
// `built_in::english` is `kEnglish`, and `chosenLanguage` reads and selects the locale in use.
#include "gui/l10n/strings.h" // IWYU pragma: keep — its bridge lets deluge::ui code spell these names l10n::X
import std.compat;
import deluge.ui.l10n;

namespace deluge::l10n {

using Language = deluge::ui::l10n::Locale;

/// @brief `l10n::chosenLanguage`: assigning it selects a locale (`ui::l10n::select`), reading it gives the one in use.
///
/// Constant-initialized and stateless, so assigning it from a global's constructor (`OLED()`) is safe whatever the
/// order of static initialization: the selection itself lives behind `ui::l10n::current()`.
///
/// Not copyable: a copy would read whatever is selected when it is read, so `auto saved = chosenLanguage;` would
/// restore nothing; save a `const Language*`. Assigning null selects English.
struct ChosenLanguage {
	constexpr ChosenLanguage() = default;
	ChosenLanguage(const ChosenLanguage&) = delete;
	ChosenLanguage& operator=(const ChosenLanguage&) = delete;

	// NOLINTNEXTLINE(misc-unconventional-assign-operator): selects, as the legacy pointer's assignment did
	const ChosenLanguage& operator=(const Language* language) const {
		deluge::ui::l10n::select(language != nullptr ? *language : deluge::ui::l10n::kEnglish);
		return *this;
	}
	// NOLINTNEXTLINE(google-explicit-constructor): reads as the legacy pointer did
	operator const Language*() const { return &deluge::ui::l10n::current(); }
};

inline constexpr ChosenLanguage chosenLanguage{};

} // namespace deluge::l10n

namespace deluge::l10n::built_in {
inline constexpr const deluge::l10n::Language& english = deluge::ui::l10n::kEnglish;
} // namespace deluge::l10n::built_in
