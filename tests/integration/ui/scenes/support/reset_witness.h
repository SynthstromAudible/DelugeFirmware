#pragma once

/// @file
/// @brief What the five settings resets are told apart by, and the panel globals their confirmation window is drawn
///        under.
///
/// One global per subsystem, chosen so that each reset moves its own and leaves the others alone:
///  - `midi_thru` / `analog_in_ppqn`: `FlashStorage::resetSettings`, and nothing else writes them;
///  - `follow_root_note` / `follow_display_param`: Reset MIDI Follow (main's `MidiFollow::factoryReset`, here
///    `deluge::midi::settings::reset_follow`), which `resetSettings` does not touch;
///  - `drum_randomizer`: `RuntimeFeatureSettings::factoryReset`.
/// Every reset is run from `kPerturbed`, where each field is off the value its own reset writes, so "the reset ran" and
/// "the reset did not run" are always distinguishable. Swapping two resets' hooks changes the witness of both.

#include "definitions_cxx.hpp"
#include "gui/l10n/language.h"
#include "hid/display/oled_canvas/canvas.h"
#include "io/midi/midi_engine.h"
#include "model/settings/runtime_feature_settings.h"
#include "playback/playback_handler.h"
#include "storage/flash_storage.h"

#include <array>
#include <charconv>
#include <cstdint>
#include <format>
#include <optional>
#include <ostream>
#include <string_view>
#include <system_error>

namespace deluge::ui::scenes::spec::reset {

/// @brief The five globals a reset is identified by.
struct ResetWitness {
	bool midi_thru;
	uint32_t analog_in_ppqn;
	uint8_t follow_root_note;
	bool follow_display_param;
	uint32_t drum_randomizer;
	bool operator==(const ResetWitness&) const = default;
};

/// @brief Prints the five globals by name, as numbers, so a failed CppSpec comparison shows which reset moved which.
/// @param os The stream to print to.
/// @param w The witness.
/// @return @p os.
inline std::ostream& operator<<(std::ostream& os, const ResetWitness& w) {
	return os << std::format("{{midi_thru {:d}, analog_in_ppqn {}, follow_root_note {}, follow_display_param {:d}, "
	                         "drum_randomizer {}}}",
	                         w.midi_thru, w.analog_in_ppqn, w.follow_root_note, w.follow_display_param,
	                         w.drum_randomizer);
}

/// @brief The five globals as they are now.
inline ResetWitness witness() {
	return ResetWitness{midiEngine.midiThru, playbackHandler.analogInTicksPPQN, midiEngine.midiFollowKitRootNote,
	                    midiEngine.midiFollowDisplayParam,
	                    runtimeFeatureSettings.get(RuntimeFeatureSettingType::DrumRandomizer)};
}

/// @brief Put the five globals back to @p w.
inline void restore(const ResetWitness& w) {
	midiEngine.midiThru = w.midi_thru;
	playbackHandler.analogInTicksPPQN = w.analog_in_ppqn;
	midiEngine.midiFollowKitRootNote = w.follow_root_note;
	midiEngine.midiFollowDisplayParam = w.follow_display_param;
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::DrumRandomizer, w.drum_randomizer);
}

/// @brief The state every driven reset starts from: every field off the value its own reset writes.
inline constexpr ResetWitness kPerturbed{
    /*midi_thru=*/true,                                                        // resetSettings writes false
    /*analog_in_ppqn=*/99,                                                     // ...24
    /*follow_root_note=*/99,                                                   // Reset MIDI Follow writes 36
    /*follow_display_param=*/true,                                             // ...false
    /*drum_randomizer=*/static_cast<uint32_t>(RuntimeFeatureStateToggle::Off), // ...On
};

/// @brief The globals the confirmation window's drawing reads, pinned to their defaults: the language, the menu
///        highlighting the label's x and the inversion follow, and rounded corners.
inline void pin_panel_globals() {
	deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
	FlashStorage::accessibilityMenuHighlighting = MenuHighlighting::FULL_INVERSION;
	deluge::hid::display::oled_canvas::Canvas::menuHighlightingInverts = true;
	deluge::hid::display::oled_canvas::Canvas::roundedCornersEnabled = true;
}

} // namespace deluge::ui::scenes::spec::reset
