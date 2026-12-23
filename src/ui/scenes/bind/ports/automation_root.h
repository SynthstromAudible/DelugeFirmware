#pragma once

/// @file
/// @brief The host's half of the automation view's steps (`AutomationScene`'s `root_*`): the model writes its opening
///        makes, the state the host still keeps for its focus, a drum randomize's walk, the knobs' routes, and the
///        arranger's audition of an empty arrangement row.

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief What the automation view's steps ask of the host.
class AutomationRoot {
public:
	virtual ~AutomationRoot() = default;

	/// @brief The view opens on the current clip (`main`'s `initializeView`), not from the arrangement
	///        (@p from_arrangement): the clip remembers the view as its own, a selection the clip's type change left
	///        invalid is cleared, and a kit's affect-entire follows the param selected. An audition press the arranger
	///        took before the view was left is dropped either way.
	virtual void opening(bool from_arrangement) = 0;
	/// @brief Its focus came back (`main`'s `focusRegained`): the knobs on the song or the clip, the LEDs the view does
	///        not own out, a cable no longer held cleared from the selection.
	virtual void focus() = 0;
	/// @brief A frame: a drum randomize's walk under an instrument clip.
	/// @return Whether a song is loaded, the frame's tick squares drawn only then.
	virtual bool frame() = 0;
	/// @brief Gold knob @p which turned by @p offset in the param editor: the turn as the root's, which writes its
	/// lane.
	/// @return Whether the root took it.
	virtual bool param_knob_turned(int32_t which, int32_t offset) = 0;
	/// @brief Gold knob @p which pushed (@p on) or let go: off the param editor, LEARN's press copies the knob's
	///        automation (with SHIFT, pastes it); handed on from a UI over the view, the push goes to the root.
	/// @return Whether LEARN took the press.
	virtual bool knob_pushed(uint8_t which, bool on) = 0;
	/// @brief The arrangement overview's audition pad on row @p y pressed (@p velocity) or let go: on a row with no
	///        track, the arranger's, which makes a track there and holds it while the pad is down; its release follows
	///        the press. A press counts only while the overview takes it (@p overview_idle: not arming a learn).
	/// @return Whether the arranger took it.
	virtual bool audition_pad(int32_t y, int32_t velocity, bool overview_idle) = 0;
};

} // namespace deluge::ui::scenes::bind
