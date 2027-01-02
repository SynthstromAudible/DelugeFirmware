#pragma once
/// @file
/// @brief The automation scene: a clip's or the arrangement's param lanes, shown as an overview of the shortcut pads, a
///        param editor over one lane, or a note editor over one row, with the context's sidebar.
///
/// Three contexts (instrument clip, audio clip, arrangement) and three modes (overview, param editor, note editor).
/// The scene reads its lanes through `bind::AutomationFacts` and its velocity squares through `bind::VelocityFacts`,
/// writes lane and velocity edits through `bind::AutomationEdits` and `bind::VelocityEdits`, and records the param
/// selection through `bind::AutomationSelection`. Its context (`AutomationContext`) is rebuilt from the model whenever
/// it acts or draws, so a track's type or a kit's row changed under it moves the lanes it names. What a context allows
/// is the constant table in `automation/context.h`. The present steps are `present_grid.cpp` and
/// `automation/present_oled.cpp`.

#include "base/notify/dirty_set.h"
#include "project/clip_address.h"
#include "project/device_settings.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "ui/scenes/automation/context.h"
#include "ui/scenes/automation/fold.h"
#include "ui/scenes/automation/velocity.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_root.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/clip_writes.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/bind/ports/velocity_edits.h"
#include "ui/scenes/root_kinds.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/services/clip_launch.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/quantize_gesture.h"
#include "ui/scenes/services/row_blink.h"
#include "ui/scenes/services/track_ops.h"
#include "ui/scenes/timeline/timeline.h"

import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.gfx.grid.pad_grid;
import deluge.base.numeric.int_limits;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.widgets.core.metrics;
import deluge.ui.widgets.grid.columns;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.grid.slides;
import deluge.ui.widgets.oled.frame;
import deluge.ui.views.grid.automation;
import deluge.ui.views.grid.clip_sidebar;
import deluge.ui.views.grid.track_sidebar;
import deluge.ui.shell.gesture;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace deluge::project {
class Song;
}

namespace deluge::ui::scenes::services {
class GlobalControls;
class MidiLearn;
} // namespace deluge::ui::scenes::services

namespace deluge::ui::scenes::automation {

/// @brief The scene's kind (`root_kinds.h`).
inline constexpr deluge::ui::shell::SceneKind kAutomationSceneKind = deluge::ui::scenes::root_kind::kAutomation;

/// @brief The toggle shortcuts' pads (SHIFT + the pad): interpolation, and pad-selection mode. Each flashes every
///        `kToggleFlashMs` while its toggle is on (`main`'s 3 s interpolation and pad-selection shortcut
///        blink timers): interpolation outside the note editor, pad selection in the editor.
/// @{
inline constexpr uint8_t kInterpolationX = 0;
inline constexpr uint8_t kInterpolationY = 6;
inline constexpr uint8_t kPadSelectionX = 0;
inline constexpr uint8_t kPadSelectionY = 7;
inline constexpr uint32_t kToggleFlashMs = 3000;
/// @}

/// @brief A column, or two columns as a range, held or selected in the param editor.
struct Column {
	uint8_t x = 0;
	uint8_t y = 0;
	bool operator==(const Column&) const = default;
};
/// @brief Two pads' columns, the first left of the second, as a two-pad hold leaves them selected. `from_hold` is set
///        while no single press has followed the hold that made it: pad selection's tap then selects one column.
struct Range {
	Column first;
	Column second;
	bool from_hold = true;
	bool operator==(const Range&) const = default;
};
using PadSelection = std::variant<std::monostate, Column, Range>;

/// @brief What the scene shows over its context. The param editor's lane is the owner's selection in the model: the
///        scene holds it only as the model names it, and moves with it when anything else selects (the menu, an undo).
/// @{
struct Overview {
	bool operator==(const Overview&) const = default;
};
struct ParamEditor {
	project::ParamAddress address;
	PadSelection selection{}; ///< the column or range held or selected on the lane
	/// The held row a second press in its column met: every press until a pad is let go writes the middle of that
	/// row and its own, as `main`'s middle-press state lasts until a release.
	std::optional<uint8_t> middle_y;
	bool operator==(const ParamEditor&) const = default;
};
struct NoteEditor {
	/// A press in a second column while one note is held: the ramp it wrote, its ends on the screen until the hold
	/// ends.
	std::optional<VelocityRamp> ramp;
	/// The pad the hold's first press came down on: its row is the velocity a second press in its column meets.
	std::optional<Column> held_pad;
	/// The velocity the last press drew on the screen, there until a release or a velocity turn draws it again.
	std::optional<uint8_t> shown;
	bool operator==(const NoteEditor&) const = default;
};
using Editor = std::variant<Overview, ParamEditor, NoteEditor>;
/// @}

/// @brief Where a select turn of @p offset lands on a walk of @p size params: @p from stepped on, wrapping; from none
///        (nothing selected, or a param the walk does not hold) a right turn enters at the first, a left one at the
///        last. None for an empty walk or no turn.
[[nodiscard]] std::optional<size_t> walk_index(size_t size, std::optional<size_t> from, int32_t offset);

class AutomationScene final : public RootScene {
public:
	/// @brief Open on @p entry, over @p clip (none in the arrangement), the context rebuilt from the model.
	void open(const bind::AutomationEntry& entry, std::optional<project::ClipAddress> clip, const project::Song* model);
	/// @brief As a root view opens it: the entry the host last set (`AutomationEntry::Mode::RESUME` by default).
	void open(std::optional<project::ClipAddress> clip, const project::Song* model) override;
	/// @brief @p entry the entry an `open` without one takes while @p switch_root runs, as the host's
	///        `RootViews::to_automation` switches the root to the view: an entry no open took ends with the switch, so
	///        a later open (an undo coming back) resumes.
	// TODO(c++26): take std::function_ref<void()>
	template <typename SwitchRoot>
	void open_on(const bind::AutomationEntry& entry, SwitchRoot&& switch_root) {
		pending_entry_ = entry;
		std::forward<SwitchRoot>(switch_root)();
		pending_entry_.reset();
	}
	/// @brief The context an `open` without an entry resumes in, as the host sets it where no entry comes (the
	///        arranger opened, a clip's transition drawing the view).
	void resume_from(bind::AutomationEntry::From from) { resume_from_ = from; }
	/// @brief The context the next `open` without an entry opens in: the entry's of a switch running, else the resumed
	///        one.
	[[nodiscard]] bind::AutomationEntry::From next_from() const {
		return pending_entry_ ? pending_entry_->from : resume_from_;
	}
	void set_ports(const bind::Ports* ports);
	/// @return The ports it runs over, none before they are set.
	[[nodiscard]] const bind::Ports* ports() const { return ports_; }
	/// @brief MIDI learn, whose flash the clip sidebar's learnable pads show and which the view's mode keeps from
	///        starting; none draws them unflashed.
	void set_learn(services::MidiLearn* learn) { learn_ = learn; }
	/// @brief The global controls, told the view's mode after each input and as the record-arming view opens or ends.
	void set_controls(services::GlobalControls* controls) { controls_ = controls; }
	/// @brief Forget every hold and toggle, as a fresh boot finds the scene.
	void reset();

