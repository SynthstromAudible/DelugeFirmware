#pragma once

/// @file
/// @brief What played automation moved, shown by the host.

namespace deluge::ui::scenes::bind {

/// @brief Shows what played automation moved: the automation editor's screen, the knobs' indicators and the sound
///        menu's value.
class PlayedAutomation {
public:
	virtual ~PlayedAutomation() = default;
	/// @brief Whether the sound menu is open: a change to the menu owner's params counts only while it is.
	[[nodiscard]] virtual bool sound_menu_open() const = 0;
	/// @brief Show the moved values: in the automation editor its screen; elsewhere the knobs' indicators, when
	///        @p mod_levels; and the open menu's value in either.
	/// @param mod_levels Whether a change moved the knobs' levels.
	virtual void show(bool mod_levels) = 0;
};

} // namespace deluge::ui::scenes::bind
