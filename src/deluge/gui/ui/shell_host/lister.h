#pragma once

/// @file
/// @brief The host's `bind::Lister`: one folder listed through the directory channel, walked whole from its snapshot,
///        merged with the song's instruments, sorted and de-duplicated as main's browser lists.
///
/// A listing is a job of up to three opens: the folder asked for; when it is missing the default folder; when that is
/// missing too the default folder made and opened. A poll goes on through every open answered at once and stops at one
/// the channel has not answered, so a resumed job never redoes an open it made. Only the open waits on the card: the
/// walk reads the channel's in-memory snapshot, and the merge, sort and de-duplication touch no card at all.

import std.compat;

class Instrument;

namespace deluge::ui::scenes::bind {
class Lister;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's Lister: a folder listed whole through the directory channel, for the browser that is up.
[[nodiscard]] deluge::ui::scenes::bind::Lister& lister();

/// @return The song instrument a listing entry names (`bind::ListingEntry::instrument`), or null for 0.
[[nodiscard]] Instrument* instrument_of(uint64_t id);

} // namespace deluge::gui::shell_host
