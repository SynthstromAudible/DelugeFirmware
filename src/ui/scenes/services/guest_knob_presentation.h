#pragma once

/// @file
/// @brief `GuestKnobPresentation` -- the menu shell's `KnobPresentation`: its scene stack, its frame and its notices.

#include "ui/scenes/overlay/param_popup_scene.h"
#include "ui/scenes/services/knob_presentation.h"

#include "ui/scenes/services/mod_target.h"

import std.compat;
import deluge.ui.l10n.id;
import deluge.instruments.classic.patch;
import deluge.ui.shell.scene;
import deluge.ui.shell.scene_stack;

namespace deluge::ui::scenes::services {

/// @brief The gold knobs as the menu shell shows them.
///
/// The value popup is a scene on the shell's stack; a redraw is an action in the `shell::Result` the gesture returns; a
/// popup or notice is a `deluge::base::notify` notice. The indicators, the mod LEDs and the VU sidebar are redeclared
/// every frame, so the hooks that ask for them do nothing here.
class GuestKnobPresentation final : public KnobPresentation {
public:
	/// @param popup  The value popup.
	/// @param stack  The scene stack the popup is pushed onto, whose top the same-param test reads and whose root view
	///               a turn that changes note tails asks whether it is a timeline.
	GuestKnobPresentation(overlay::ParamPopupScene& popup, deluge::ui::shell::SceneStack& stack)
	    : popup_(popup), stack_(stack) {}

	/// @name `KnobPresentation`
	/// @{
	/// @brief Is the menu on top focused on this very param (`View::modEncoderAction_existentParam`
	/// (`origin/main:src/deluge/gui/views/view.cpp`))?
	bool suppress_value_popup(const ModTurn& turn) override;
	/// @brief Hand the turn to the popup, push it if it is not stacked yet, and owe a repaint when it redrew.
	void show_value_popup(const ModTurn& turn, deluge::instruments::classic::patch::PatchSource source1,
	                      deluge::instruments::classic::patch::PatchSource source2,
	                      const overlay::PopupContext& context, uint32_t now_ms) override;
	void value_written() override {}
	/// @brief Nothing: `ModKnobs::leds` declares the levels again.
	void indicators_changed() override {}
	/// @brief Nothing, as `indicators_changed`.
	void mode_changed() override {}
	void vu_sidebar_changed() override {}
	/// @brief Repaint every pad of the shell's, and the root view's under the menu (which the legacy UI draws) when
	///        it is a timeline view.
	void note_tails_changed() override;
	/// @brief Ask the popup for its next frame (`ParamPopupScene::owe_frame`), for a show no `Result` carries.
	void owe_frame() { popup_.owe_frame(); }
	/// @brief A popup that stays until a mod button's release cancels it (`display->popupText`).
	void popup_text(std::string_view text) override;
	/// @brief A localised popup, as an action the frame shows on the main surface.
	void popup(deluge::ui::l10n::TextId string) override;
	/// @}

	/// @brief The actions the gestures since the last call owe, and forget them.
	[[nodiscard]] deluge::ui::shell::Result take_result();

private:
	overlay::ParamPopupScene& popup_;
	deluge::ui::shell::SceneStack& stack_;
	deluge::ui::shell::Result result_;
};

} // namespace deluge::ui::scenes::services
