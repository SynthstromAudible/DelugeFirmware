#pragma once

/// @file
/// @brief The host's MPE capture (`model/note/mpe_capture.h`): MPE input on a row whose notes the clip screen holds for
///        editing, written into those notes through `edits::SetParamValue`.
///
/// Each held press keeps the readings its MPE gives while it is the newest press, which the knobs' step-edit region
/// follows. A reading covers a quarter of a second: the X and Y values at the hardest pressure in it, and that
/// pressure. The note-off writes the oldest reading kept, about half a second back, else a newer one.

#include <cstdint>

namespace deluge::gui::shell_host {

/// @brief The edit pad held in @p slot is the newest press: the MPE played while it is held starts its readings afresh
///        (`shell_host/mpe_capture.cpp`).
void mpe_capture_begin(uint8_t slot);

} // namespace deluge::gui::shell_host
