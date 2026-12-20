/// @file
/// @brief The menu entry's pure decisions (`services/menu_entry.h`).

#include "ui/scenes/services/menu_entry.h"

#include "project/device_settings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/shortcut_overlay.h"
#include "ui/scenes/menu/shortcuts.h"

import std;
import deluge.ui.gfx.color;

namespace deluge::ui::scenes::services {

ShortcutPress shortcut_press(const ShortcutPressFacts& f) {
	// A release, a sidebar pad, and with SHIFT the automation view's interpolation and pad-selection pads: not
	// shortcuts (main's `ignoreAction` and its first return).
	if (!f.on || f.x >= 16 || (f.shift && f.root_keeps_pad)) {
		return ShortcutPress::NotTaken;
	}
	switch (f.gate) {
	case ShortcutGate::Forward:
		return ShortcutPress::NotTaken;
	case ShortcutGate::Swallow:
		return ShortcutPress::Swallowed;
	case ShortcutGate::Shift:
	case ShortcutGate::Audition:
		break;
	}
	// `editingNothing()`: a kit with neither affect-entire nor a selected row has no table, so no item.
	if (!f.has_clip || f.editing_nothing) {
		return ShortcutPress::Swallowed;
	}
	if (f.coming_soon) {
		return ShortcutPress::ComingSoon;
	}
	// With the menu current over the automation view only a parameter's shortcut is taken; any other pad is swallowed
	// before the sequence-direction arm.
	if (f.has_pad_node && f.menu_over_automation && !f.pad_is_automation_item) {
		return ShortcutPress::Swallowed;
	}
	// `[audition pad] + [sequence direction pad]`: main's `getNumNoteRowsAuditioning()` counts the clip view's audition
	// pads, none under another root.
	if (f.instrument_clip && f.pad_is_sequence_direction && f.horizontal_menus && f.instrument_clip_root
	    && f.auditioned_rows == 1) {
		return ShortcutPress::NoteRowEditorOnPlayDirection;
	}
	return ShortcutPress::OpenAtShortcut;
}

OpenPlan MenuEntry::plan_open(const menu::MenuContext& ctx, OpenRequest req) {
	// `MenuContext::resolved` holds `setup()`'s two outright refusals: a kit whose selected sound drum has no note row,
	// and a kit with neither affect-entire nor a selected drum. Both come before the undo-log wipe.
	OpenPlan plan{.refused = !ctx.resolved, .root = ctx.root};
	if (plan.refused) {
		return plan;
	}
	if (req.note == NoteOpen::NoteEditor || req.note == NoteOpen::NoteEditorFromUiMode) {
		plan.root = menu::MenuContext::Root::NoteEditor;
	}
	else if (req.note == NoteOpen::NoteRowEditor) {
		plan.root = menu::MenuContext::Root::NoteRowEditor;
	}
	// `SoundEditor::setup` wipes the undo log only when given no item and a clip, which a named note root is not; the
	// note editor inferred from the UI mode is `setup(clip)` with no item, so it wipes.
	const bool named_note_root = req.note == NoteOpen::NoteEditor || req.note == NoteOpen::NoteRowEditor;
	plan.wipe_undo = req.node == OpenNode::ContextRoot && req.has_clip && !named_note_root;
	// Only the two named roots' callers clear a kit's affect-entire after the open.
	plan.clear_kit_affect_entire = named_note_root && ctx.affect_entire;
	return plan;
}

ShortcutOverview shortcut_overview(const menu::MenuContext& ctx, bool kit_global_fx_latch) {
	ShortcutOverview out{};
	if (!ctx.resolved && !ctx.is_drum) {
		return out; // `editingNothing()`: every pad black
	}
	const bool ask_relevance = ctx.root == menu::MenuContext::Root::Sound || ctx.root == menu::MenuContext::Root::Drum
	                           || ctx.root == menu::MenuContext::Root::KitGlobalFx;
	menu::MenuContext asked = ctx;
	asked.is_kit_global_fx = ctx.is_kit && kit_global_fx_latch;
	const project::ShortcutsVersion version = menu::shortcuts_version(asked);
	constexpr uint8_t kRows = std::tuple_size_v<ShortcutOverview>;
	constexpr uint8_t kCols = std::tuple_size_v<ShortcutOverview::value_type>;
	for (uint8_t y = 0; y < kRows; ++y) {
		for (uint8_t x = 0; x < kCols; ++x) {
			out[y][x] = menu::shortcut_colour(asked, version, x, y, ask_relevance);
		}
	}
	return out;
}

} // namespace deluge::ui::scenes::services
