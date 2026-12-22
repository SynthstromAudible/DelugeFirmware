#pragma once

/// @file
/// @brief Where a readout of the song goes: onto the screen of the scene on top when that scene draws it, else into a
///        popup. The engines raise `TempoShown` and `ScaleShown`; the host asks this, and keeps what a transposing
///        note last showed.

#include "ui/shell/scene.h"

import std.compat;

namespace deluge::ui::scenes::services {

/// @brief Where a readout shows.
enum class ReadoutPlace : uint8_t {
	Screen, ///< the scene on top draws it as it stands: it needs a redraw, no popup
	Popup,  ///< a popup shows it
};

/// @brief What the host knows that the scenes do not.
struct ReadoutHost {
	bool root_current;    ///< no UI is open over the root view
	bool permanent_popup; ///< a status screen that looks like a popup (a stem export's) is up
};

/// @brief Where @p what shows: on the screen of @p top when no UI is over the root view, @p top draws the readout and
///        no permanent popup is up; else in a popup.
/// @param top The input-frontmost scene.
/// @param what The readout.
/// @param host The host's facts.
[[nodiscard]] ReadoutPlace place_of(const shell::Scene& top, shell::SongReadout what, const ReadoutHost& host);

/// @brief The tempo popup's text around @p number (the tempo as the host formats it).
[[nodiscard]] std::string tempo_popup_text(std::string_view number);

/// @brief The root note a song screen last showed, which a transposing MIDI note compares the song's with so that one
///        key is shown once.
class KeyShown {
public:
	/// @brief Whether @p root is not the one last shown; when it is not, it becomes the one.
	/// @param root The song's root note now.
	[[nodiscard]] bool take(int16_t root) {
		if (root == last_) {
			return false;
		}
		last_ = root;
		return true;
	}
	/// @brief Forget what was shown: the next root, whatever it is, but 0, is new.
	void forget() { last_ = 0; }

private:
	int16_t last_ = 0; ///< the root note last shown
};

} // namespace deluge::ui::scenes::services
