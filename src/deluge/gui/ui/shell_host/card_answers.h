#pragma once

/// @file
/// @brief What the host's ports hand a scene back from the card: an error as a notice error code, and a folder made.

#include "definitions_cxx.hpp"
#include "storage/file_catalogue.h"

#include <cstdint>
#include <expected>
#include <string_view>

namespace deluge::gui::shell_host {

/// @return @p error as the notice error code a scene shows (`base::notify::notice_error_code`).
[[nodiscard]] inline int16_t code_of(Error error) {
	return static_cast<int16_t>(error);
}

/// @brief Make the folder @p path, and any above it that are missing.
/// @return Nothing on success; the card's error, as a notice error code, otherwise.
[[nodiscard]] inline std::expected<void, int16_t> make_folder(std::string_view path) {
	const Error error = deluge::storage::FileCatalogue::makeFolder(path);
	if (error != Error::NONE) {
		return std::unexpected(code_of(error));
	}
	return {};
}

} // namespace deluge::gui::shell_host
