#pragma once

/// @file
/// @brief The menu entry's decisions as pure functions: what a main pad offered to the menu's shortcuts does
///        (`menuShortcutPadAction`), and the SHIFT overview's colours (`clipShortcutsOverviewColours`).

#include "ui/scenes/menu/context.h"

import std;
import deluge.ui.gfx.color;

namespace deluge::ui::scenes::services {

/// @brief Which shortcut mode the press is in, as the host's UI mode says (`ShortcutPadGate`, value for value).
enum class ShortcutGate : uint8_t {
	Forward,  ///< not a shortcut press: the view keeps it
	Swallow,  ///< outside the two shortcut modes: taken, and nothing happens
	Shift,    ///< SHIFT held
	Audition, ///< an audition held over the instrument clip view
};

/// @brief What the press does.
enum class ShortcutPress : uint8_t {
	NotTaken,                     ///< the view keeps it
	Swallowed,                    ///< taken, nothing happens
	ComingSoon,                   ///< the "coming soon" popup
	NoteRowEditorOnPlayDirection, ///< audition + play direction: the note-row editor on PLAY DIRECTION
	OpenAtShortcut,               ///< the menu opens (or re-roots) where the pad's shortcut lands
};

/// @brief What the host knows about the press.
struct ShortcutPressFacts {
	bool on = false;
	uint8_t x = 0;
	uint8_t y = 0;
	bool shift = false;
	bool root_keeps_pad = false; ///< SHIFT + this pad is the root's own (the automation view's toggles)
	ShortcutGate gate = ShortcutGate::Forward;
	bool has_clip = false;
	bool editing_nothing = false;      ///< a kit with neither affect-entire nor a selected row
	bool coming_soon = false;          ///< the pad's shortcut is one main says is coming
	bool has_pad_node = false;         ///< the pad has a shortcut node
	bool menu_over_automation = false; ///< the menu is current over the automation view
	bool pad_is_automation_item = false;
	bool pad_is_sequence_direction = false;
	bool instrument_clip = false;
	bool horizontal_menus = false;     ///< the horizontal-menus feature setting is on
	bool instrument_clip_root = false; ///< the root view is the instrument clip view
	int32_t auditioned_rows = 0;       ///< the clip view's audition pads held
};

/// @brief `menuShortcutPadAction`'s decision for the press @p f.
[[nodiscard]] ShortcutPress shortcut_press(const ShortcutPressFacts& f);

/// @brief The overview's colours, [y][x].
using ShortcutOverview = std::array<std::array<gfx::Color, 16>, 8>;

/// @brief Each main pad the colour of the shortcut it opens under @p ctx; black when the editor edits nothing.
/// @param kit_global_fx_latch Whether the menu edits the kit's own effects (the latch), which picks what is asked:
///                            the clip's affect-entire picks the table, as main's items ask `editingKitAffectEntire()`.
[[nodiscard]] ShortcutOverview shortcut_overview(const menu::MenuContext& ctx, bool kit_global_fx_latch);

/// @brief The node an open names (the host's `MenuNode`, value for value).
enum class OpenNode : uint8_t {
	ContextRoot,      ///< whatever root the context resolved
	Osc0FileSelector, ///< source 0's file selector
	Osc0Recorder,     ///< source 0's recorder
	Dx,               ///< the DX7 menu
	DxParam,          ///< the DX7 parameter page
};

/// @brief The note family's root, if the open names one (the host's `NoteMode`, value for value).
enum class NoteOpen : uint8_t {
	None,                 ///< the root the context resolved
	NoteEditor,           ///< named, as `enterNoteEditor` names `noteEditorRootMenu`
	NoteRowEditor,        ///< named, as `enterNoteRowEditor` names its root
	NoteEditorFromUiMode, ///< inferred by `setup(clip)` under `UI_MODE_NOTES_PRESSED`, with no item named
};

/// @brief An open's request.
struct OpenRequest {
	OpenNode node = OpenNode::ContextRoot;
	NoteOpen note = NoteOpen::None;
	bool has_clip = false; ///< the open edits a clip (`setup(clip, ...)`'s clip is not null)
};

/// @brief What an open does before the menu shows.
struct OpenPlan {
	bool refused = false; ///< `setup()`'s refusals, ahead of every side effect: nothing opens
	menu::MenuContext::Root root = menu::MenuContext::Root::Sound; ///< the root the menu opens on
	bool wipe_undo = false;                                        ///< `setup()` given no item wipes the undo log
	bool clear_kit_affect_entire = false; ///< a named note root clears the kit's affect-entire after the open
};

/// @brief The menu entry's state and its open decisions: the kit global-FX latch (`menuKitGlobalFx`) and what an open
///        does before the menu shows (`openMenu`'s refusal, note root, undo wipe and affect-entire clear).
///
/// The latch says whether the menu edits a kit's own effects. Main's items ask `editingKitAffectEntire()`, which
/// `setupKitGlobalFXMenu` sets: an open site's own write, a press offered to the shortcuts with the editor closed, and
/// the menu's reentry under SHIFT each write it, and it outlives the opens.
class MenuEntry {
public:
	[[nodiscard]] bool kit_global_fx() const { return latch_; }
	void set_kit_global_fx(bool latched) { latch_ = latched; }
	void clear_kit_global_fx() { latch_ = false; }
	/// @brief An open site's own write: ORs @p on in, and stays should the open refuse.
	void latch_kit_global_fx(bool on) { latch_ = latch_ || on; }
	/// @brief A press offered to the shortcuts with the editor closed: the latch is the clip's affect-entire now.
	void rewrite_on_press(bool kit_affect_entire_now) { latch_ = kit_affect_entire_now; }
	/// @brief The menu reopened under SHIFT with the kit's affect-entire on and no audition: the latch goes on.
	void latch_on_reentry(bool kit_affect_entire_now, bool shift, bool auditioning) {
		latch_ = latch_ || (kit_affect_entire_now && shift && !auditioning);
	}
	/// @brief What opening @p req over the resolved @p ctx does.
	[[nodiscard]] static OpenPlan plan_open(const menu::MenuContext& ctx, OpenRequest req);

private:
	bool latch_ = false;
};

} // namespace deluge::ui::scenes::services
