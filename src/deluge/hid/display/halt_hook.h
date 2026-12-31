#pragma once

/// @file
/// @brief The app's halt hook: what a contract violation or a Rust panic does once it has reported.

import std.compat;

#include "libdeluge/tier.h"

namespace deluge::hid::display {

/// @brief The bytes of one whole OLED frame, 128 columns by six pages.
inline constexpr std::size_t kHaltFrameBytes = 768;

/// @brief Draw the halt screen into @p frame: cleared, then the site, the build and the tier, a line each.
/// @param site The halt's site id. @param build_id The image's build id, empty when it has none.
/// @param context The tier the halt was raised on. @param frame The frame drawn, in the panel's page layout.
void draw_halt(std::uint32_t site, std::span<const std::uint8_t> build_id, DelugeTier context,
               std::span<std::uint8_t, kHaltFrameBytes> frame);

/// @brief Installs the hook (`deluge::contract::set_hook`): it fades the audio out, draws the pad report and shows
///        the halt screen with the site, the build and the tier, after which the device halts. Call first thing in
///        boot, before anything that can check.
void install_halt_hook();

} // namespace deluge::hid::display
