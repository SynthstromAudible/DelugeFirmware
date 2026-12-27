#pragma once

/// @file
/// @brief The menu opened over a chosen legacy root UI through the real shortcut entry, and the legacy Shift
///        state the examples that do so hold for their length.
///
/// Shared by `pad_forward_spec.cpp` and `automation_retarget_spec.cpp`. Pair each with `GlobalGuestGuard` and
/// `UiStackGuard` (`global_guest_menu.h`): the entry opens the menu on the singleton guest and puts the guest on
/// legacy's UI stack.

#include "gui/ui/root_ui.h"
#include "gui/ui/shell_root_view.h"
#include "model/clip/instrument_clip.h"
#include "ports/view.h"
#include "support/board_input.h"
#include "ui/scenes/automation/automation_scene.h" // IWYU pragma: keep — defines AutomationScene, whose members the helpers reach through the root scene
#include "ui/scenes/keyboard/keyboard_scene.h" // IWYU pragma: keep — defines KeyboardScene, whose members the helpers reach through the root scene
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "util/menu_entry.h" // openMenuAtShortcut

#include <cstdint>

/// @name Legacy's shift state, reached by bare `extern`: `Buttons::isShiftButtonPressed` reads these
///       (`hid/buttons.cpp`) and the header does not export them.
/// @{
namespace Buttons {
extern bool shiftCurrentlyPressed;
extern bool shiftCurrentlyStuck;
} // namespace Buttons
/// @}

namespace deluge::ui::scenes::spec {

/// @brief Hold Shift for an example, on legacy's side and in the shell's lowering, and let go however it ends.
struct ShiftHeld {
	BoardShift board;
	ShiftHeld() { Buttons::shiftCurrentlyPressed = true; }
	~ShiftHeld() {
		Buttons::shiftCurrentlyPressed = false;
		Buttons::shiftCurrentlyStuck = false;
	}
	ShiftHeld(const ShiftHeld&) = delete;
	ShiftHeld& operator=(const ShiftHeld&) = delete;
};

/// @brief Open the menu over @p root at the sound shortcut (@p x, @p y) -- the page that lists the shortcut's
///        param, focused on it, as `SoundEditor::setup` lands one.
///
/// The application's node numbering is put back first: `open_menu_on_global_guest` numbers `root_song` alone, and the
/// shortcut entry refuses a node numbered 0.
inline bool open_shortcut_over(deluge::ports::view::RootKind root, InstrumentClip* clip, int32_t x, int32_t y) {
	(void)menu::assign_node_ids(menu::nodes::kAllRoots);
	seat_root(root);
	// A hosted root's scene opens with the view, as `change_root` opens it: the menu's input goes to it beneath.
	if (root == root_kind::kKeyboard) {
		(void)deluge::gui::ui::shellRootView.open(root);
	}
	if (root == root_kind::kAutomation) {
		// The clip has been in the view on this output type before, so the param the caller selected stands as the
		// view opens (a changed output type clears it, `AutomationView::initializeView` on main).
		clip->lastSelectedOutputType = clip->output->type;
		(void)deluge::gui::ui::shellRootView.open(root);
	}
	return deluge::gui::ui::openMenuAtShortcut(clip, x, y, false, false, false, false);
}

/// @brief `open_shortcut_over` with the automation view as the root.
inline bool open_shortcut_over_automation(InstrumentClip* clip, int32_t x, int32_t y) {
	return open_shortcut_over(deluge::ui::scenes::root_kind::kAutomation, clip, x, y);
}

} // namespace deluge::ui::scenes::spec
