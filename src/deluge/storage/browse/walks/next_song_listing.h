#pragma once

/// @file
/// @brief The MIDI next-song command's folder listing and its pick of the neighbour.

#include "ui/scenes/bind/ports/lister.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::storage::browse {

/// @return The song @p direction away from @p currentFileName in @p listing (song files, sorted in the browsers'
///         order), wrapping at the ends: from a listed name one past it, from an unlisted one the entry where it sorts
///         going on and the one before it going back. The current song when it is alone; nothing for an empty
///         listing.
[[nodiscard]] std::optional<std::string> nextSongIn(const deluge::ui::scenes::bind::FolderListing& listing,
                                                    std::string_view currentFileName, int8_t direction);

/// @brief The next song's folder, listed through a lister, and the neighbour picked from the whole listing.
///
/// One folder, song files only (XML and JSON), no folders, no song instruments, and no default folder: a folder that
/// has gone lists nothing. The firmware lists through the engine host's yielding lister.
class NextSongListing {
public:
	/// @brief Ask @p lister for @p dir, to pick the song @p direction away from @p currentFileName.
	void arm(deluge::ui::scenes::bind::Lister& lister, std::string_view dir, std::string_view currentFileName,
	         int8_t direction);
	/// @brief Move the listing on. @return Whether it is still waiting on the listing.
	bool tick();
	[[nodiscard]] bool running() const { return running_; }
	/// @brief The neighbour's file name, or nothing (a failed listing, an empty folder). Meaningful once @ref tick has
	///        returned false.
	[[nodiscard]] const std::optional<std::string>& result() const { return result_; }
	/// @brief Forget a listing still out.
	void drop();

private:
	deluge::ui::scenes::bind::Lister* lister_{};
	std::string current_;
	int8_t direction_{1};
	bool running_{false};
	std::optional<std::string> result_;
};

} // namespace deluge::storage::browse
