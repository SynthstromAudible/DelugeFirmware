/// @file
/// @brief The order the browser lists a folder's names in.

export module deluge.storage.files.name_order;

import std.compat;

export namespace deluge::storage::files {

/// @brief What a folder's names mean when they are ordered.
struct NameOrder {
	bool note_names = false; ///< compare note names ("C3", "Db-1", "F#10") as pitches, octaves from C
};

/// @brief The browser's order of two names.
///
/// Like a byte compare, except:
/// - A to Z compare as a to z.
/// - Runs of digits compare as numbers ("SONG2" before "SONG10"). Of two runs of equal value, the one with more
///   leading zeros sorts first, but only once the rest of the names tie.
/// - '.' and then '_' sort before every other character.
/// - When @p order asks, a note name at any position (a letter A to G, an optional '#' or 'b', an optional '-', then
///   digits) compares as a pitch, and sorts before text that is not a note. Of two spellings of one pitch ("C03" and
///   "C3"), the longer sorts first, also only once the rest of the names tie.
/// - A name sorts before the longer names it begins.
/// @return less, equivalent or greater as @p a sorts before, with or after @p b.
[[nodiscard]] std::weak_ordering compare_names(std::string_view a, std::string_view b, NameOrder order = {});

} // namespace deluge::storage::files
