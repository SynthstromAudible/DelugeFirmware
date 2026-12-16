#pragma once
/// @file
/// @brief What the AFFECT ENTIRE, CLIP and SESSION LEDs show besides where the knobs point.

namespace deluge::ui::scenes::bind {

/// @brief SESSION's LED with the knobs on the song.
enum class SessionLed {
	Untouched, ///< a root that is neither session nor arranger leaves it as it is
	On,        ///< session view
	Blink,     ///< the arranger
	FastBlink, ///< the arrangement records
};

/// @brief The root view's answers for the three view LEDs: one for the knobs on the song and one for the knobs on a
///        clip, as main's `View::setModLedStates` (`origin/main:src/deluge/gui/views/view.cpp`) chooses between them.
struct ViewLedFacts {
	/// AFFECT ENTIRE with the knobs on the song: the root's own.
	bool song_affect_entire = false;
	/// AFFECT ENTIRE with the knobs on a clip: an instrument clip's own, always for an audio clip; in the velocity
	/// editor a kit's fold.
	bool clip_affect_entire = false;
	/// CLIP blinks with the knobs on the song: the automation view, or the arranger's automation.
	bool clip_blinks_on_song = false;
	/// CLIP blinks with the knobs on a clip: the clip shows automation (a session's held clip, the arranger's held
	/// row's clip, the keyboard's clip, or the automation view).
	bool clip_shows_automation = false;
	/// SESSION with the knobs on the song.
	SessionLed session = SessionLed::Untouched;
};

/// @brief The view LEDs' facts, asked on every frame the LEDs compose.
class ViewLeds {
public:
	virtual ~ViewLeds() = default;
	/// @return The root view's answers now.
	[[nodiscard]] virtual ViewLedFacts facts() const = 0;
};

} // namespace deluge::ui::scenes::bind
