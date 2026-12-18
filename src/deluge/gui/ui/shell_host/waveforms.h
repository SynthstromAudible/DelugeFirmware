#pragma once

/// @file
/// @brief The host's Waveforms, built in `shell_host/waveforms.cpp`.

import std.compat;

class Sample;

namespace deluge::ui::scenes::bind {
class Waveforms;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The identity a waveform's info carries for @p sample: its lifetime serial (`Sample::serial`), so another
///        file, a take, or a sample constructed later in the same memory has another. Never 0.
[[nodiscard]] uint64_t waveform_identity(const ::Sample& sample);

/// @brief The host's Waveforms: the samples a song's ranges and audio clips, the browser's preview and the slicer
///        hold, with the columns read lately kept per sample.
[[nodiscard]] const deluge::ui::scenes::bind::Waveforms& waveforms();

} // namespace deluge::gui::shell_host
