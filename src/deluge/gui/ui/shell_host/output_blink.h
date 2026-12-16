#pragma once

/// @file
/// @brief The type LEDs a clip's track swap leaves: its type blinking and the clip's own view LEDs.

#include "definitions_cxx.hpp"

class Clip;

namespace deluge::gui::shell_host {

/// @brief Blinks @p type's LED and puts out the other type LEDs (an audio track blinks none), and lights KEYBOARD,
///        SCALE_MODE and CROSS_SCREEN_EDIT as @p clip shows them: an instrument clip on the keyboard screen, in scale
///        mode on a track that is not a kit, wrapping its edits. With no instrument clip they are out.
void blink_output_type(OutputType type, const ::Clip* clip);

} // namespace deluge::gui::shell_host