	[[nodiscard]] std::optional<project::ClipAddress> clip() const override;
	[[nodiscard]] const AutomationContext& automation_context() const { return context_; }
	[[nodiscard]] Mode mode() const;
	[[nodiscard]] const Editor& editor() const { return editor_; }
	/// @brief Whether the editor's writes ramp into their neighbours (SHIFT + (0,6)).
	[[nodiscard]] bool interpolation() const { return interpolation_; }
	/// @brief Whether the editor's pads select a column without writing (SHIFT + (0,7)).
	[[nodiscard]] bool pad_selection_mode() const { return pad_selection_mode_; }
	/// @brief Whether the record-arming view is open: the arranger's arming mode, which an editor's pads, the audition
	///        pads' presses and the view buttons wait out.
	[[nodiscard]] bool arming() const { return launch_.arming_view(); }
	/// @brief When the interpolation shortcut flashes next, on the shell's clock; none while it is not flashing.
	[[nodiscard]] std::optional<uint32_t> interpolation_flash_at() const { return interpolation_flash_ms_; }
	/// @brief Whether the editor sits under the menu, the menu's param its lane.
	[[nodiscard]] bool menu_view() const { return menu_view_; }
	/// @brief The editor seated under the menu (CLIP on the menu's param), or out from under it again: the root view's
	///        menu-view entries, which the menu's glue calls.
	void set_menu_view(bool on) {
		menu_view_ = on;
		// `main`'s view flashes the interpolation shortcut at once as the menu view opens, and stops both toggles'
		// blinks as it closes.
		if (on) {
			interpolation_flash_ms_.reset();
		}
		else {
			stop_toggle_blinks();
			blink_shortcuts();
		}
	}
	/// @brief The interpolation and pad-selection shortcuts' blinks stopped, as `main` stops them leaving the view:
	///        the next frame that shows them flashes them at once.
	void stop_toggle_blinks() {
		interpolation_flash_ms_.reset();
		pad_selection_flash_ms_.reset();
	}
	/// @brief Both knob indicators on the param editor's lane at the knobs' position, as `main`'s `displayAutomation`
	/// sets them
	///        from its automation timer, its screen's draw and its explicit calls: not while pad selection is on or a
	///        pad is held, unless @p pad_selected.
	void show_lane_knobs(bool pad_selected);
	/// @brief Back to the overview from outside the scene, the owner's selection cleared: the menu leaving its param,
	///        or another drum selected under the editor.
	void show_overview() { to_overview(); }
	/// @brief The editor brought to the owner's selection now, as the next frame would bring it: a selection made from
	///        outside the scene (the menu's), which the root facts read before that frame.
	void follow_selection() { refresh(); }
	/// @brief The left knob's indicator on @p left and the right's on @p right
	///        (`bind::AutomationSelection::knob_indicators`), declared in the next frame's LEDs; with @p unless_played,
	///        not while the song plays the lane's automation.
	void show_indicators(const project::ParamAddress& address, int32_t left, int32_t right, bool unless_played);
	/// @return The indicators the editor last set, as levels: what its knobs' columns show while the param editor is
	///         up.
	[[nodiscard]] const std::optional<bind::KnobIndicators>& indicators_shown() const { return indicators_shown_; }
	/// @brief The song's clip scroll or zoom changed under the view (an undo): the lanes read over them from now, the
	///        main pads sliding there as `main`'s `initiateXScroll` and `initiateXZoom` slide its view.
	void navigation_restored() override;
	/// @brief Whether a restored navigation's slide is asked for or running.
	[[nodiscard]] bool sliding() const { return slides_.running(); }
	/// @brief The slide asked for or running ends at once, as its last step would.
	void finish_slides() { slides_.finish(); }
	/// @brief Whether the tempo encoder's turn is the note editor's quantize: the feature on, and an audition held or
	///        a quantize running.
	[[nodiscard]] bool takes_tempo_turn() const;
	/// @brief The shortcut blinks start again on the next frame (the selected param's, the toggles'), as `main`'s
	///        `resetShortcutBlinking`: an undo's way out of the view, and the overview's selection reset.
	void reset_shortcut_blinking() {
		restart_blink();
		stop_toggle_blinks();
	}
	/// @brief The audio clip's length set to its sample's, as the menu's action over the view asks: outside an event,
	///        its popups reach the screen as notices.
	void set_audio_length_to_sample();
	/// @brief Whether the note editor shows every row of the clip in one lane: a kit's while its affect-entire is on,
	///        any other clip's while the scene's own fold is; never off the note editor.
	[[nodiscard]] bool folded() const;

