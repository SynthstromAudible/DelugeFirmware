#pragma once

/// @file
/// @brief The preset load browser, as the clip view, session, arranger and kit rows open it: the load browser scene,
///        on the row for what is loaded, opened through the guest.

#include <cstdint>

class Instrument;
class InstrumentClip;
class NoteRow;
class SoundDrum;
enum class OutputType : uint8_t;

namespace deluge::gui::ui {

/// @brief Open the load browser for @p type over @p instrument, played by @p clip (null from the arranger or
///        session).
/// @return Whether it is open.
bool openPresetLoadBrowser(OutputType type, Instrument& instrument, InstrumentClip* clip);

/// @brief Open the load browser for a synth into the kit row @p row (index @p rowIndex) of @p kit, played by @p clip;
///        @p drum is the row's sound, or null for a row without one.
/// @return Whether it is open.
bool openSynthToKitRowBrowser(Instrument& kit, InstrumentClip& clip, SoundDrum* drum, NoteRow& row, int32_t rowIndex);

} // namespace deluge::gui::ui
