#pragma once

/// @file
/// @brief The preset, pattern and MIDI device save browsers, as the clip view, the sound menu and the kit rows open
///        them: the save browser scene, on the row for what is saved, opened through the guest.

class ParamManagerForTimeline;
class SoundDrum;

namespace deluge::gui::ui {

/// @brief Open the save browser on the current instrument's preset: a synth, a kit or a MIDI preset, by its type.
/// @return Whether it is open.
bool openPresetSaveBrowser();

/// @brief Open the save browser on a kit row's sound, saved as a synth preset.
/// @return Whether it is open.
bool openKitRowSaveBrowser(SoundDrum& drum, ParamManagerForTimeline& params);

/// @brief Open the save browser on the current clip's pattern: a melodic one, the whole kit's (affect-entire) or the
///        selected drum's.
/// @return Whether it is open.
bool openPatternSaveBrowser();

/// @brief Open the save browser on the current MIDI track's device definition.
/// @return Whether it is open.
bool openMidiDeviceSaveBrowser();

} // namespace deluge::gui::ui