	[[nodiscard]] shell::SceneKind kind() const override { return kAutomationSceneKind; }
	/// @return The quantize turn, the held horizontal encoder, SCALE held for its chord, and on the arrangement a
	///        track's audition pad held and RECORD showing the armed tracks.
	[[nodiscard]] shell::Gestures gestures() const override;
	[[nodiscard]] RootFacts root_facts() const override;
	void root_opening() override;
	void root_focus_regained() override;
	void root_frame() override;
	bool root_knob_turn_claimed(int32_t which, int32_t offset) override;
	bool root_pad_claimed(int32_t x, int32_t y, int32_t velocity) override;
	[[nodiscard]] bool root_takes_tempo_turn() const override { return takes_tempo_turn(); }
	shell::Result handle(const shell::UiEvent& event, const shell::UiContext& ctx) override;
	void render_grid(widgets::grid::GridFrame& frame) override;
	void render_oled(shell::SurfaceRole role, widgets::oled::OledFrame& frame) override;
	void leds(widgets::core::LedFrame& frame) override;
	void on_resume() override;
	/// @brief A change other than a param's write (the transport's, a clip's) draws a held press's screen afresh.
	void on_model_changed(const base::notify::DirtySet& dirty) override;
	/// @brief Does a held press's screen outlast @p dirty? It does when every fact in it is a write's, a redraw's or a
	///        service's: the screen is not drawn afresh for those.
	/// @param dirty The facts a tick took.
	/// @return True when the held screen, its press and its knob indicators stay as they are.
	[[nodiscard]] static bool keeps_held_screen(const base::notify::DirtySet& dirty);
	/// @brief RECORD's hold and the record-arming view end with the view: the root that comes next times its own.
	void on_exit() override;
	/// @brief The next deadline: KIT's alert blink ending, and in the arrangement context the record-arming view's
	///        (RECORD's 500 ms or the view's blink). The shortcut blink re-arms itself through the grid's repaint gate
	///        as it fires.
	[[nodiscard]] std::optional<uint32_t> next_timer() const override;
	/// @brief The arrangement's frame (`follow_tick`), once per `shell::kGraphicsRoutineMs`: at the first tick, then
	///        at the first tick at or past each frame's deadline, which keeps the shell's frame phase while on time and
	///        starts again a frame from now when late, as the shell's own frame clock does. Ticks between frames run
	///        only the record-arming view's timers.
	void tick_at(uint32_t now_ms, uint32_t dt_ms) override;
	/// @brief The arrangement context, playing or stopped: legacy's graphics routine runs the arranger's frame every
	///        frame, which keeps the screen on the play cursor and the VU meter and tempo display current. A clip
	///        context while its clip plays: its playhead moves, and a linear recording grows under it.
	[[nodiscard]] bool frame_driven() const override;
	/// @brief The playhead `main`'s clip views send beside each frame. An instrument clip: the column it plays at (a
	///        row playing at a position of its own at that position's column; the note editor's one row's on every
	///        row), a muted row's square muted, every other row's red while the clip records linearly. An audio clip:
	///        one column on every row, red while it records linearly, the last column while tempoless or recording
	///        into the arrangement; a linear recording grown past the screen scrolls the view, cursor on or off. None
	///        while stopped, the clip inactive, a count-in plays or a transition animates, or the flash cursor is off.
	///        The arrangement context: the squares the arranger's frame routine chose for it
	///        (`ArrangerScene::unhosted_ticks`).
	/// @return One square per row, top-down.
	[[nodiscard]] std::array<widgets::grid::TickSquare, 8> present_ticks();
	/// @brief Each frame (the root view's graphics routine): the tick squares the frame shows are chosen
	///        (`present_ticks`), as `main`'s views send them to the pad driver once a frame.
	void frame_ticks();
	/// @brief The tick squares the pads show: the ones the last frame chose, which they show until the next; the
	///        arranger's own under the arrangement context, which its frame chose.
	[[nodiscard]] std::array<widgets::grid::TickSquare, 8> shown_ticks() const;
	[[nodiscard]] bool occludes_grid() const override { return true; }
	/// @brief How `transition_pads` draws.
	struct TransitionDraw {
		/// Draw as the scene would opened over `clip` (none in the arrangement), in the context its next `open`
		/// takes; otherwise as it draws now.
		bool opening = false;
		std::optional<project::ClipAddress> clip;
		/// The undefined-area grey painted, as the view's own frames paint it; `main`'s explode, expand and collapse
		/// draw none (`renderMainPads`'s `drawUndefinedArea`), so the columns under it show their values
		/// (`bind::LaneFacts::under_grey`).
		bool draw_undefined = true;
	};
	/// @brief The pads, main and sidebar, for a transition, drawn as @p how says. A draw: the scene's state is as it
	///        was after it.
	[[nodiscard]] gfx::grid::PadGrid transition_pads(const TransitionDraw& how);

