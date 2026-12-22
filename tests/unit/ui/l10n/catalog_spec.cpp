// deluge.ui.l10n: the generated English catalog read by TextId, its short labels, and the locale the UI reads through.
#include <cppspec.hpp>

#include "support/spec_main.h"

import std;
import deluge.ui.l10n;

namespace l10n = deluge::ui::l10n;
using l10n::TextId;

namespace {
constexpr auto kLastId = static_cast<TextId>(l10n::kTextCount - 1);

const l10n::Catalog& english() {
	return l10n::kEnglish.catalog;
}

// A second catalog of two strings, to select: "" and "Zwei".
constexpr std::array<char, 6> kOtherText{'\0', 'Z', 'w', 'e', 'i', '\0'};
constexpr std::array<uint16_t, 3> kOtherOffsets{0, 1, 6};
constexpr l10n::Catalog kOtherCatalog{kOtherText, kOtherOffsets, {}};
constexpr l10n::Locale kOther{kOtherCatalog};
} // namespace

// clang-format off
describe l10n_catalog("deluge.ui.l10n", $ {
	it("gives the empty string for Empty", _ {
		expect(english().text(TextId::Empty)).to_equal(std::string_view{});
	});

	it("gives a string's English text", _ {
		expect(english().text(TextId::ErrorSdCard)).to_equal(std::string_view{"SD card error"});
	});

	it("ends the last string's text with a NUL", _ {
		const std::string_view text = english().text(kLastId);
		expect(english().c_str(kLastId)[text.size()]).to_equal('\0');
		expect(std::string_view{english().c_str(kLastId)}).to_equal(text);
	});

	it("gives a short label where there is one, and nothing where there is none", _ {
		expect(english().short_text(TextId::Alternate)).to_equal(std::optional<std::string_view>{"ALT"});
		expect(english().short_text(TextId::ErrorSdCard)).to_equal(std::optional<std::string_view>{});
	});

	it("labels a string with its short label, or with its text when it has none", _ {
		expect(english().label(TextId::Alternate)).to_equal(std::string_view{"ALT"});
		expect(english().label(TextId::ErrorSdCard)).to_equal(std::string_view{"SD card error"});
	});

	it("reads English until another locale is selected, and the selected one after", _ {
		expect(static_cast<const void*>(&l10n::current())).to_equal(static_cast<const void*>(&l10n::kEnglish));
		l10n::select(kOther);
		expect(l10n::current().catalog.text(static_cast<TextId>(1))).to_equal(std::string_view{"Zwei"});
		l10n::select(l10n::kEnglish);
		expect(static_cast<const void*>(&l10n::current())).to_equal(static_cast<const void*>(&l10n::kEnglish));
	});
});
// clang-format on

DELUGE_SPEC(catalog_spec, l10n_catalog)
