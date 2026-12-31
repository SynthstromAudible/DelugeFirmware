#pragma once

/// @file
/// @brief The load browsers the clip view, session, arranger and kit rows open, through the guest: the preset load
///        browser scene, on the row for what is loaded, and the file browser scene on its MIDI device definition row.

import std.compat;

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

/// @brief Open the load browser for a synth into the kit row @p row of @p kit, played by @p clip; @p drum is the row's
///        sound, or null for a row without one.
/// @return Whether it is open.
bool openSynthToKitRowBrowser(Instrument& kit, InstrumentClip& clip, SoundDrum* drum, const NoteRow& row);

/// @brief How the pattern load browser pastes, as the clip view's LOAD + X picks it with CROSS SCREEN or SCALE held.
enum class PatternPaste : uint8_t { Plain, NoOverwrite, NoScaling };

/// @brief Open the pattern load browser on the current clip: a melodic clip's, a kit's whole (affect-entire), or its
///        selected drum's; pasting as @p paste says.
/// @return Whether it is open.
bool openPatternLoadBrowser(PatternPaste paste);

/// @return Whether the pattern load browser scene is up: its pastes and previews are undoable actions on the clip's
///         notes, and the timeline's zoom plays no pin animation under it.
bool patternLoadOpen();

/// @brief Open the file browser on the MIDI device definition row for the current clip's MIDI track, as its menu's
///        LINKED does.
/// @return Whether it is open.
bool openMidiDeviceLoadBrowser();

} // namespace deluge::gui::ui
