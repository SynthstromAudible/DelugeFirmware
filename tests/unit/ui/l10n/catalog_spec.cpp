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

// A second catalog to select: id 1 reads "Zwei", every other id the empty string (a NUL of its own).
constexpr auto kOtherText = [] {
	std::array<char, l10n::kTextCount + 4> text{};
	std::ranges::copy(std::string_view{"Zwei"}, text.begin() + 1);
	return text;
}();
constexpr auto kOtherOffsets = [] {
	std::array<std::uint16_t, l10n::kTextCount + 1> offsets{0, 1};
	for (std::size_t index = 2; index < offsets.size(); ++index) {
		offsets[index] = static_cast<std::uint16_t>(index + 4);
	}
	return offsets;
}();
constexpr l10n::Catalog kOtherCatalog{kOtherText, kOtherOffsets, {}};
constexpr l10n::Locale kOther{kOtherCatalog};

constexpr auto kPastLastId = static_cast<TextId>(l10n::kTextCount);
constexpr auto kLargestId = static_cast<TextId>(0xFFFF);

/// @brief Whether `select` takes a @p L: a locale it may keep the address of, never a temporary.
template <class L>
concept Selectable = requires(L&& locale) { l10n::select(std::forward<L>(locale)); };
static_assert(Selectable<const l10n::Locale&>);
static_assert(!Selectable<l10n::Locale>);
} // namespace

// clang-format off
describe l10n_catalog("deluge.ui.l10n", $ {
	after_each([] { l10n::select(l10n::kEnglish); });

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

	// The horizontal menus' column labels and the 7-segment display read as main's do (#5425's RSET and LINK too).
	it("gives main's short labels to the strings that have one", _ {
		expect(english().short_text(TextId::ReverseProbability)).to_equal(std::optional<std::string_view>{"RVRS"});
		expect(english().short_text(TextId::NoteProbability)).to_equal(std::optional<std::string_view>{"NOTE"});
		expect(english().short_text(TextId::RandomizerLock)).to_equal(std::optional<std::string_view>{"LOCK"});
		expect(english().short_text(TextId::UpDown)).to_equal(std::optional<std::string_view>{"UPDN"});
		expect(english().short_text(TextId::Modulator1)).to_equal(std::optional<std::string_view>{"Mod1"});
		expect(english().short_text(TextId::ResetParamValues)).to_equal(std::optional<std::string_view>{"RSET"});
		expect(english().short_text(TextId::TrackLink)).to_equal(std::optional<std::string_view>{"LINK"});
	});

	it("labels a string with no short label of its own with its text", _ {
		expect(english().short_text(TextId::SpreadVelocity)).to_equal(std::optional<std::string_view>{});
		expect(english().short_text(TextId::None)).to_equal(std::optional<std::string_view>{});
		expect(english().label(TextId::SpreadVelocity)).to_equal(std::string_view{"Velocity Spread"});
		expect(english().label(TextId::None)).to_equal(std::string_view{"None"});
	});

	it("reads an id past the last as Empty", _ {
		expect(english().text(kPastLastId)).to_equal(std::string_view{});
		expect(std::string_view{english().c_str(kPastLastId)}).to_equal(std::string_view{});
		expect(english().label(kLargestId)).to_equal(std::string_view{});
	});

	it("reads English until another locale is selected, and the selected one after", _ {
		expect(static_cast<const void*>(&l10n::current())).to_equal(static_cast<const void*>(&l10n::kEnglish));
		l10n::select(kOther);
		expect(l10n::current().catalog.text(static_cast<TextId>(1))).to_equal(std::string_view{"Zwei"});
		expect(l10n::current().catalog.text(kLastId)).to_equal(std::string_view{});
	});

	it("reads a text, its C string, its short label and its label through the locale in use", _ {
		expect(l10n::text(TextId::ErrorSdCard)).to_equal(std::string_view{"SD card error"});
		expect(std::string_view{l10n::c_str(TextId::ErrorSdCard)}).to_equal(std::string_view{"SD card error"});
		expect(l10n::short_text(TextId::Alternate)).to_equal(std::optional<std::string_view>{"ALT"});
		expect(l10n::label(TextId::Alternate)).to_equal(std::string_view{"ALT"});
		l10n::select(kOther);
		expect(l10n::text(static_cast<TextId>(1))).to_equal(std::string_view{"Zwei"});
		expect(std::string_view{l10n::c_str(static_cast<TextId>(1))}).to_equal(std::string_view{"Zwei"});
		expect(l10n::short_text(TextId::Alternate)).to_equal(std::optional<std::string_view>{});
		expect(l10n::label(static_cast<TextId>(1))).to_equal(std::string_view{"Zwei"});
	});

	it("reads English again in the next spec after one selected another", _ {
		expect(static_cast<const void*>(&l10n::current())).to_equal(static_cast<const void*>(&l10n::kEnglish));
	});
});
// clang-format on

DELUGE_SPEC(catalog_spec, l10n_catalog)