	/// @brief What the pads show now: the body for the mode and the context's sidebar.
	[[nodiscard]] views::grid::AutomationGrid present_grid() const;

private:
	/// @brief The flash cursor setting (`pads/playCursor`).
	[[nodiscard]] project::FlashCursor flash_cursor() const;
	/// @brief A muted row's tick square colour: the clip's muted pad colour.
	[[nodiscard]] gfx::Color muted_tick_colour() const;
	/// @brief The pads `render_grid` draws under the playhead.
	void render_pads(widgets::grid::GridFrame& frame);
	/// @brief The playhead over the rendered pads, as `main`'s pad driver paints the squares over its image: last.
	void draw_playhead(widgets::grid::GridFrame& frame);
	/// @brief The arranger's tick squares under the arrangement context (`present_ticks`'s arrangement arm).
	[[nodiscard]] std::array<widgets::grid::TickSquare, 8> arrangement_ticks() const;
	/// @brief An instrument clip's tick squares (`present_ticks`'s instrument arm); none on every row while
	///        @p counting_in.
	[[nodiscard]] std::array<widgets::grid::TickSquare, 8> instrument_ticks(project::ClipAddress c,
	                                                                        bool counting_in) const;
	/// @brief An audio clip's play cursor (`present_ticks`'s audio arm).
	[[nodiscard]] uint8_t audio_tick_column(project::ClipAddress clip, bool recording, bool counting_in);
	/// The tick squares the last frame chose (`frame_ticks`).
	std::array<widgets::grid::TickSquare, 8> shown_ticks_{};
	/// The flash latch: each row's square at the last flash.
	std::array<uint8_t, 8> flashed_ticks_ = [] {
		std::array<uint8_t, 8> a{};
		a.fill(widgets::grid::kNoTickSquare);
		return a;
	}();
	/// @brief The context and the editor again from the model: the arrangement's owner or the current clip's as its
	///        selection names it now, and the param editor on the owner's selected param while it has one.
	void refresh();
	/// @brief `refresh`'s context and editor from @p f alone: no blink, note session or model touched.
	void follow_facts(const bind::AutomationFacts& f);
	/// @brief What the scene's own input does on a model change, then `refresh`: another drum of the kit clip under
	///        the row's param editor goes back to the overview. Event paths only; a frame drawn calls `refresh`.
	void follow_model();
	/// @brief The note editor's selected pitch given its row when it has none, as main makes it before a pad reads
	///        the row and when the view draws the row's name. A kit's and the fold's never.
	void make_selected_row();
	/// @brief The lane the param editor shows; none off the param editor.
	[[nodiscard]] std::optional<project::ParamAddress> lane_address() const;
	/// @brief The shortcut blink starts again on the next frame, and pad selection's flash with it, as `main`'s
	///        `blinkShortcuts` restarts them; the interpolation flash keeps its phase.
	void restart_blink();
	/// @brief The toggles' shortcut blinks set going again where they are unset, as `main`'s `blinkShortcuts`: an unset
	///        one flashes at once, a running one keeps its phase, and pad selection's flashes at once either way.
	void blink_shortcuts();
	/// @brief The window the lanes are read over: the clip's navigation, or the arrangement's.
	[[nodiscard]] bind::LaneWindow window() const;
	/// @brief Select @p target on the owner and show its lane; @p pad the shortcut pad it was pressed on, if any.
	void select(project::ParamTarget target, std::optional<bind::ShortcutPad> pad);
	/// @brief Back to the overview, the owner's selection cleared, any popup taken down and every shortcut blink
	///        started again.
	void to_overview();
	/// @brief The param editor's held pads let go without writing, its pad selection ended: what leaving the editor
	///        or the view does to them.
	void end_editor_presses();
	/// @brief The editor's hold ended through the edits port (the knobs' region back, the step closed), the hold
	///        still counted while it ends.
	void end_editor_hold();
	/// @brief The session's press on (@p x, @p y) let go, the hold's step closed when it was the last: a param editor's
	///        pad released after the editor went back to the overview.
	void release_editor_press(uint8_t x, uint8_t y);
	/// @brief CLIP, SESSION or KEYBOARD pressed to leave the view for @p to: refused while anything is held, except
	///        pads held in pad selection, which are let go.
	shell::Result leave(Leave to);
	/// @brief A select turn in the note editor: the held notes' probability or iterance, or the auditioned row's.
	shell::Result note_select_turn(int8_t offset, const shell::UiContext& ctx);

