#pragma once

/// @file
/// @brief `KnobPresentation` -- the port `ModKnobs`' gestures show through.

#include "base/notify/notice_queue.h"
#include "ui/scenes/overlay/param_popup_scene.h"
#include "ui/scenes/services/mod_target.h"

import std.compat;
import deluge.ui.l10n.id;
import deluge.instruments.classic.patch;

namespace deluge::ui::scenes::services {

/// @brief What a gold-knob gesture shows, and where.
///
/// `ModKnobs` decides; a presentation draws. The menu shell draws through its scene stack and frame
/// (`GuestKnobPresentation`); the root views through the legacy display and LEDs (`ports/root_knobs`), their words
/// through the notice queue.
class KnobPresentation {
public:
	/// @brief The most gold knobs a presentation keeps state for: the Deluge's two
	/// (`origin/main:src/deluge/hid/encoders.h` `mod0`/`mod1`: 0
	///        the lower, 1 the upper). `ModKnobs` refuses a board with more slots than this.
	static constexpr int32_t kKnobCount = 2;

	virtual ~KnobPresentation() = default;

	/// @brief Bring the knobs' focus up to date for a gesture about to be shown here.
	/// @return False when the focus points at nothing (a song swap's leftovers): the gesture is taken and does nothing.
	virtual bool begin_gesture() { return true; }

	/// @brief Should this turn show no value popup? Asked once per turn, before the write.
	/// @param turn The turn, with `new_knob_pos` set.
	/// @return True to show nothing. A presentation may draw its own display here (performance view's).
	virtual bool suppress_value_popup(const ModTurn& turn) = 0;

	/// @brief Show the value popup for @p turn.
	/// @param turn    The turn, with `new_knob_pos` set.
	/// @param source1 The cable's bottom source, or `PatchSource::None`.
	/// @param source2 The cable's top source, or `PatchSource::None`.
	/// @param context What the popup reads of the owner.
	/// @param now_ms  The gesture's clock.
	virtual void show_value_popup(const ModTurn& turn, deluge::instruments::classic::patch::PatchSource source1,
	                              deluge::instruments::classic::patch::PatchSource source2,
	                              const overlay::PopupContext& context, uint32_t now_ms) = 0;

	/// @brief A turn wrote a value (`View::refreshKnobOwner`'s moment).
	virtual void value_written() = 0;

	/// @brief A push may have moved the knobs to other params: re-level both indicators.
	/// @note A presentation may re-tell `ModKnobs` its song and view state from here (the root's does, through
	///       `View::setKnobIndicatorLevels`), so `ModKnobs::push` calls this last and reads nothing after it.
	virtual void indicators_changed() = 0;
	/// @brief A mod button changed the knobs' mode or owner state: re-level the indicators and the mod LEDs.
	/// @note As `indicators_changed`: `ModKnobs::section_button` calls this last and reads nothing after it.
	virtual void mode_changed() = 0;
	/// @brief A mod button press outside a clip minder, in range: the VU sidebar redraws if it is showing.
	virtual void vu_sidebar_changed() = 0;
	/// @brief A turn changed the sound's note tails: the pads repaint.
	virtual void note_tails_changed() = 0;

	// What the gestures say, through the notice queue unless a presentation shows it its own way.

	/// @brief A one-line popup (a push's, a mod button's), up until something removes it.
	/// @param text What it says.
	virtual void popup_text(std::string_view text) { (void)base::notify::notice_popup(text, 0, true); }
	/// @brief A short notice (a push's setting change).
	/// @param text What it says.
	virtual void notice_text(std::string_view text) { base::notify::notice_text(text); }
	/// @brief A turn moved a knob on a setting (the song compressor's): its name and new value.
	/// @param title The setting's name.
	/// @param value Its value, in its units.
	virtual void notification(std::string_view title, std::string_view value) {
		base::notify::notice_notification(title, value);
	}
	/// @brief A localised popup (automation deleted).
	/// @param string The string to show.
	virtual void popup(deluge::ui::l10n::TextId string) { base::notify::notice_string(std::to_underlying(string)); }
	/// @brief End any popup a mod button or push left up.
	virtual void cancel_popup() { base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup); }
};

} // namespace deluge::ui::scenes::services
