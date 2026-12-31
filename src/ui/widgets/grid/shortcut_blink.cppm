module;
/// @file
/// @brief The shortcut blink's plan, counter and flash: which pads blink, when each step falls, and the flash a step
///        plays.
///
/// Ports `SoundEditor::blinkShortcut` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`). A blink is a pad flash the
/// control surface plays by itself (`GridFrame::flash`); it paints no pixel. What blinks for a menu node is the
/// menu's (`scenes/menu/shortcut_blink.h`); the plan and its playing sit here so any scene can blink a pad.

export module deluge.ui.widgets.grid.shortcut_blink;
import std.compat;
export import deluge.ui.widgets.grid.frame;

export namespace deluge::ui::widgets::grid {

/// @brief The source pads' rows: the menu's shortcut grid rows (`menu::kShortcutRows`).
inline constexpr int32_t kBlinkSourceRows = 8;
/// @brief The first of the two patching-source columns (`sources[0]` is pad column 14, `sources[1]` 15).
inline constexpr int32_t kBlinkSourceCol = 14;

/// @brief The two steps of legacy's blink counter, in milliseconds.
///
/// `blinkShortcut` alternates on one counter: an even step flashes the patching-source pads and
/// re-arms the timer at **20 ms**, an odd step flashes the focused param's pad and re-arms at
/// **180 ms**. So one cycle is two steps and 200 ms, and the two kinds of pad never flash at the
/// same instant (legacy: "blinking two pads on the same row at same time doesn't work").
/// @{
inline constexpr uint16_t kShortcutBlinkMs = 180;
inline constexpr uint16_t kSourceBlinkMs = 20;
inline constexpr uint32_t kBlinkCycleMs = uint32_t{kSourceBlinkMs} + kShortcutBlinkMs;
/// @}

/// @brief A source pad's frequency mask that means "does not blink": legacy's 255 in
///        `sourceShortcutBlinkFrequencies`.
inline constexpr uint8_t kNoBlink = 255;

/// @brief The focused param's pad and how it blinks: legacy's `currentParamShortcutX`/`Y`,
///        `paramShortcutBlinkFrequency` and `currentParamColour`.
struct ParamBlink {
	uint8_t x = 0;
	uint8_t y = 0;
	/// False when no param pad blinks.
	bool valid = false;
	/// The pad flashes on a cycle `c` where `(c & freq_mask) == 0`: 0 is every cycle, 3 every fourth.
	uint8_t freq_mask = 0;
	FlashColour colour = FlashColour::Default;
	bool operator==(const ParamBlink&) const = default;
};

/// @brief One patching-source pad's blink: legacy's `sourceShortcutBlinkFrequencies`,
///        `sourceShortcutBlinkColours` and `source_shortcut_blink_alternates` at one cell.
struct SourceBlink {
	/// As `ParamBlink::freq_mask`; `kNoBlink` for a pad that does not blink.
	uint8_t freq_mask = kNoBlink;
	FlashColour colour = FlashColour::Default;
	/// Flash yellow instead on a cycle where `(c & (freq_mask + 1)) != 0`: both layers' sources
	/// share the pad.
	bool alternates = false;
	bool operator==(const SourceBlink&) const = default;
};

/// @brief Everything that blinks while one node is focused.
struct BlinkPlan {
	ParamBlink param{};
	/// `sources[sx][y]` is pad `(kBlinkSourceCol + sx, y)`, the patching-source columns.
	std::array<std::array<SourceBlink, kBlinkSourceRows>, 2> sources{};

	/// @return True when any source pad blinks.
	bool any_source() const;
	bool operator==(const BlinkPlan&) const = default;
};

/// @brief A blink of one pad and nothing else, every other cycle by default --
/// `SoundEditor::setupExclusiveShortcutBlink` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`),
///        which a scene plays for a pad of its own (the sample browser's slot pads).
/// @param x         The pad's column.
/// @param y         The pad's row.
/// @param freq_mask `setupShortcutBlink`'s frequency: 1 every other cycle, 2 two cycles in four.
/// @return The plan.
BlinkPlan exclusive_blink(uint8_t x, uint8_t y, uint8_t freq_mask = 1);

/// @brief Legacy's `shortcutBlinkCounter` at @p now_ms for a cycle started at @p anchor_ms.
///
/// Legacy zeroes the counter when it sets a blink up and steps it at once, so step 0 begins at
/// the anchor; odd steps begin `kSourceBlinkMs` into each cycle. Written as a difference so it
/// survives the `uint32_t` clock's wrap.
/// @param anchor_ms When the cycle started.
/// @param now_ms The tick's clock.
/// @return The counter's value.
uint32_t blink_step(uint32_t anchor_ms, uint32_t now_ms);

/// @brief Milliseconds from @p now_ms to the start of the counter's next step.
/// @param anchor_ms When the cycle started.
/// @param now_ms The tick's clock.
/// @return The remainder of legacy's 20 ms or 180 ms arm.
uint32_t ms_to_next_step(uint32_t anchor_ms, uint32_t now_ms);

/// @brief Flash what @p plan asks for at counter value @p step, as `blinkShortcut` does.
/// @param f The frame to flash through.
/// @param plan What blinks.
/// @param step The counter's value.
void fire_blink_step(GridFrame& f, const BlinkPlan& plan, uint32_t step);

} // namespace deluge::ui::widgets::grid
