/// @file
/// @brief The strings the UI shows: `TextId`, the `Catalog` that holds a language's texts, and the `Locale` the UI
///        reads them through. The ids and the English catalog are generated from `l10n/catalog/english.json`.

export module deluge.ui.l10n;

export import :id;
export import :catalog;
export import :locale;
// The English tables: reachable for kEnglish, their names not exported (namespace detail).
export import :english_table;
