#pragma once

/// @file
/// @brief The names a save browser offers: the next free variation of the name being saved over, and the next slot
///        name of a numbered family.
///
/// Two forms, as legacy names them:
///   - `<slot prefix><1-3 digits>[letter]` (songs, whose slot prefix is "SONG"): the first free letter after the one
///     the name carries — `SONG185` → `SONG185A` → `SONG185B`.
///   - anything else: one past the highest number the family holds — `MYTRACK` → `MYTRACK 2`, `TRACK_1` → `TRACK_2`
///     (an existing `_` or ` ` delimiter is kept). Numbers count up from the highest member, not into a gap, so a
///     deleted `MYTRACK 3` is not handed back. The name being saved over is on the card, so its own number is a floor.
///
/// Presets pass an empty slot prefix and take the numeric form only.
///
/// What a folder holds of a name's family is surveyed from every name the listing reads (`NameFamily`, fed through a
/// `bind::NameObserver`), not from the window the listing keeps: a family member can sort any distance from the name.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::ui::scenes::browser {

/// @return Whether @p a and @p b are equal, ignoring ASCII letter case.
[[nodiscard]] bool caseless_equal(std::string_view a, std::string_view b) noexcept;

/// @return @p name without its extension: up to its last dot, or the whole name when it has none.
[[nodiscard]] std::string_view stem_of(std::string_view name) noexcept;

/// @brief What a folder holds of a name's family: the variations `next_default_name` must not hand out.
class NameFamily {
public:
	/// @param current The name being saved over, without extension ("SONG185", "MY PROJECT 11").
	/// @param slot_prefix "SONG" for songs, which take letter variations; empty for everything else.
	NameFamily(std::string_view current, std::string_view slot_prefix);

	/// @brief Fold in one name the folder holds.
	/// @param file_name With or without its extension. Names differing only in case are the same name.
	void observe(std::string_view file_name) noexcept;

	/// @brief Forget everything observed, for a read that starts over.
	void restart() noexcept;

	/// @return The highest N among the family's `<base><delimiter>N` names observed, 0 if none.
	[[nodiscard]] int32_t highest_number() const noexcept { return highest_number_; }

	/// @return A bit per observed `<stem><letter>` name, bit 0 for 'A'.
	[[nodiscard]] uint32_t taken_letters() const noexcept { return taken_letters_; }

private:
	std::string letter_stem_;   ///< "SONG185" for a slot-form name, else empty
	std::string number_prefix_; ///< "MY PROJECT " for any other name, else empty
	int32_t highest_number_ = 0;
	uint32_t taken_letters_ = 0;
};

/// @brief The next free variation of @p current.
/// @param current The name being saved over, no extension.
/// @param slot_prefix As for `NameFamily`.
/// @param family The folder's survey of @p current's family.
/// @return The name, or nothing when no variation is free (letters past Z, numbers past 9999).
[[nodiscard]] std::optional<std::string> next_default_name(std::string_view current, std::string_view slot_prefix,
                                                           const NameFamily& family);

/// @brief The slot name after @p last: "SYNT7" after "SYNT6".
/// @param last The highest-sorting entry's name without extension, or empty when the folder has none.
/// @param thing The slot prefix, "SYNT" or "KIT".
/// @return @p thing and the number after the digits that follow it in @p last, padded to as many digits as @p last
///         had; @p thing + "1" when there is no entry or no digits.
[[nodiscard]] std::string next_slot_name(std::string_view last, std::string_view thing);

} // namespace deluge::ui::scenes::browser
