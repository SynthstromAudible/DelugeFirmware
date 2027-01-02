#pragma once
#include "base/notify/dirty_set.h"
#include "plugin/types/param.h"
#include "project/clip_address.h"
#include "ui/scenes/bind/ports/performance_layouts.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/performance/performance_state.h"
#include "ui/scenes/root_kinds.h"
#include "ui/scenes/root_scene.h"

import std.compat;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.widgets.grid.effects;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.oled.frame;
import deluge.ui.views.grid.performance;
import deluge.ui.views.oled.performance;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

/// @file
/// @brief `PerformanceScene`: the performance view, a root scene. Sixteen FX columns, one song param each; a pad sets
///        its column's param to its row's value while held or latched, and the editing modes (SHIFT + KEYBOARD) edit
///        the rows' values and the columns' params, saved to the card's layout file.
///
/// After an undo or a redo its pressed columns follow the song: each lights the row whose value its param holds, else
/// none, so no undo record carries the scene's own state.

namespace deluge::project {
class Song;
}

namespace deluge::ui::scenes::services {
class GlobalControls;
}

namespace deluge::ui::scenes::performance {

/// @brief The scene's kind (`root_kinds.h`).
inline constexpr deluge::ui::shell::SceneKind kPerformanceSceneKind = deluge::ui::scenes::root_kind::kPerformance;

class PerformanceScene final : public RootScene {
public:
	/// @brief Bind the scene for a visit: the song's model (the root host's contract; the clip is kept only for it).
	///        The first visit of a boot starts on the default layout and asks for the card's layout file; later visits
	///        find the columns, presses and edits as they were left.
	void open(std::optional<deluge::project::ClipAddress> clip, const deluge::project::Song* model) override;
	/// @brief The clip current when the view was last opened: the root host reopens the scene when it changes, which
	///        here only rebinds.
	[[nodiscard]] std::optional<deluge::project::ClipAddress> clip() const override { return clip_; }
	/// @brief Nothing: the view does not scroll or zoom (the root host's contract).
	/// @brief The view opened from KEYBOARD going down at @p now_ms (the shell's clock) in the session, arranger or
	///        automation view: its release after the hold time leaves again (`timeKeyboardShortcutPress`).
	void keyboard_peek_from(uint32_t now_ms) { keyboard_peek_from_ = now_ms; }
	/// @brief Forget the visits so far: the next `open` is a boot's first (a new song card, a spec's fresh case).
	void reset() { initialised_ = false; }
	/// @brief The app's ports, through which the scene reads and writes the song.
	void set_ports(const deluge::ui::scenes::bind::Ports* ports) { ports_ = ports; }
	/// @return The ports it runs over, none before they are set.
	[[nodiscard]] const deluge::ui::scenes::bind::Ports* ports() const { return ports_; }
	/// @brief The global controls whose SAVE and LOAD holds the layout chords end.
	void set_global_controls(deluge::ui::scenes::services::GlobalControls* controls) { global_controls_ = controls; }

	[[nodiscard]] const PerformanceState& state() const { return state_; }

