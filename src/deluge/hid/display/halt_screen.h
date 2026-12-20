#pragma once

/// @file
/// @brief The halt screen's text: what a violation, a fault or a Rust panic leaves on the OLED once the device has
///        stopped, so that a user can report the site and the build it halted in.

#include "libdeluge/tier.h"
import std;

namespace deluge::hid::display {

/// @brief The most characters a halt line holds: the panel's width in 6-pixel cells.
inline constexpr std::size_t kHaltLineChars = 21;

/// @brief One line of the halt screen, NUL-terminated.
using HaltLine = std::array<char, kHaltLineChars + 1>;

/// @brief The halt screen's lines: the site (in hex, as `deluge-events --site` takes it), the build (its id's first
///        four bytes, as the ELF archive names it), the tier that halted, and what to do.
/// @param site The violated site's id; a Rust panic's is the reserved panic site.
/// @param build_id The image's linker build id; empty on an image without one.
/// @param context The tier the violation ran on.
/// @return The four lines. Built without allocating: a halt may run in an interrupt.
inline std::array<HaltLine, 4> halt_lines(std::uint32_t site, std::span<const std::uint8_t> build_id,
                                          DelugeTier context) noexcept {
	std::array<HaltLine, 4> lines{};
	const auto put = [](HaltLine& line, std::string_view text) {
		const std::size_t n = std::min(text.size(), kHaltLineChars);
		std::ranges::copy(text.substr(0, n), line.begin());
		line[n] = '\0';
	};
	std::array<char, 8> hex{};
	auto [end, _] = std::to_chars(hex.data(), hex.data() + hex.size(), site, 16);
	const std::string_view site_hex{hex.data(), end};
	std::array<char, kHaltLineChars> text{};
	auto at = std::ranges::copy(std::string_view{"Halted: site "}, text.begin()).out;
	at = std::ranges::copy(site_hex, at).out;
	put(lines[0], {text.data(), static_cast<std::size_t>(at - text.begin())});

	if (build_id.size() < 4) {
		put(lines[1], "Build unknown");
	}
	else {
		static constexpr std::string_view kDigits = "0123456789abcdef";
		at = std::ranges::copy(std::string_view{"Build "}, text.begin()).out;
		for (const std::uint8_t byte : build_id.first(4)) {
			*at++ = kDigits[byte >> 4];
			*at++ = kDigits[byte & 0xF];
		}
		put(lines[1], {text.data(), static_cast<std::size_t>(at - text.begin())});
	}

	switch (context) {
	case DELUGE_TIER_INTERACTION:
		put(lines[2], "Tier: ui");
		break;
	case DELUGE_TIER_STORAGE:
		put(lines[2], "Tier: storage");
		break;
	case DELUGE_TIER_AUDIO:
		put(lines[2], "Tier: audio");
		break;
	}
	put(lines[3], "Note both, reboot.");
	return lines;
}

} // namespace deluge::hid::display
