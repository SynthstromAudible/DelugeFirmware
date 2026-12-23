#pragma once
import std.compat;

/// @file
/// @brief What the performance view leaves to the session or arranger beneath it, and the roots it leaves for: whether
///        the sidebar is the view's, the SESSION button's arrangement recording, and the transitions out (each applied
///        after the scene's turn, so the scene lets its presses go first). The session's or arranger's scene draws and
///        takes the sidebar and the select and vertical turns itself.

namespace deluge::ui::scenes::bind {

/// @brief The VU meter's two levels, raw envelope levels as `widgets::grid::vu_meter` takes them.
struct VuLevels {
	float left = 0;
	float right = 0;
};

class PerformanceRoot {
public:
	virtual ~PerformanceRoot() = default;
	/// @brief Whether the song came from the arranger, which then lies beneath the view; otherwise the session does.
	[[nodiscard]] virtual bool over_arranger() const = 0;
	/// @brief Whether the sidebar's pads are the view's now: not under the VU meter, which takes them, and not under a
	///        menu, which hands every pad on.
	[[nodiscard]] virtual bool sidebar_taken() const = 0;
	/// @brief The VU meter's levels now while it takes the arranger's sidebar beneath the view, which the view draws
	///        there; none otherwise.
	[[nodiscard]] virtual std::optional<VuLevels> arranger_vu_meter() const = 0;
	/// @brief Whether a press of sidebar pad (@p x, @p y) leaves the performance view (the session grid's green and
	///        blue pads, while the sidebar is the view's).
	[[nodiscard]] virtual bool sidebar_pad_leaves(uint8_t x, uint8_t y) const = 0;
	/// @brief The session the root, the press of the grid's mode pad (@p x, @p y) that left for it handed on to it.
	virtual void to_session_with_pad(uint8_t x, uint8_t y, bool on) = 0;
	/// @brief The SESSION button: with RECORD held, arrangement recording starts; released, it ends, unless the press
	///        was used or a grid pad is held (@p grid_pad_held).
	virtual void session_button(bool on, bool record_held, bool grid_pad_held) = 0;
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
	/// @brief The view's focus came back: the song's params affect the whole song, the knobs focus on the song, and
	///        the LEDs the view does not own go off.
	virtual void focus_regained() = 0;
	/// @brief A frame while the view takes input: the compressor's LEDs and the VU meter beneath it.
	virtual void frame() = 0;
	/// @brief Whether gold knob @p which is the stutter's knob now (mod 6's upper knob).
	[[nodiscard]] virtual bool stutter_knob(uint8_t which) const = 0;
};

} // namespace deluge::ui::scenes::bind