	/// @brief An outside write to @p param (a mod encoder, a MIDI-learned or MIDI-follow knob) at @p knob_pos:
	///        `possiblyRefreshPerformanceViewDisplay`. Outside the editing modes, with a press held on @p param, the
	///        FX display shows the new value and the answer is true (the caller then shows no popup of its own); with
	///        no press held and not in param editing, the view's own display comes back.
	bool showing_param(deluge::plugin::ParamId param, int32_t knob_pos);
	/// @brief A gold knob turned while the view is current (`PerformanceView::modEncoderAction`'s tail): outside the
	///        editing modes, the held column's param at its value now, or the view's own display when none is held.
	/// @return Whether the display changed.
	bool mod_knob_turned();
	/// @brief A gold knob pushed (`PerformanceView::modEncoderButtonAction`): the stutter knob's push (@p stutter_knob,
	///        mod 6's upper) lets a stutter go first; while a held stutter column stutters, the push is the view's.
	/// @return Whether the push is the view's (the knobs then do nothing with it).
	bool mod_knob_pushed(bool on, bool stutter_knob);
	/// @brief Gold knob @p which pushed (@p on) or let go, through `mod_knob_pushed` with whether it is the stutter
	///        knob; a stutter's release redraws the view's pads and display.
	/// @return Whether the push is the view's.
	bool gold_knob_pushed(uint8_t which, bool on);
	/// @brief The next whole-screen render is the one an outside write's FX display asked for (legacy's
	///        `renderFXDisplay` drew it directly), not one that draws the view's own display.
	void expect_own_render() { own_render_pending_ = true; }
	/// @brief The menu's PERFORM FX editing mode (`EditingMode::selectButtonPress`): the mode set on the view, the
	///        presses reset unless the mode is param editing (which would clear the columns' params). Off does nothing.
	void set_editing_mode(EditingMode mode);

	deluge::ui::shell::SceneKind kind() const override { return kPerformanceSceneKind; }
	void render_oled(deluge::ui::shell::SurfaceRole role, deluge::ui::widgets::oled::OledFrame& frame) override;
	void render_grid(deluge::ui::widgets::grid::GridFrame& frame) override;
	void leds(deluge::ui::widgets::core::LedFrame& frame) override;
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent& event,
	                                 const deluge::ui::shell::UiContext& ctx) override;
	bool on_enter(const deluge::ui::shell::SceneId& id) override;
	/// @brief The view left: over the arranger, a held track's audition and the holds end.
	void on_exit() override;
	/// @brief After an undo or a redo, re-derive the pressed columns' rows from the song: a column whose recorded value
	///        the song no longer holds lights the row whose value the param now has, else none.
	void on_model_changed(const deluge::base::notify::DirtySet& dirty) override;
	/// @brief The re-derivation `on_model_changed` runs.
	void rederive_presses();
	[[nodiscard]] RootFacts root_facts() const override;
	void root_focus_regained() override;
	void root_frame() override;
	void root_knob_turned() override;
	/// @brief The session's or arranger's timers beneath (a section pad's hold opening the repeats editor, the arming
	///        view's blink).
	[[nodiscard]] std::optional<uint32_t> next_timer() const override;
	/// @brief The session's or arranger's timers beneath run.
	void tick(uint32_t dt_ms) override;
	void tick_at(uint32_t now_ms, uint32_t dt_ms) override;
	/// @brief Over the session with a launch queued, woken every frame: the countdown on the screen and the launch
	///        playhead move with the song, as the view's graphics routine redrew them.
	[[nodiscard]] bool frame_driven() const override;
	/// @brief Back on top (a menu over it closed, the view's focus came back): the view's own display, as legacy's full
	///        render (`renderOLED`'s `renderViewDisplay`) draws it; an FX display lasts only until then.
	void on_resume() override {
		state_.fx_display.reset();
		// `focusRegained`'s `setLedStates`: an editing mode's blinks start again.
		blink_restart_ = blink_restart_ || state_.mode != EditingMode::Off;
	}
	/// @brief Legacy rendered the whole screen (`renderUIsForOled`), where `PerformanceView::renderOLED` drew the
	///        view's own display: an FX display, and a held arranger track's names, last only until then.
	/// @return Whether the display changed.
	bool whole_screen_rendered(uint32_t now_ms) override;
	bool is_grid_overlay() const override { return false; }
	bool occludes_grid() const override { return true; }
	bool oled_transparent(deluge::ui::shell::SurfaceRole) const override { return false; }
	bool input_transparent() const override { return false; }
	/// @brief The two sidebar columns while an editing mode is on, as `PerformanceView::getGreyoutColsAndRows`.
	deluge::ui::widgets::grid::GreyoutMask greyout_mask() const override;

