#pragma once

/// @file
/// @brief The halt screen: what a contract violation or a Rust panic leaves on the OLED once the device has
///        stopped, so that a user can report the site and the build it halted in.

#include "base/panic.h"
#include "libdeluge/events.h"
#include "libdeluge/tier.h"
import std;

import deluge.base.text.hex;

namespace deluge::debug {

/// @brief The most characters a halt line holds: the panel's width in 6-pixel cells.
inline constexpr std::size_t kHaltLineChars = 21;

/// @brief One line of the halt screen, NUL-terminated.
using HaltLine = std::array<char, kHaltLineChars + 1>;

/// @brief How the pad report draws a halt at @p site: a Rust panic's commit orange, a contract violation's yellow.
constexpr DelugeCpuFault halt_fault_kind(std::uint32_t site) noexcept {
	return site == DELUGE_EVENTS_SITE_PANIC ? DELUGE_CPU_FAULT_RUST_PANIC : DELUGE_CPU_FAULT_CONTRACT;
}

/// @brief The halt screen's lines: the site (in hex, as `deluge-events --site` takes it; a Rust panic, which has no
///        site record, by name), the build (its id's first four bytes, as the ELF archive names it), the tier that
///        halted, and what to do.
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
	std::array<char, kHaltLineChars> text{};
	auto at = text.begin();
	if (site == DELUGE_EVENTS_SITE_PANIC) {
		put(lines[0], "Halted: Rust panic");
	}
	else {
		std::array<char, 9> hex{};
		at = std::ranges::copy(std::string_view{"Halted: site "}, text.begin()).out;
		at =
		    std::ranges::copy(deluge::base::text::format_hex(hex, site, 8, deluge::base::text::HexCase::Lower), at).out;
		put(lines[0], {text.data(), static_cast<std::size_t>(at - text.begin())});
	}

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

/// @brief The bytes of one whole OLED frame, 128 columns by six pages.
inline constexpr std::size_t kHaltFrameBytes = 768;

/// @brief Draw the halt screen into @p frame: cleared, then the site, the build and the tier, a line each.
/// @param site The halt's site id. @param build_id The image's build id, empty when it has none.
/// @param context The tier the halt was raised on. @param frame The frame drawn, in the panel's page layout.
void draw_halt(std::uint32_t site, std::span<const std::uint8_t> build_id, DelugeTier context,
               std::span<std::uint8_t, kHaltFrameBytes> frame);

} // namespace deluge::debug
