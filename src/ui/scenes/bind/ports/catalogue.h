#pragma once

/// @file
/// @brief The card's file listing a browser shows: one catalogue for the whole program, listed one folder at a time
///        and owned by one listing at a time.

#include "ui/scenes/bind/ports/lister.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::ui::scenes::bind {

/// @brief One entry of the listed folder.
struct CatalogueEntry {
	std::string_view name; ///< the file's name with its extension, or the folder's; valid until the catalogue changes
	bool folder = false;   ///< whether the entry is a folder
	bool in_song = false;  ///< whether one of the song's instruments stands behind the entry
	bool maybe_on_card = true; ///< false only for a song instrument never saved: no file behind it
};

/// @brief The card's file catalogue: one for the whole program, owned by one listing at a time.
class Catalogue {
public:
	virtual ~Catalogue() = default;
	/// @brief Take the catalogue for @p owner.
	/// @return False when another owner holds it, which is left holding it.
	[[nodiscard]] virtual bool claim(const void* owner) = 0;
	/// @brief Give the catalogue back; nothing happens unless @p owner holds it.
	virtual void release(const void* owner) = 0;
	/// @brief Run one listing on the claimed catalogue, on the caller's stack.
	[[nodiscard]] virtual ListingOutcome list(const ListingSpec& spec) = 0;
	/// @return The listed folder's path, empty at the card's root.
	[[nodiscard]] virtual std::string_view dir() const = 0;
	/// @return The number of entries held: the listing's window, not the whole folder.
	[[nodiscard]] virtual std::size_t count() const = 0;
	/// @return The entry at @p index, or none past the end.
	[[nodiscard]] virtual std::optional<CatalogueEntry> entry(std::size_t index) const = 0;
	/// @brief Where @p name sorts among the entries, in the order the last listing sorted them.
	[[nodiscard]] virtual SearchHit search(std::string_view name) = 0;
	/// @return Whether the listing left out entries before its window.
	[[nodiscard]] virtual bool culled_before() const = 0;
	/// @return Whether the listing left out entries after its window.
	[[nodiscard]] virtual bool culled_after() const = 0;
	/// @brief Drop the entry at @p index, as a deleted file leaves the list; nothing happens past the end.
	virtual void erase(std::size_t index) = 0;
	/// @brief Drop every entry.
	virtual void clear() = 0;
};

} // namespace deluge::ui::scenes::bind
