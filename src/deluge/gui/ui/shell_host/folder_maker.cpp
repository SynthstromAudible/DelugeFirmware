#include "base/error.h"
#include "gui/ui/shell_host/card_answers.h"

#include "storage/byte_channel.h"
#include "storage/make_folder.h"

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace deluge::gui::shell_host {

void FolderMaker::request(std::string_view path) {
	answer_.reset();
	// A newer request replaces one not yet answered: the older one's answer, when it comes, names a ticket no longer
	// asked for and is dropped.
	const uint32_t ticket = ++ticket_;
	const std::string copy{path};
	if (deluge::storage::bytes::submitMkdirAll(copy.c_str(), &FolderMaker::done,
	                                           reinterpret_cast<void*>(static_cast<uintptr_t>(ticket)))) {
		return;
	}
	if (deluge::storage::bytes::usingByteChannel()) {
		// After boot a path the channel cannot carry is not made at all: the card is the channel's to touch.
		answer_ = std::unexpected(code_of(Error::FILE_NOT_FOUND));
		return;
	}
	// Before boot: made here, where blocking is legal.
	const Error error = deluge::storage::makeFolders(path);
	answer_ = error == Error::NONE ? std::expected<void, int16_t>{} : std::unexpected(code_of(error));
}

void FolderMaker::done(void* ticket, deluge::storage::bytes::SettingsOutcome outcome) {
	FolderMaker& maker = folder_maker();
	if (static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ticket)) != maker.ticket_) {
		return; // a creation a newer request replaced
	}
	// The channel says whether the folders are there, not the card's reason when they are not.
	maker.answer_ = outcome == deluge::storage::bytes::SettingsOutcome::Written
	                    ? std::expected<void, int16_t>{}
	                    : std::expected<void, int16_t>{std::unexpected(code_of(Error::SD_CARD))};
}

FolderMaker& folder_maker() {
	static FolderMaker maker;
	return maker;
}

} // namespace deluge::gui::shell_host
