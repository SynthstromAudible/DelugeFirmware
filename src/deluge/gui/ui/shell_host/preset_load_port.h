#pragma once

/// @file
/// @brief The host's `PresetLoad`: the preset load browser's loads, through `instrumentLoad` and the browse session.
///        See `ui/scenes/bind/ports/preset_load.h`.

#include <cstdint>

class Instrument;
class InstrumentClip;
class NoteRow;
class SoundDrum;
enum class OutputType : uint8_t;

namespace deluge::ui::scenes::bind {
class PresetLoad;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The host's PresetLoad: the preset load browser's loads, through `instrumentLoad` and the browse session.
[[nodiscard]] deluge::ui::scenes::bind::PresetLoad& preset_load();

/// @brief Bind the preset loader to the visit about to open: loading @p type over @p instrument, played by @p clip
///        (null from the arranger or session).
void bind_preset_load_instrument(OutputType type, Instrument* instrument, InstrumentClip* clip);

/// @brief Bind the preset loader to loading a synth into the kit row @p row of @p kit, played by @p clip; @p drum is
/// the
///        row's sound, or null.
void bind_preset_load_kit_row(Instrument* kit, InstrumentClip* clip, SoundDrum* drum, const NoteRow& row);

} // namespace deluge::gui::shell_host
