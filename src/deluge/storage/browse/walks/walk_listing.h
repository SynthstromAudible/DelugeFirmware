#pragma once

/// @file
/// @brief What every preset walk shares: the listing it asks for, the song instruments it may not land on, and what it
///        hands back.

#include "definitions_cxx.hpp"
#include "ui/scenes/bind/ports/lister.h"

#include <cstddef>
#include <string>
#include <string_view>

class Instrument;

namespace deluge::gui::shell_host {

/// @brief What a preset walk landed on: what `InstrumentLoad` copies into its acquisition.
struct WalkHit {
	std::string dir;          ///< the folder the preset is in
	std::string fileName;     ///< its file name, extension included
	Instrument* instrument{}; ///< the song's instrument behind the entry, when one is
	bool inSong{};            ///< whether that instrument is live in the song, not hibernating
};

/// @return A walk's listing request: @p dir's XML files, its folders when @p folders, and the song's instruments of
///         @p type beside them when @p songInstruments. No default folder: a missing folder fails the listing.
[[nodiscard]] deluge::ui::scenes::bind::ListingSpec walk_spec(std::string_view dir, OutputType type, bool folders,
                                                              bool songInstruments);

/// @brief Drop the song instruments @p requirement rules out, as main's `Browser::deleteFolderAndDuplicateItems` does
///        after its read: under INSTRUMENT_UNUSED every one live in the song; under INSTRUMENT_AVAILABLE_IN_SESSION
///        every one with an active clip in the session.
void drop_unavailable(deluge::ui::scenes::bind::FolderListing& listing, Availability requirement);

/// @return The hit for the entry at @p index of @p listing, which must be in range.
[[nodiscard]] WalkHit hit_of(const deluge::ui::scenes::bind::FolderListing& listing, std::size_t index);

} // namespace deluge::gui::shell_host
