#include "gui/ui/shell_host/walks/next_song_listing.h"
#include "storage/browse/walks/next_song_listing.h"
#include "ui/scenes/bind/ports/lister.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::gui::shell_host {

using deluge::ui::scenes::bind::FolderListing;
using deluge::ui::scenes::bind::ListerPoll;
using deluge::ui::scenes::bind::ListingSpec;

std::optional<std::string> nextSongIn(const FolderListing& listing, std::string_view currentFileName,
                                      int8_t direction) {
	const auto size = static_cast<int64_t>(listing.size());
	if (size == 0) {
		return std::nullopt;
	}
	const auto at = listing.search(currentFileName);
	const auto start = static_cast<int64_t>(at.index);
	// Listed: one past it either way. Unlisted: the entry where it sorts going on, the one before going back.
	int64_t i = direction > 0 ? (at.exact ? start + 1 : start) : start - 1;
	i = ((i % size) + size) % size;
	return std::string{listing.at(static_cast<std::size_t>(i))->name};
}

void NextSongListing::arm(deluge::ui::scenes::bind::Lister& lister, std::string_view dir,
                          std::string_view currentFileName, int8_t direction) {
	lister_ = &lister;
	current_ = currentFileName;
	direction_ = direction;
	result_.reset();
	// No default folder: a folder that has gone lists nothing, rather than SONGS.
	lister_->request(ListingSpec{.path = std::string{dir}, .allow_folders = false});
	running_ = true;
}

bool NextSongListing::tick() {
	if (!running_) {
		return false;
	}
	switch (lister_->poll()) {
	case ListerPoll::Idle:
	case ListerPoll::Waiting:
		return true;
	case ListerPoll::Failed:
		running_ = false;
		return false;
	case ListerPoll::Landed:
		break;
	}
	result_ = nextSongIn(lister_->take(), current_, direction_);
	running_ = false;
	return false;
}

void NextSongListing::drop() {
	if (running_ && lister_ != nullptr) {
		lister_->drop();
	}
	running_ = false;
}

} // namespace deluge::gui::shell_host
