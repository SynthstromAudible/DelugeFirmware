#pragma once

/// @file
/// @brief Opening a folder for a listing without card I/O on the caller's tier: through the directory channel once
///        boot has finished, directly before it.
///
/// One open is asked for and collected over several polls; a channel that leaves it unanswered for the whole stall
/// bound ends it with `Error::SD_CARD`, so a dead card shows an error instead of waiting for good. Giving up needs no
/// cleanup: the channel copied the path at the request, and an answer that arrives later holds one directory handle
/// only until the next answer displaces it and the driver closes it.

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "io/file.hpp"
#include "io/stall_bound.h"

#include <cstdint>
#include <expected>

namespace deluge::storage {

/// @brief How long a directory open may go unanswered by the channel before the listing gives up, in microseconds:
///        9 s, two and a half channel stall bounds, long enough for a slow card and short enough that a dead one ends
///        the listing with an error.
inline constexpr uint64_t kDirectoryStallUs = 9'000'000;

/// @return Whether a directory open goes through the directory channel: true once boot has finished. Before it (boot,
///         and the specs, which link no BSP and never finish booting) a direct open is legal.
[[nodiscard]] bool usingDirectoryChannel();

/// @return How many directory requests every listing has made through the channel. For gates.
[[nodiscard]] int32_t directoryRequests();

/// @brief One folder open in progress, polled until the channel answers it.
class DirectoryOpen {
public:
	explicit DirectoryOpen(uint64_t stallUs = kDirectoryStallUs) : wait_(stallUs) {}

	/// @brief Ask for @p path, or collect the answer to the ask before.
	/// @param path NUL-terminated folder path.
	/// @param createIfMissing Create @p path before opening it. Only the channel honours this; a direct open ignores
	///        it, so a caller before boot creates the folder itself.
	/// @return The open folder; or `Error::LISTING_DEFERRED` while the channel has not answered (poll again with the
	///         same path); `Error::SD_CARD` once it has left the open unanswered for the whole bound;
	///         `Error::FOLDER_DOESNT_EXIST` for a missing folder; `Error::FILE_NOT_FOUND` for a path the channel
	///         cannot carry; the card's error otherwise.
	[[nodiscard]] std::expected<deluge::io::Directory, Error> poll(char const* path, bool createIfMissing);

	/// @brief Forget the wait: the next poll's open starts its bound from nothing.
	void reset() { wait_.reset(); }

	/// @return When the open in hand gives up, on the app loop's clock, for a caller scheduling its next poll.
	[[nodiscard]] uint64_t deadlineUs() const { return wait_.deadlineUs(); }

private:
	/// @brief Note one unanswered poll. @return Whether the bound is now spent, in which case it starts again.
	[[nodiscard]] bool waitedPastBound();

	deluge::io::StallBound wait_;
};

} // namespace deluge::storage
