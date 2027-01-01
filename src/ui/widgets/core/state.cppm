export module deluge.ui.widgets.core.state;
import std.compat;

export namespace deluge::ui::widgets::core {

// POD state the scene owns and passes by reference.
/// State a scrolling list widget owns.
struct ListState {
	int16_t cursor = 0, scroll = 0, rows_last = 0;
	/// Explicit edit mode, for a widget (e.g. text entry) that needs one.
	///
	/// @note Read by no widget yet: reserved so the scene state a menu owns does not change shape
	///       when the first such widget lands. `list` itself has no edit mode -- a turn moves the
	///       cursor and a select press reports `entered`, with no third state between them.
	bool editing = false;
	/// Draw no row as selected and leave the cursor where it is: the turn belongs to something else on the row (the
	/// note-range picker's edge editing, `MultiRange::drawPixelsForOled`'s `selectedOption = -1`).
	bool hide_cursor = false;
	/// Leave the cursor where it is this frame, still drawn: a turn that something else took (a range insert) or
	/// that legacy refuses (the note-range picker's turns while a popup is up).
	bool freeze_cursor = false;
	/// Keep the window where `scroll` has it, moving it only as far as the cursor needs to stay in view, instead of
	/// keeping the cursor near the middle: a list that owns its scroll the way legacy's `MultiRange::currentScroll`
	/// does. A negative `scroll` puts the cursor on the window's last row.
	bool keep_scroll = false;
};
/// State a horizontal columns/tab widget owns: which column has focus and which page is shown.
struct ColumnsState {
	int8_t focused = 0;
	uint8_t page = 0;
};
/// State a scrolling text label owns.
struct ScrollText {
	int16_t offset = 0;
	int8_t dir = 1;
	uint32_t next_step_ms = 0;
	// Change-detection keys: scroll_text (ui/widgets/oled/scroll_text.cppm) compares these against the
	// current string's pixel width and the current rect's width on every call, and re-runs the
	// reset sequence (offset 0, dir +1, the first kScrollTime pause armed) whenever either
	// differs, instead of carrying stale scroll state into now-different content.
	//
	// Kept last, after offset/dir/next_step_ms, so any positional/aggregate initialization of
	// {offset, dir, next_step_ms} elsewhere is unaffected.
	uint16_t text_w_last = 0;
	uint16_t rect_w_last = 0;
};
/// State for a single free-running blink cycle.
struct Blink {
	uint16_t period_ms = 500;
	/// Read by the free-running blinkers (`ui/widgets/oled/values.cppm`'s `show_decimal`, and the `working`
	/// / status animations to come) as the phase *anchor*: the ms timestamp the current blink
	/// cycle was last restarted at, with the visible phase alternating every `period_ms` from
	/// there. Reproduces legacy's square wave (`OLED::setupBlink` / `performBlink`) as two words
	/// with no separate phase bit.
	///
	/// @note A widget that arms a Blink also owns its period_ms, so one Blink serves one blinker.
	uint32_t until_ms = 0;
	/// Whether a `restart_*` has run since the blink was reset to `Blink{}`.
	bool started = false;

	/// @brief Has a cursor-style blinker armed this blink yet? A reset blink has not.
	/// @return `started`.
	[[nodiscard]] constexpr bool armed() const { return started; }
	/// @brief Restart the phase lit at @p now_ms, for one `period_ms`.
	/// @param now_ms The clock now.
	constexpr void restart_lit(uint32_t now_ms) {
		started = true;
		until_ms = now_ms - period_ms;
	}
	/// @brief Restart the phase dark at @p now_ms, for one `period_ms`.
	/// @param now_ms The clock now.
	constexpr void restart_dark(uint32_t now_ms) {
		started = true;
		until_ms = now_ms;
	}
};
/// State for a press-and-hold gesture on one pad.
struct Hold {
	uint32_t down_ms = 0;
	bool held = false;
	uint8_t x = 0, y = 0;
	/// One-shot latch for `gesture()`'s `GestureEvent::Hold` (ui/widgets/grid/effects.cppm).
	///
	/// @note Appended last, after down_ms/held/x/y, so any positional initialization of
	///       {down_ms, held, x, y} elsewhere is unaffected.
	///
	/// Legacy never emits a discrete "held long enough" event on the pad path: the per-view FSMs
	/// either test the elapsed time once, at release (`origin/main:src/deluge/gui/views/session_view.cpp`,
	/// `origin/main:src/deluge/gui/views/arranger_view.cpp`), or arm a *one-shot* timer at press (qwerty_ui.cpp). The
	/// one-shot timer is itself the latch, and an immediate-mode component that is re-entered every tick has nowhere
	/// else to keep it: without this bit the deadline stays crossed and `Hold` would repeat on every frame for as long
	/// as the pad is down, which is exactly what a one-shot timer does not do.
	bool hold_reported = false;
};
/// Generic deadline. **Used by no widget**: every widget with motion asks
/// `RepaintGate::request_repaint_after` instead, which expresses the same deadline to the one
/// object that already collects them. Kept as a placeholder for a scene that needs a deadline of
/// its own; delete it if none appears.
struct Timer {
	uint32_t due_ms = 0;
	bool armed = false;
};
/// @brief The scroll and zoom a scene showing `oled::waveform` (`ui/widgets/oled/waveform.cppm`) keeps.
///
/// The widget draws the columns it is given; the scene uses this to choose which columns of the sample those are.
struct WaveformState {
	int32_t scroll_cols = 0;
	uint8_t zoom = 0;
};

} // namespace deluge::ui::widgets::core
