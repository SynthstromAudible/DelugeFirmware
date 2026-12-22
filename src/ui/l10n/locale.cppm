/// @file
/// @brief `Locale`: what the UI reads its text through, and the one in use. English is built in and is the default.

export module deluge.ui.l10n:locale;

import :catalog;
import :english_table;
import :id;
import std;

export namespace deluge::ui::l10n {

/// @brief A language as the UI reads it. Later phases add its fonts, its plural rule and its line breaking.
struct Locale {
	Catalog catalog; ///< Its texts: views over its tables, cheap to hold by value.
};

/// @brief The built-in English catalog, generated from `catalog/english.json`.
inline constexpr Catalog kEnglishCatalog{detail::kEnglishText, detail::kEnglishOffsets, detail::kEnglishShorts};

/// @brief The built-in English locale: the one in use until another is selected.
inline constexpr Locale kEnglish{kEnglishCatalog};

/// @brief The locale in use: `kEnglish` until `select` names another. Never null.
[[nodiscard]] const Locale& current();

/// @brief Use @p locale from now on. It must outlive its use.
void select(const Locale& locale);

/// @brief Where the locale in use is held, for the legacy `l10n::chosenLanguage` (src/deluge/gui/l10n) to alias
///        until the migration's last wave. Nothing else uses it.
[[nodiscard]] const Locale*& selected_slot();

} // namespace deluge::ui::l10n
