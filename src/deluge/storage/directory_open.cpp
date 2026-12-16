#include "storage/directory_open.h"

#include "base/error.h"
#include "io/file.hpp"
#include "libdeluge/channel.h"
#include "libdeluge/file_directory.h"
#include "libdeluge/types.h"
#include "storage/byte_channel.h"
#include "util/boot.h"
#include "util/functions.h"

#include <cstdint>
#include <cstring>
#include <expected>
#include <utility>

namespace deluge::storage {

namespace {

/// Every directory request made through the channel, by any listing. See `directoryRequests()`.
int32_t g_requests = 0;

/// @brief Map a DIRECTORY open's status onto an Error.
///
/// Exists because `delugeStatusToError` is shared with the file paths and collapses
/// `DELUGE_ERR_NOT_FOUND` onto `Error::FILE_NOT_FOUND`. For a directory open that is the wrong
/// answer, and not merely imprecise: `Error::FOLDER_DOESNT_EXIST` is what the missing-folder fallback
/// tests for, and what the change-type walk (`ConfirmPreset`) tests for before degrading to the
/// whole-type Unlaunched search. Both went dead when the filesystem moved to efatfs and the
/// directory open started routing through the shared mapping -- silently, because "folder missing"
/// and "file missing" both stop a listing, just with the wrong recovery and the wrong message.
///
/// Deliberately NOT a change to `delugeStatusToError` itself: a FILE that is not there really is
/// `FILE_NOT_FOUND`, and this is the one place that knows it opened a directory.
Error directoryOpenError(DelugeStatus status) {
	return status == DELUGE_ERR_NOT_FOUND ? Error::FOLDER_DOESNT_EXIST : delugeStatusToError(status);
}

} // namespace

int32_t directoryRequests() {
	return g_requests;
}

bool DirectoryOpen::waitedPastBound() {
	if (!wait_.tick()) {
		return false;
	}
	wait_.reset();
	return true;
}

bool usingDirectoryChannel() {
	// Every listing after boot can wait for the channel: legacy's listings and predictions resume from
	// graphicsRoutine(), a scene's lister on its next poll. Before boot there is no driver running to answer, and the
	// specs (which link no BSP) never finish booting; both open directly, which is legal there.
	return deluge::boot::finished();
}

std::expected<deluge::io::Directory, Error> DirectoryOpen::poll(char const* path, bool createIfMissing) {
	// A path the channel cannot key is refused HERE, with a real error, rather than passed on.
	// `deluge_file_directory_request` silently drops an over-long path and the collect then answers
	// UNKNOWN forever — which for the audio loader is a benign "ask again" but here is the attempt's
	// only forward path, so the browser would re-run the listing every tick with no error ever shown.
	// Deeply nested user folders can exceed the bound.
	if (std::strlen(path) >= DELUGE_PATH_MAX) {
		return std::unexpected(Error::FILE_NOT_FOUND);
	}

	if (!usingDirectoryChannel()) {
		// Counted, and frozen in alpha and beta builds, if it is ever reached after boot. The
		// selector above rules that out; this keeps it ruled out.
		deluge::storage::bytes::noteIoTier(deluge::storage::bytes::IoTier::Browser);
		auto opened = deluge::io::Directory::open(path);
		if (!opened.has_value()) {
			return std::unexpected(directoryOpenError(deluge::io::to_deluge_status(opened.error())));
		}
		return std::move(*opened);
	}

	DelugeHandle handle = DELUGE_HANDLE_NONE;
	DelugeStatus status = DELUGE_OK;
	switch (deluge_file_directory_collect(path, &handle, &status)) {
	case DELUGE_CHANNEL_READY:
		wait_.reset();
		return deluge::io::Directory::adopt(handle);
	case DELUGE_CHANNEL_UNKNOWN:
		// "Request it (again)" — the documented meaning, and never a failure to report. This is also
		// where the FIRST request for a path is issued: the attempt names a directory the channel has
		// not been told about, so its opening drive lands here.
		if (waitedPastBound()) {
			// The channel has left this open unanswered for the whole bound. A listing reports the card error through
			// onListingFailed(), and a prediction through its own error path, instead of showing "Working" for good.
			return std::unexpected(Error::SD_CARD);
		}
		deluge_file_directory_request(path, createIfMissing);
		g_requests++;
		return std::unexpected(Error::LISTING_DEFERRED);
	case DELUGE_CHANNEL_PENDING:
		// Requested or being opened. Ask again next tick and do NOT re-request, which would replace a
		// request that is about to be served.
		if (waitedPastBound()) {
			return std::unexpected(Error::SD_CARD); // see the UNKNOWN arm
		}
		return std::unexpected(Error::LISTING_DEFERRED);
	case DELUGE_CHANNEL_FAILED:
		// Terminal: the channel will not retry and neither may we, or a folder that cannot be opened
		// would be re-requested on every tick for as long as the browser sits on it. Mapped exactly as
		// the synchronous arm maps it, so the fallback fires on both.
		wait_.reset();
		return std::unexpected(directoryOpenError(status));
	default:
		// Not reachable through this header, and NOT folded into the FAILED arm above. `out_status`
		// is only written on FAILED, so an unrecognised status carries DELUGE_OK — and mapping that
		// through delugeStatusToError yields Error::NONE, which a caller reads as "the listing
		// succeeded and the folder is empty". A wrong status must not be able to become success.
		return std::unexpected(Error::UNSPECIFIED);
	}
}

} // namespace deluge::storage