	/// @name Present steps (`scenes/performance/present.cpp`): what the views draw, from the state alone.
	/// @{
	[[nodiscard]] deluge::ui::views::oled::PerformanceDisplay present_display() const;
	[[nodiscard]] deluge::ui::views::grid::PerformancePads present_pads() const;
	/// @}

private:
	/// @brief Whether the session lies beneath (not the arranger), its scene drawing and taking the sidebar.
	[[nodiscard]] bool over_session() const;
	/// @brief Whether the arranger lies beneath, its scene drawing and taking the sidebar.
	[[nodiscard]] bool over_arranger() const;
	/// @brief The select or vertical encoder, turned as the session or arranger beneath turns it.
	void turn_beneath(const deluge::ui::shell::UiEvent& event, const deluge::ui::shell::UiContext& ctx);
	/// @brief A queued launch's countdown as the session showed it under the view (`displayLoopsRemainingPopup`): bars
	///        past sixteen sixteenths, beats under, from no editing mode; none with no launch queued.
	[[nodiscard]] std::optional<std::string> countdown_text() const;
	/// @name Gestures (`scenes/performance/performance_gestures.cpp`), the port of `PerformanceView`'s pad arms.
	/// @{
	deluge::ui::shell::Result pad(uint8_t x, uint8_t y, bool on, const deluge::ui::shell::UiContext& ctx);
	void normal_pad(uint8_t x, uint8_t y, bool on, uint32_t now_ms, uint32_t hold_ms);
	void press_pad(uint8_t x, uint8_t y, uint32_t now_ms, bool render = true);
	void release_pad(uint8_t x, bool render = true);
	bool set_param(uint8_t x, int32_t knob_pos, bool render);
	void select_turn(int8_t detents);
	deluge::ui::shell::Result button(const deluge::ui::shell::UiEvent& event, const deluge::ui::shell::UiContext& ctx);
	void walk_editing_mode();
	void reset_view();
	void release_view_on_exit();
	void quantize_stutter_rows();
	void release_stutter();
	void param_editor_pad(uint8_t x, uint8_t y, bool on);
	void reset_column(uint8_t x);
	void update_change_status();
	/// @}

	/// @name The layout file (`scenes/performance/performance_layout.cpp`).
	/// @{
	void poll_layout();
	void apply_layout(const deluge::ui::scenes::bind::PerformanceLayout& read);
	void save_layout();
	void load_layout();
	void backup_presses();
	[[nodiscard]] bool restore_latched(uint8_t x) const;
	void restore_latched_press(uint8_t x);
	[[nodiscard]] bool any_press_changed() const;
	void log_press();
	/// @}

	[[nodiscard]] std::string_view fx_value_text(const FxDisplay& fx) const;
	/// @brief @p fx drawn: the FX display shows, over a held arranger track's names, which it ends.
	void draw_fx(const FxDisplay& fx);
	[[nodiscard]] bool param_assigned(deluge::plugin::ParamId param) const;

	const deluge::ui::scenes::bind::Ports* ports_ = nullptr;
	deluge::ui::scenes::services::GlobalControls* global_controls_ = nullptr;
	const deluge::project::Song* model_ = nullptr;
	PerformanceState state_{};
	bool layout_pending_ = false;
	bool own_render_pending_ = false;
	bool blink_restart_ = false; ///< a `blinkLed` legacy made since the last frame: the shared blink phase restarts
	uint32_t seen_undo_generation_ = 0; ///< the song's undo count the columns last followed
	bool initialised_ = false;          ///< a visit this boot has set the columns up
	std::optional<deluge::project::ClipAddress> clip_;
	/// The time KEYBOARD went down to open the view, while that press is the one held: `timeKeyboardShortcutPress`.
	std::optional<uint32_t> keyboard_peek_from_;
	mutable std::array<char, 12> fx_value_{};
};

/// @brief The one instance.
PerformanceScene& performance_scene();

} // namespace deluge::ui::scenes::performance
