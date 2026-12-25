// The legacy `l10n::chosenLanguage` (src/deluge/gui/l10n/language.h) over deluge.ui.l10n's selected locale: assigning
// it selects, reading it gives the one in use, and it cannot be copied into a "saved" value that would restore nothing.
// l10n-respell: skip-file — tests the legacy gui/l10n layer, which wave 4 deletes

#include "gui/l10n/language.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

import std;
import deluge.ui.l10n;

namespace {
namespace ui_l10n = deluge::ui::l10n;
using deluge::l10n::ChosenLanguage;
using deluge::l10n::chosenLanguage;
using deluge::l10n::Language;

// A copy would read whatever is selected when it is read, so `auto saved = chosenLanguage;` would restore nothing.
static_assert(!std::is_copy_constructible_v<ChosenLanguage>);

// A catalog whose every text is empty: each id's own NUL.
constexpr std::array<char, ui_l10n::kTextCount> kBlankText{};
constexpr auto kBlankOffsets = [] {
	std::array<std::uint16_t, ui_l10n::kTextCount + 1> offsets{};
	std::ranges::iota(offsets, std::uint16_t{0});
	return offsets;
}();
} // namespace

// clang-format off
describe legacy_language("l10n::chosenLanguage", $ {
	after_each([] { ui_l10n::select(ui_l10n::kEnglish); });

	it("reads the locale in use", _ {
		const Language* chosen = chosenLanguage;
		expect(static_cast<const void*>(chosen)).to_equal(static_cast<const void*>(&ui_l10n::kEnglish));
	});

	it("selects English when assigned null, rather than keeping a null locale", _ {
		static constexpr ui_l10n::Catalog kBlank{kBlankText, kBlankOffsets, {}};
		static constexpr Language kOther{kBlank};
		chosenLanguage = &kOther;
		chosenLanguage = nullptr;
		expect(static_cast<const void*>(&ui_l10n::current())).to_equal(static_cast<const void*>(&ui_l10n::kEnglish));
	});
});
// clang-format on

DELUGE_SPEC(legacy_language_spec, legacy_language)
