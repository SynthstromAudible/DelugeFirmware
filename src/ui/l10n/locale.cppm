/// @file
/// @brief `Locale`: what the UI reads its text through, and the one in use. English is built in and is the default.

export module deluge.ui.l10n:locale;

import :catalog;
import deluge.ui.l10n.id;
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

/// @brief @p id's text in the locale in use (`Catalog::text`).
[[nodiscard]] inline std::string_view text(TextId id) {
	return current().catalog.text(id);
}
/// @brief @p id's text in the locale in use as a C string, for a reader that wants one (`Catalog::c_str`).
[[nodiscard]] inline const char* c_str(TextId id) {
	return current().catalog.c_str(id);
}
/// @brief @p id's short label in the locale in use, if it has one (`Catalog::short_text`).
[[nodiscard]] inline std::optional<std::string_view> short_text(TextId id) {
	return current().catalog.short_text(id);
}
/// @brief @p id's short label in the locale in use, or else its text (`Catalog::label`).
[[nodiscard]] inline std::string_view label(TextId id) {
	return current().catalog.label(id);
}

} // namespace deluge::ui::l10n
