#pragma once
#include <array>
#include <cstdint>

/// @file
/// @brief What the performance view leaves to the session or arranger view beneath it, and the roots it leaves for:
///        their sidebar, their select and vertical turns, the SESSION button's arrangement recording, and the
///        transitions out (each applied after the scene's turn, so the scene lets its presses go first).

namespace deluge::ui::scenes::bind {

/// @brief One sidebar pad's colour.
struct SidebarColour {
	uint8_t r = 0;
	uint8_t g = 0;
	uint8_t b = 0;
};

/// @brief The sidebar's two columns, `[column][row]`, row 0 at the bottom.
using SidebarImage = std::array<std::array<SidebarColour, 8>, 2>;

class PerformanceRoot {
public:
	virtual ~PerformanceRoot() = default;
	/// @brief The session's or the arranger's sidebar, as it draws it under the performance view.
	virtual void render_sidebar(SidebarImage& out) = 0;
	/// @brief Whether a press of sidebar pad (@p x, @p y) leaves the performance view (the session grid's green and
	/// blue
	///        pads, while the sidebar is the view's: no VU meter over it, no menu over the view).
	[[nodiscard]] virtual bool sidebar_pad_leaves(uint8_t x, uint8_t y) const = 0;
	/// @brief A sidebar pad, as the session or arranger takes it.
	virtual void sidebar_pad(uint8_t x, uint8_t y, bool on) = 0;
	/// @brief The select encoder, the session's or the arranger's when no value is being edited.
	virtual void select_turn(int8_t offset) = 0;
	/// @brief The vertical encoder, the session's or the arranger's.
	virtual void vertical_turn(int8_t offset) = 0;
	/// @brief The SESSION button: with RECORD held, arrangement recording starts; released, it ends.
	virtual void session_button(bool on, bool record_held) = 0;
	/// @brief Y_ENC: the song's root note and scale on the display.
	virtual void show_root_note_and_scale() = 0;
	/// @brief Whether CLIP may leave now (no UI mode but a stutter, no arrangement recording).
	[[nodiscard]] virtual bool clip_may_leave() const = 0;
	/// @brief CLIP: the current clip's view, from the session (nothing from the arranger).
	virtual void to_view_for_clip() = 0;
	/// @brief KEYBOARD: back to the automation view, the arranger or the session, whichever the song came from.
	virtual void leave() = 0;
	/// @brief The layout chords' end of SAVE's or LOAD's hold where the host runs it (legacy's
	///        `exitUIMode(UI_MODE_HOLDING_SAVE_BUTTON)` / `(UI_MODE_HOLDING_LOAD_BUTTON)`), so the button's release
	///        opens no song saver or loader.
	virtual void end_save_load_hold() = 0;
	/// @brief Whether SAVE's hold is on where the host runs it (`UI_MODE_HOLDING_SAVE_BUTTON`), which the layout's
	///        save chord tests as legacy's did.
	[[nodiscard]] virtual bool holding_save() const = 0;
	/// @brief Whether LOAD's hold is on where the host runs it (`UI_MODE_HOLDING_LOAD_BUTTON`).
	[[nodiscard]] virtual bool holding_load() const = 0;
	/// @brief SELECT: the song's menu with the performance FX, or a refusal while recording to the arrangement.
	virtual void open_menu() = 0;
};

} // namespace deluge::ui::scenes::bind
