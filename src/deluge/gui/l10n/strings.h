#pragma once
// The legacy spelling of deluge.ui.l10n's string ids (src/ui/l10n), until the migration's last wave: `String` is
// `TextId`, whose STRING_FOR_* enumerators are aliases of its CamelCase ones. The strings themselves are listed in
// src/ui/l10n/catalog/english.json.
import std.compat;
import deluge.ui.l10n.id;

namespace deluge::l10n {
using String = deluge::ui::l10n::TextId;

/// @brief How many strings there are: one past the last id.
constexpr size_t kNumStrings = deluge::ui::l10n::kTextCount;
} // namespace deluge::l10n

// Code in deluge::ui spells the legacy names `l10n::X`, which now finds deluge::ui::l10n first: qualified lookup there
// falls through to the legacy names by this directive, until the migration respells them.
namespace deluge::ui::l10n {
using namespace deluge::l10n; // NOLINT(google-build-using-namespace): the migration's bridge, see above
} // namespace deluge::ui::l10n
