/// @file
/// @brief The strings the UI shows: `TextId`, the `Catalog` that holds a language's texts, and the `Locale` the UI
///        reads them through. The ids (`deluge.ui.l10n.id`) and the English table (an implementation unit defining
///        `kEnglish`) are generated from `l10n/catalog/english.json`; no interface unit holds a text, so a text edit
///        rebuilds one object.

export module deluge.ui.l10n;

export import deluge.ui.l10n.id;
export import :catalog;
export import :locale;
