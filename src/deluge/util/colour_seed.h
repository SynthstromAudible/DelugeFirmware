#pragma once

/// @file
/// @brief The colour seed a song's new clips and rows take their colours from (`project::colour_offset_for`): the
///        clock's on the device, a fixed one on a host build, or one a harness pinned.

#include <cstdint>
#include <optional>

namespace deluge {

/// @brief The seed a new or loaded song starts from: the pin when one is set; otherwise the fixed
///        `project::kHostColourSeed` off the A9 (host builds and specs), the clock on the device.
[[nodiscard]] uint32_t initial_colour_seed();

/// @brief Pins the seed every later song starts from, or clears the pin with `std::nullopt`.
void pin_colour_seed(std::optional<uint32_t> seed);

} // namespace deluge

/// @brief Pins the colour seed (see @ref deluge::pin_colour_seed) and gives it to the current song, if there is one.
///        Apart from @ref deluge_seed_noise, so varying the audio's seed never moves a colour.
extern "C" void deluge_seed_colours(uint32_t seed);
