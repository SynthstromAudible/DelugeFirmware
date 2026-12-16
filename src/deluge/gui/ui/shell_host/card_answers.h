#pragma once

/// @file
/// @brief What the host's ports hand a scene back from the card: an error as a notice error code, and a folder made.

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "storage/byte_channel.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::gui::shell_host {

/// @return @p error as the notice error code a scene shows (`base::notify::notice_error_code`).
[[nodiscard]] inline int16_t code_of(Error error) {
	return static_cast<int16_t>(error);
}

/// @brief The save browsers' folder creation: queued on the card's byte channel, which makes it on the storage tier and
///        says how it ended; before boot, where blocking is legal, made at once. After boot a path the channel cannot
///        carry is refused, not made inline. One at a time: a newer request
///        replaces one not yet answered. A creation the channel gives up on ends as the card error.
class FolderMaker {
public:
	/// @brief Ask for @p path, and any folders above it that are missing, to be made.
	void request(std::string_view path);
	/// @return The answer, once: nothing on success, the card's error as a notice error code otherwise; none while the
	///         folder is still being made, or with none asked for.
	[[nodiscard]] std::optional<std::expected<void, int16_t>> take() { return std::exchange(answer_, std::nullopt); }

private:
	/// @brief The channel's end of the creation asked for under @p ticket.
	static void done(void* ticket, deluge::storage::bytes::SettingsOutcome outcome);

	uint32_t ticket_ = 0;
	std::optional<std::expected<void, int16_t>> answer_;
};

/// @return The host's folder maker.
[[nodiscard]] FolderMaker& folder_maker();

} // namespace deluge::gui::shell_host
