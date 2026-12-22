/// @file
/// @brief `Catalog`: one language's texts, packed: every text NUL-terminated in one array, read by `TextId`.

export module deluge.ui.l10n:catalog;

import :id;
import std;

export namespace deluge::ui::l10n {

/// @brief One language's texts, as views over its generated tables (a catalog owns nothing).
///
/// The text array holds every text, each followed by a NUL; `offsets` gives where each `TextId`'s text starts, and one
/// more, where the texts end. `shorts` lists the short labels (a narrow column's label) in `TextId` order, by where
/// each one's NUL-terminated text starts in the same array.
class Catalog {
public:
	/// @param text    Every text, each followed by a NUL.
	/// @param offsets Where each id's text starts in @p text, then where the texts end: `kTextCount + 1` of them.
	/// @param shorts  The short labels, in `TextId` order.
	constexpr Catalog(std::span<const char> text, std::span<const std::uint16_t> offsets,
	                  std::span<const ShortEntry> shorts)
	    : text_{text}, offsets_{offsets}, shorts_{shorts} {}

	/// @brief @p id's text.
	[[nodiscard]] constexpr std::string_view text(TextId id) const {
		const std::size_t index = std::to_underlying(id);
		return {text_.data() + offsets_[index], static_cast<std::size_t>(offsets_[index + 1] - offsets_[index] - 1)};
	}

	/// @brief @p id's text as a C string: the catalog's tables put a NUL after every text.
	[[nodiscard]] constexpr const char* c_str(TextId id) const {
		return text_.data() + offsets_[std::to_underlying(id)];
	}

	/// @brief @p id's short label, if it has one.
	[[nodiscard]] constexpr std::optional<std::string_view> short_text(TextId id) const {
		const auto found = std::ranges::lower_bound(shorts_, id, {}, &ShortEntry::id);
		if (found == shorts_.end() || found->id != id) {
			return std::nullopt;
		}
		return std::string_view{text_.data() + found->offset};
	}

	/// @brief What a narrow column labels @p id with: its short label, or its text when it has none.
	[[nodiscard]] constexpr std::string_view label(TextId id) const { return short_text(id).value_or(text(id)); }

private:
	std::span<const char> text_;
	std::span<const std::uint16_t> offsets_;
	std::span<const ShortEntry> shorts_;
};

} // namespace deluge::ui::l10n
