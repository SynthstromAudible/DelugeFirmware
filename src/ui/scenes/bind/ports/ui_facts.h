#pragma once

/// @file
/// @brief What a scene reads of the UI around it: audition, popups, the performance view's mode, the battery and the
///        firmware version.

#include "project/owner_plugin.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief The performance view's editing mode.
enum class PerformanceEditing : uint8_t {
	Disabled = 0, ///< not editing: the view's pads play its FX columns
	Value = 1,    ///< editing the columns' values
	Param = 2,    ///< editing which param each column holds
};

/// @brief How the power supervisor judges the battery, with hysteresis between the levels.
enum class BatteryLevel : uint8_t {
	Low,     ///< running down: the battery LED blinks, faster the lower it gets
	Ok,      ///< on battery: the battery LED is lit
	Charged, ///< full, or on external power: the battery LED is out
};

/// @brief The UI's live facts around a scene, answered by the host.
class UiFacts {
public:
	virtual ~UiFacts() = default;
	/// @brief Whether a note is being auditioned.
	[[nodiscard]] virtual bool auditioning() const = 0;
	/// @brief Whether a popup or notification is up.
	[[nodiscard]] virtual bool popup_showing() const = 0;
	/// @brief Whether the pad at (@p x, @p y) is down on the matrix and no UI is open over the root view: a pad whose
	///        release will reach the root, whatever routed its press.
	[[nodiscard]] virtual bool root_pad_held(uint8_t x, uint8_t y) const = 0;
	/// @brief Whether no UI is open over the root view: the root is the current UI.
	[[nodiscard]] virtual bool root_current() const = 0;
	/// @brief Whether the UI's mode is one the mod buttons are offered in: none, or one a hold of the root view's own
	///        that leaves them live (`View::modButtonUIModeInRange`). A song swapped in by a load, a record count-in
	///        and a stem export are none of them.
	[[nodiscard]] virtual bool mod_buttons_in_range() const = 0;
	/// @brief The performance view's editing mode, which the performance-editing page's cursor starts on.
	[[nodiscard]] virtual PerformanceEditing performance_editing_mode() const = 0;
	/// @brief The battery's voltage as the ADC last reported it, which the settings page's battery item shows.
	/// @return Millivolts; 0 when nothing has been read yet.
	[[nodiscard]] virtual int32_t battery_millivolts() const = 0;
	/// @brief The battery's level, which the battery LED shows.
	[[nodiscard]] virtual BatteryLevel battery_level() const = 0;
	/// @brief The firmware version the settings page shows.
	/// @return A view over a string with static storage: it stays valid for the life of the program and answers the
	///         same data on every call.
	[[nodiscard]] virtual std::string_view firmware_version() const = 0;
	/// @brief Whether no UI mode is on (`UI_MODE_NONE`): no hold, audition or animation of the root's.
	[[nodiscard]] virtual bool ui_mode_none() const = 0;
	/// @brief Whether the UI's modes are within the menu's shortcut pads' (`SoundEditor::potentialShortcutPadAction`):
	///        none, an audition, or AFFECT_ENTIRE held in the sound editor.
	[[nodiscard]] virtual bool in_shortcut_pad_modes() const = 0;
	/// @brief Whether SHIFT is held now, as the press arrives.
	[[nodiscard]] virtual bool shift_held() const = 0;
	/// @brief The param the automation view shows: the song's over the arrangement, the current clip's otherwise.
	/// @return None when that owner has none selected, or there is no song or clip.
	[[nodiscard]] virtual std::optional<project::PluginParam> automation_selected_param() const = 0;
	/// @name What the firmware version page's diagnostic pads show
	/// @{
	/// @brief The SRAM's size in bytes.
	[[nodiscard]] virtual int64_t sram_bytes() const = 0;
	/// @brief How many voices and audio streams sound now.
	[[nodiscard]] virtual int32_t voices_sounding() const = 0;
	/// @brief The PIC's firmware version, as it reported it at boot.
	[[nodiscard]] virtual int32_t pic_firmware_version() const = 0;
	/// @}
};

} // namespace deluge::ui::scenes::bind