	shell::Result button(const shell::UiEvent& event, const shell::UiContext& ctx);
	shell::Result pad(const shell::UiEvent& event, const shell::UiContext& ctx);
	shell::Result turn(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @name The param editor's gestures (`param_gestures.cpp`)
	/// @{
	/// @brief A main pad in the param editor: a column written, a range filled, or a column selected.
	shell::Result editor_pad(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @brief SHIFT + (0,6) or (0,7): interpolation, or the editor's pad-selection mode; none for another pad.
	std::optional<shell::Result> toggle_shortcut(uint8_t x, uint8_t y);
	/// @brief A gold knob's turn in the param editor: the held or selected column, a range's end, or the knobs' region.
	shell::Result editor_knob(widgets::core::EncoderRole encoder, int8_t offset, const shell::UiContext& ctx);
	/// @brief A gold knob's push in the param editor: copy with LEARN, paste with LEARN and SHIFT, delete with SHIFT.
	shell::Result knob_push(bool on, const shell::UiContext& ctx);
	/// @brief Gold knob @p which's push off the param editor: LEARN's press copies the knob's automation over the shown
	///        window, with SHIFT pastes it; a release or a push without LEARN is the knobs'.
	shell::Result learn_knob_push(uint8_t which, bool on, const shell::UiContext& ctx);
	/// @brief The horizontal encoder's button: copy and paste, the audio clip's length to its sample's, the clip
	///        doubled, else the zoom held.
	shell::Result x_enc_button(bool on, const shell::UiContext& ctx);
	/// @brief The horizontal encoder's button held, and the UI's mode told.
	void hold_x();
	/// @brief The SAVE or LOAD hold: the host's under a legacy root, else the global controls' under this view.
	[[nodiscard]] bind::SaveLoadHold save_load_hold() const;
	/// @brief The SAVE or LOAD hold used: it waits no more, its LED off.
	void end_save_load_hold();
	/// @brief BACK with the horizontal encoder held: the lane cleared, or every lane from the overview.
	shell::Result clear_button(bool on);
	/// @brief A horizontal turn in the param editor: the lane shifted, the audio clip's length, the zoom or the scroll;
	///        then the pad selection kept or ended, and shown again (`keep_selection_after_turn`).
	shell::Result editor_horizontal(int8_t offset, const shell::UiContext& ctx);
	/// @brief The turn `editor_horizontal` makes, the selection left as it was.
	shell::Result editor_horizontal_turn(int8_t offset, const shell::UiContext& ctx);
	/// @brief After a horizontal turn (#5459's `updatePadSelectionAfterHorizontalTurn` and `...AfterShift`): a range
	///        lasts unless the turn @p moved_steps (scrolled or zoomed) or left its right end past the lane's end, pad
	///        selection then keeping its first column; a column past the end goes back to column 0; and, no pad held,
	///        the selection shown again (`show_selection`).
	void keep_selection_after_turn(bool moved_steps);
	/// @brief Pad selection's selection shown on the knob indicators and pointed at by the knobs: a range's ends each
	/// on its own
	///        knob indicator, a column's value from its middle.
	void show_selection();
	/// @brief A horizontal turn on an editor's timeline: the zoom with the horizontal encoder held, else the scroll
	///        with nothing held, its position shown.
	shell::Result timeline_horizontal(int8_t offset, const shell::UiContext& ctx);
	/// @brief A range's line written again: between the pads' rows, or between the lane's values at its ends.
	/// @return Whether the line was handed to the edits: false where the lane has no length or the range ends past it.
	bool fill_range(const project::ParamAddress& address, const bind::LaneFacts& lane, const Range& range,
	                bool from_lane);
	/// @brief The knob indicators on the range's two ends, and the knobs on its end at column @p x (its first end's
	/// first node,
	///        else its second's last) while the song is stopped or pad selection is on, as the range's screen shows
	///        and points them.
	void point_knobs_at_range(const project::ParamAddress& address, const bind::LaneFacts& lane, const Range& range,
	                          uint8_t x);
	/// @brief The knobs pointed at @p pos of @p address's lane and both knob indicators on its value there, as a column
	/// pad
	///        selection selects shows it.
	void point_knobs_at(const project::ParamAddress& address, int32_t pos);
	/// @brief Both knob indicators on @p knob, @p address's lane's value; with @p unless_played, not while the song
	/// plays the
	///        lane's automation.
	void show_knobs(const project::ParamAddress& address, int32_t knob, bool unless_played);
	/// @brief The tick a range's second end edits: its column's last node, cut at the effective length.
	[[nodiscard]] int32_t range_end(const Range& range, int32_t length) const;
	/// @brief The tick a column's single pad reads: its middle, or its start for a column one node wide.
	[[nodiscard]] int32_t column_middle(uint8_t x, int32_t length) const;
	/// @brief The ticks column @p x spans, cut at @p length.
	[[nodiscard]] int32_t column_width(uint8_t x, int32_t length) const;
	/// @brief The value the screen shows: a range's two ends, else the lane's at the knobs' region.
	[[nodiscard]] bind::ValueText shown_value(const project::ParamAddress& address) const;
	/// @brief The knob position the screen and the knob indicators show for @p address with no range shown: with no
	/// position
	///        selected (no pad held, none selected in pad selection mode), the value playing while the lane's clip
	///        plays its automation, else the clip value a gold knob's turn edits (#5425's `getValueToShow`, issue
	///        #5460); otherwise the lane's value at the knobs' region.
	[[nodiscard]] std::optional<int32_t> displayed_knob(const project::ParamAddress& address) const;
	/// @brief Whether column @p x starts inside @p lane: a pad past its end has no step (#5459).
	[[nodiscard]] bool column_in_lane(uint8_t x, const bind::LaneFacts& lane) const;
	/// @brief The editor's state; null off the param editor.
	[[nodiscard]] ParamEditor* param_editor() { return std::get_if<ParamEditor>(&editor_); }
	[[nodiscard]] const ParamEditor* param_editor() const { return std::get_if<ParamEditor>(&editor_); }
	/// @brief The timeline the lanes are read over, from the song's navigation, its zoom delay kept.
	void sync_timeline();
	/// @brief Keep the timeline as the song's clip navigation.
	void publish_timeline();
	/// @brief The zoom as a note length per column, shown while the horizontal encoder is held.
	void show_zoom_level() const;
	/// @brief The timeline's position as bars, beats and sub-beats.
	void show_bars_and_beats(uint32_t ticks, bool count_from_one) const;
	/// @brief The audio clip's length set to its sample's.
	shell::Result audio_length_to_sample();
	/// @brief The clip's length moved a square, the view scrolled to its end first; refused while a take records
	///        without the clock. An audio clip's sample resizes as @p audio_kind says (STRETCH: timestretched to
	///        fill it; NO_STRETCH: its end moved with it, so the audio keeps its speed).
	shell::Result clip_length_turn(int32_t offset, bind::ResizeKind audio_kind);
	/// @}

	/// @name The note editor and the instrument clip's sidebar (`note_gestures.cpp`)
	/// @{
	/// @brief A pad of an instrument clip's sidebar: a row's mute or audition, learned under LEARN, a kit row saved
	///        under SAVE.
	shell::Result clip_sidebar(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @brief An audition pad struck at @p velocity (255: the instrument's default) or released (0) on pad row @p y.
	shell::Result audition(uint8_t y, uint8_t velocity, const shell::UiContext& ctx);
	/// @brief The velocity shortcut with a row auditioned: the note editor over the selected row.
	shell::Result enter_note_editor();
	/// @brief A main pad in the note editor: a velocity set, a note added or deleted, a midpoint or a ramp.
	shell::Result note_pad(const shell::UiEvent& event, const shell::UiContext& ctx);
	void note_press(uint8_t x, uint8_t y, const shell::UiContext& ctx);
	/// @brief @p square's notes given @p velocity: a note set to it outright, a blurred square's notes scaled so their
	///        highest takes it, the readout told.
	/// @return The velocity a held press on the square auditions; none when a scale found no note.
	std::optional<uint8_t> set_square_velocity(services::NoteEditSession& s, const bind::VelocitySquare& square,
	                                           uint8_t velocity);
	/// @brief A second press on the held note's row: the midpoint in the held pad's column, else a ramp from it.
	void second_press(services::NoteEditSession& s, NoteEditor& editor, const bind::VelocityRow& row, uint8_t x,
	                  uint8_t y);
	void note_release(uint8_t x, const shell::UiContext& ctx);
	/// @brief The press held on column @p x of the selected row let go, its note deleted on a tap that changed
	///        nothing.
	void end_press(services::PressSlot slot, const shell::UiContext& ctx);
	/// @brief Every held note let go without deleting, as leaving the note editor ends them.
	void end_note_presses(const shell::UiContext& ctx);
	/// @brief A horizontal turn in the note editor: the row rotated or its length changed under its audition, the
	///        held notes' velocity nudged, else the timeline scrolled or zoomed.
	shell::Result note_horizontal(int8_t offset, const shell::UiContext& ctx);
	/// @brief A tempo turn in the note editor: the held auditions' quantize (every row's with the encoder held).
	shell::Result note_tempo(int8_t offset, const shell::UiContext& ctx);
	/// @brief The row the note editor edits: the session's selected row.
	[[nodiscard]] std::optional<services::SelectedRow> selected_row() const;
	[[nodiscard]] NoteEditor* note_editor() { return std::get_if<NoteEditor>(&editor_); }
	[[nodiscard]] const NoteEditor* note_editor() const { return std::get_if<NoteEditor>(&editor_); }
	[[nodiscard]] services::NoteEditSession* edit_session() const {
		return ports_ != nullptr ? ports_->note_session : nullptr;
	}
	/// @brief Whether the owner's remembered shortcut is the velocity shortcut, which reopens the note editor.
	[[nodiscard]] bool remembers_note_editor() const;
	[[nodiscard]] views::grid::AutomationGrid::Notes present_notes() const;
	/// @}

	/// @name The velocity fold (`fold_gestures.cpp`)
	/// @{
	/// @brief AFFECT ENTIRE in the note editor: with nothing held, the presses ended and the fold toggled (a kit's
	///        affect-entire, else the scene's flag), "Fold" or "Unfold" popped up.
	shell::Result toggle_fold();
	/// @brief A main pad in the folded note editor: a column's notes set, a midpoint or a ramp; a release.
	shell::Result fold_pad(const shell::UiEvent& event);
	void fold_press(uint8_t x, uint8_t y);
	void fold_release(uint8_t x, uint8_t y);
	/// @brief Every fold press let go, the hold's undo step closed.
	void end_fold_presses();
	/// @brief A horizontal turn with a fold press held: each held column's notes moved a step a detent, once a column.
	void fold_nudge(int8_t offset);
	[[nodiscard]] size_t fold_press_count() const;
	/// @brief The clip's fold columns at its navigation; none without the ports to read them.
	[[nodiscard]] std::optional<std::array<FoldColumn, bind::kVelocityColumns>> fold_columns() const;
	[[nodiscard]] views::grid::AutomationGrid::Fold present_fold() const;
	/// @}

	/// @name The select encoder (`automation/walk.cpp`)
	/// @{
	/// @brief A select turn: the owner's next param (five on with SHIFT), the pads held or selected kept; a MIDI
	///        clip's gold knob CC while one is being chosen.
	shell::Result select_turn(int8_t detents, const shell::UiContext& ctx);
	/// @brief SELECT's push: the selection cleared and the menu opened; with SHIFT, pad selection ended before the
	///        settings.
	shell::Result select_push(bool on, const shell::UiContext& ctx);
	/// @}

	/// @brief A vertical turn: an instrument clip's key with Y_ENC held, its colours with SHIFT, else its rows; the
	///        song's key with Y_ENC held in the arrangement.
	shell::Result vertical(int8_t offset, const shell::UiContext& ctx);
	/// @brief CROSS_SCREEN: the arrangement's follow mode toggled on a release with nothing else pressed meanwhile;
	///        the clip contexts' overview and param editor refuse it.
	shell::Result cross_screen(bool on, const shell::UiContext& ctx);

	/// @name The arrangement's sidebar and timeline (`automation/arrangement.cpp`)
	/// @{
	/// @brief A pad of the tracks' sidebar: a status pad mutes, solos with X_ENC held, arms with RECORD or in the
	///        record-arming view; an audition pad on the overview sounds its track; nothing under the VU meter.
	shell::Result track_pad(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @brief The hold the status pad of row @p y is pressed under.
	[[nodiscard]] services::ClipLaunch::ArrangerHold arranger_hold(uint8_t y) const;
	/// @brief The track auditioned from its row let go, the knobs back on the song.
	void end_track_audition();
	/// @brief RECORD pressed or released in the arrangement context: the record-arming view's timer, or its end, as
	///        under the arranger. A press with SAVE held is the stem export's chord: no timer, and its release later
	///        ends nothing. The transport takes RECORD after.
	shell::Result record_button(bool on, const shell::UiContext& ctx);
	/// @brief The record-arming view's timers at @p now_ms, on the arrangement's frame: RECORD's 500 ms (once, and not
	///        with a row auditioned) and the view's blink.
	void arming_tick(uint32_t now_ms);
	/// @brief The view's mode published again when the record-arming view opened or ended since @p was (the UI mode
	///        follows it through the shared view's own hook).
	void arming_follows(bool was);
	/// @brief The view's mode, as `main`'s `currentUIMode` (`origin/main:src/deluge/gui/ui/ui.h`) holds it, to MIDI
	///        learn.
	void publish_mode() const;
	/// @brief One frame of the arrangement under the context (`AutomationArrangement::arrangement_frame`); nothing in
	///        a clip's context. `tick_at` paces it.
	void follow_tick();
	/// @}
	/// @brief The furthest the timeline scrolls and zooms: the clip's, or the arrangement's length and widest zoom.
	[[nodiscard]] bind::TimelineLimits timeline_limits() const;
	/// @brief The rename scene on the MIDI clip's CC the editor shows.
	shell::Result open_cc_rename();
	/// @brief A type button on an instrument clip: the selection cleared, then the track's type through `TrackOps`.
	shell::Result type_button(project::TrackKind kind, bool on);
	/// @brief SCALE on an instrument clip, as the instrument clip screen takes it: a kit's press alerts on KIT's LED;
	///        otherwise LEARN held learns the user scale, SHIFT in scale mode opens the scale list, one row auditioned
	///        takes the root from it, and a plain press holds the scale-button mode (the key shown, the default root
	///        flashing) until its release, which toggles scale mode when the press was short.
	shell::Result scale_button(bool on, const shell::UiContext& ctx);
	/// @brief SCALE's press past the kit's alert, on @p clip @p in_scale mode or out of it.
	void scale_press(project::ClipAddress clip, bool in_scale, const shell::UiContext& ctx);
	/// @brief SCALE's release past the kit's alert: the scale-button mode ended, scale mode toggled by a short press.
	void scale_release(project::ClipAddress clip, bool in_scale, const shell::UiContext& ctx);
	/// @brief The pad row of the one row auditioned; none while no row or several are.
	[[nodiscard]] std::optional<uint8_t> sole_auditioned_y() const;
	/// @brief No note pressed or row auditioned: what legacy's
	///        `currentUIMode == UI_MODE_NONE` (`origin/main:src/deluge/gui/ui/ui.h`) asks of the scene.
	[[nodiscard]] bool idle() const;
	/// @brief No note pressed and the horizontal encoder's button not held, an audition allowed: what legacy's UI
	///        mode none or auditioning (`currentUIMode`, `origin/main:src/deluge/gui/ui/ui.h`) asks of the scene.
	[[nodiscard]] bool idle_but_auditions() const;
	/// @brief Whether the arranger's audition of an arrangement row holds the UI's mode, a row with no track included.
	[[nodiscard]] bool arranger_row_held() const;
	[[nodiscard]] const services::NoteEditSession* session() const {
		return ports_ != nullptr ? ports_->note_session : nullptr;
	}

	[[nodiscard]] views::grid::AutomationGrid::Overview present_overview() const;
	[[nodiscard]] views::grid::AutomationGrid::Editor present_editor() const;
	[[nodiscard]] views::grid::TrackSidebar present_tracks() const;
	/// @brief Whether the note editor shows, folded or not: the sidebar's selected row blinks, and its audition pads
	///        draw as the editor's (`main` keeps the blink through the fold).
	[[nodiscard]] bool in_note_editor() const { return mode() == Mode::Note; }
	/// @brief The note editor's selected row blinking on its audition pad: on at once when the editor opens or its row
	///        changes, then flipping every `services::kRowBlinkMs`; stopped outside the editor.
	void blink_selected_row(widgets::grid::GridFrame& frame);
	/// @brief The instrument clip's sidebar: its rows' mute and audition pads; black for an audio clip.
	[[nodiscard]] views::grid::ClipSidebar present_clip_sidebar() const;
	/// @brief The default root note's flash stepped to @p frame's time, and the next flip's repaint asked for.
	void flash_root(widgets::grid::GridFrame& frame);

	[[nodiscard]] const bind::AutomationFacts* facts() const {
		return ports_ != nullptr ? ports_->automation : nullptr;
	}

	/// @return The host's half of the view's steps, none before the ports are set.
	[[nodiscard]] bind::AutomationRoot* host() const;
	const bind::Ports* ports_ = nullptr;
	services::MidiLearn* learn_ = nullptr;
	services::GlobalControls* controls_ = nullptr;
	const project::Song* model_ = nullptr;
	services::TrackOps track_ops_;
	services::ClipLaunch launch_;

	AutomationContext context_{};
	Editor editor_{};
	bool interpolation_ = true;
	bool pad_selection_mode_ = false;
	bool menu_view_ = false;
	/// The horizontal encoder's button held for the zoom (legacy's `UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON`).
	bool x_holding_ = false;
	/// The fold of every clip but a kit, whose fold is its affect-entire: one flag for them all, never saved.
	bool folded_melodic_ = false;
	/// The folded note editor's held pads. They take no `NoteEditSession` press and set no UI mode.
	std::array<std::optional<FoldPress>, services::kMaxEditPresses> fold_presses_{};
	timeline::TimelineState timeline_{};
	/// The main pads' scroll and zoom slides, from the pads as they last settled.
	widgets::grid::Slides slides_;
	std::optional<uint32_t> blink_anchor_ms_{};
	uint32_t blink_fired_step_ = base::numeric::kMaxOf<uint32_t>;
	/// The note editor's selected row's blink (legacy's `NOTE_ROW_BLINK` timer): stopped while the row does not blink,
	/// the next note editor frame starting it, on.
	services::RowBlink row_blink_{services::kRowBlinkMs};
	services::QuantizeGesture quantize_;
	/// While the last held pad's hold ends, the refresh its end triggers still counts the hold (`main` moves the
	/// knobs' region before leaving its notes-pressed mode).
	bool ending_hold_ = false;
	/// @brief The param editor's screen's lane, value and automation status.
	struct ParamScreen {
		project::ParamAddress address;
		bind::ValueText value;
		bool automated = false;
	};
	/// The held press's screen, kept until the scene's own next input, a change other than a param's write, or the
	/// hold's end: `main` draws a write from outside (a learned CC) only through `displayAutomation`, which a held pad
	/// gates, so the screen and both knob indicators stay on the press's value through it.
	std::optional<ParamScreen> held_screen_;
	/// Whether the held press's screen was let go by the scene's own input, whose gesture set the knob indicators
	/// themselves: `main` draws a press's screen straight (`renderDisplay`), not through `renderOLED`, so a range's two
	/// ends stay on the knob indicators until the hold ends or a change other than a param's write draws the screen
	/// afresh.
	bool indicators_by_input_ = false;
	/// The indicators a gesture set, taken up by the next frame's LEDs.
	std::optional<bind::KnobIndicators> pending_indicators_;
	/// The indicators a gesture last set, declared every frame while the param editor owns the knobs' columns.
	std::optional<bind::KnobIndicators> indicators_shown_;
	/// A CC's rename asked for: the next frame restarts the normal-rate blink, lit, as `main`'s `openUI` restarts it
	/// on the way into `RenameMidiCCUI` (and a refused rename's focus coming back does the same).
	bool restart_normal_blink_ = false;
	/// @brief A value a press or a held knob's turn drew straight while the song plays.
	struct PressScreen {
		project::ParamAddress address;
		int32_t knob = 0;
		/// The lane's value at the knobs' region (the playhead's) as it was drawn.
		std::optional<int32_t> playing_knob;
	};
	/// The value a press drew straight while the song plays (`main`'s `setAutomationParameterValue` →
	/// `renderDisplay`), which stays up, the knob indicators with it, through the hold and after it until the playhead
	/// changes the lane (`displayAutomation` from `View::setKnobIndicatorLevels`), other input comes, or a change other
	/// than a param's write draws the screen afresh.
	std::optional<PressScreen> press_screen_;
	/// @brief The value @p knob drawn straight for @p address while the song plays, as `main`'s press draws it.
	void keep_press_screen(const project::ParamAddress& address, int32_t knob);
	/// @brief The param editor's three lines for @p address's lane, showing @p screen.
	void draw_param_screen(widgets::oled::OledFrame& frame, const project::ParamAddress& address,
	                       const ParamScreen& screen) const;
	/// When the interpolation and pad-selection shortcuts flash next; none while each is not blinking, so the next
	/// frame that blinks it flashes at once.
	std::optional<uint32_t> interpolation_flash_ms_;
	std::optional<uint32_t> pad_selection_flash_ms_;
	/// Whether the interpolation shortcut flashes not at all until `blink_shortcuts` or its toggle starts it again:
	/// `main`'s `initParameterSelection` unsets its timer, and only `blinkShortcuts` or the toggle set it again.
	bool interpolation_blink_off_ = false;
	/// The entry of the root switch running (`open_on`), which its open takes.
	std::optional<bind::AutomationEntry> pending_entry_{};
	/// The context an opening with no entry of its own resumes in: the last opening's, or the host's since.
	bind::AutomationEntry::From resume_from_ = bind::AutomationEntry::From::CLIP;
	/// While a select turn's probability or iterance popup is up: when it comes down, half a second after the turn.
	std::optional<uint32_t> probability_popup_until_ms_;
	/// The kit row the scene last showed: its param editor goes back to the overview when another drum is selected.
	std::optional<bind::LaneOwner> seen_drum_;
	/// A track auditioned from its arrangement row while its audition pad is held: the screen shows its type and
	///        name as the press found them, its type's LED blinking.
	struct TrackAuditionHold {
		project::TrackId track{};
		uint8_t y = 0;
		project::TrackKind kind = project::TrackKind::SYNTH;
		bind::TrackScreen screen{};
		/// The tick the press came in, whose LED frame restarts the blink's phase as legacy's `blinkLed` does at
		/// the press: a press taking over another row's hold of the same type finds the LED already blinking.
		uint32_t pressed_ms = 0;
	};
	std::optional<TrackAuditionHold> track_audition_;
	/// CROSS_SCREEN held with no other button pressed since: its release toggles the follow mode.
	bool cross_screen_alone_ = false;
	/// When a plain SCALE press came in, kept while SCALE is held (the scale-button mode, under which the editors' and
	/// the sidebar's pads take no press): its release toggles scale mode if it comes within the hold time.
	std::optional<uint32_t> scale_pressed_ms_;
	/// SCALE held: the default root note's flash (`main`'s `DEFAULT_ROOT_NOTE` timer).
	services::RowBlink root_flash_{static_cast<uint32_t>(widgets::core::kFlashTime)};
	/// When SCALE pressed on a kit began KIT's alert blink: it blinks for `services::GlobalControls::kAlertMs`, as
	/// `indicator_leds::indicateAlertOnLed` (`origin/main:src/deluge/hid/led/indicator_leds.h`) blinks it.
	std::optional<uint32_t> kit_alert_from_ms_;
	/// @brief Whether KIT's alert blinks at @p now_ms.
	[[nodiscard]] bool kit_alerting(uint32_t now_ms) const;
	/// When the arrangement's next frame is due (none before the first tick): `follow_tick` runs on the frame period.
	std::optional<uint32_t> next_frame_ms_;
	/// @brief The last tick's time: what `next_timer` counts from.
	uint32_t now_ms_ = 0;
};

/// @brief The scene the registry holds at `kAutomationSceneKind`.
AutomationScene& automation_scene();

} // namespace deluge::ui::scenes::automation
