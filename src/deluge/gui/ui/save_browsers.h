#pragma once

/// @file
/// @brief The preset save browsers, as the clip view, the sound menu and the kit rows open them: the save browser
///        scene, on the row for what is saved, opened through the guest.

class ParamManagerForTimeline;
class SoundDrum;

namespace deluge::gui::ui {

/// @brief Open the save browser on the current instrument's preset: a synth, a kit or a MIDI preset, by its type.
/// @return Whether it is open.
bool openPresetSaveBrowser();

/// @brief Open the save browser on a kit row's sound, saved as a synth preset.
/// @return Whether it is open.
bool openKitRowSaveBrowser(SoundDrum& drum, ParamManagerForTimeline& params);

} // namespace deluge::gui::ui
