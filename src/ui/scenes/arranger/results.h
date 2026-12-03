#pragma once

/// @file
/// @brief The arranger scene's own: the results its handlers answer with, and its numbers as the screen words them.
///        Not for other scenes.

#include "ui/shell/scene.h"

#include <array>
#include <charconv>
#include <cstdint>
#include <string>

namespace deluge::ui::scenes::arranger::detail {

/// @brief The event taken, nothing to draw again.
[[nodiscard]] inline shell::Result handled() {
	shell::Result r;
	r.handled = true;
	return r;
}

/// @brief The event taken, every surface drawn again.
[[nodiscard]] inline shell::Result repaint() {
	shell::Result r = handled();
	(void)r.actions.push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
	return r;
}

/// @brief @p number in decimal.
[[nodiscard]] inline std::string number_text(int32_t number) {
	std::array<char, 12> buffer{};
	const auto [end, error] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), number);
	return error == std::errc{} ? std::string(buffer.data(), end) : std::string{};
}

} // namespace deluge::ui::scenes::arranger::detail
