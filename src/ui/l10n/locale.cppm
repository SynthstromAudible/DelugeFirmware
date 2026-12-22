/// @file
/// @brief `Locale`: what the UI reads its text through, and the one in use. English is built in and is the default.

export module deluge.ui.l10n:locale;

import :catalog;
import std;

export namespace deluge::ui::l10n {

/// @brief A language as the UI reads it. Later phases add its fonts, its plural rule and its line breaking.
struct Locale {
	Catalog catalog; ///< Its texts: views over its tables, cheap to hold by value.
};

/// @brief The built-in English locale: the one in use until another is selected. Constant-initialized by the
///        generated implementation unit, over its tables generated from `catalog/english.json`.
extern const Locale kEnglish;

/// @brief The locale in use: `kEnglish` until `select` names another. Never null.
[[nodiscard]] const Locale& current();

/// @brief Use @p locale from now on. It must outlive its use.
void select(const Locale& locale);
/// @brief Refused: `select` keeps the locale's address, which a temporary's would leave dangling.
void select(const Locale&&) = delete;

} // namespace deluge::ui::l10n
