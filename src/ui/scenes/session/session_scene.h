#pragma once

/// @file
/// @brief The session view as a root scene: the song's clips in the rows layout (one clip a row, its status and
///        section pads beside it) or the grid layout (a track a column, a section a row), launched, held, made,
///        cloned and removed from the pads.
///
/// The model is read through `bind::SessionFacts` and changed through `bind::SessionEdits`, `bind::LaunchActions`
/// (through `services::ClipLaunch`, which keeps the status and section pads' holds) and `bind::TrackEdits` (through
/// `services::TrackOps`). The status and section pads take the same-moment path (`claims_live_pad`): a launch is
/// timed at the press, as legacy's `padAction` times it.

#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/bind/ports/vu_meter.h"
#include "ui/scenes/root_kinds.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/services/clip_launch.h"
#include "ui/scenes/services/track_ops.h"
#include "ui/scenes/timeline/timeline.h"

import std.compat;

import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.widgets.core.state;
import deluge.ui.widgets.grid.effects;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.grid.mode_column;
import deluge.ui.widgets.oled.frame;
import deluge.ui.views.grid.playhead;
import deluge.ui.views.grid.session_grid;
import deluge.ui.views.grid.session_rows;
import deluge.ui.views.grid.track_sidebar;
import deluge.ui.views.oled.session_main;
import deluge.ui.shell.gesture;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace deluge::project {
class Song;
}

namespace deluge::ui::scenes::services {
class GlobalControls;
class MidiLearn;
struct LearnTarget;
} // namespace deluge::ui::scenes::services

namespace deluge::ui::scenes::session {

/// @brief The scene's kind (`root_kinds.h`).
inline constexpr deluge::ui::shell::SceneKind kSessionSceneKind = deluge::ui::scenes::root_kind::kSession;

/// @brief The main pads' width and the grid's height.
inline constexpr uint8_t kMainColumns = 16;
inline constexpr uint8_t kRows = 8;
/// @brief The status and section columns of the rows layout.
inline constexpr uint8_t kStatusColumn = 16;
inline constexpr uint8_t kSectionColumn = 17;
/// @brief Legacy's short press: a held clip let go sooner enters it.
inline constexpr uint32_t kShortPressMs = 500;

/// @brief A clip's main pad held in the rows layout (legacy's `UI_MODE_CLIP_PRESSED_IN_SONG_VIEW`).
struct HeldClip {
	project::ClipAddress clip;
	uint8_t x = 0;              ///< where the finger is
	uint8_t y = 0;              ///< the pad pressed
	std::optional<int32_t> row; ///< the clip's row when it is not the pad's (a new clip landed elsewhere)
	[[nodiscard]] int32_t clip_row() const { return row.value_or(y); }
	uint32_t since_ms = 0;    ///< when the press began
	bool with_shift = false;  ///< SHIFT was held at the press: the vertical turn moves the clip's colour
	bool release_acts = true; ///< the release may still enter the clip (legacy's `performActionOnPadRelease`)
};

class SessionScene final : public RootScene {
public:
	void open(const project::Song* model);
	/// @brief As a root view opens it: on the song's record. The session shows every clip, so the current clip it is
	///        given is kept only for the root view's question (`clip()`).
	void open(std::optional<project::ClipAddress> clip, const project::Song* model) override {
		clip_ = clip;
		open(model);
	}
	/// @brief The clip the root view last opened the scene on (the song's current clip then).
	[[nodiscard]] std::optional<project::ClipAddress> clip() const override { return clip_; }
	/// @brief The song's clip scroll and zoom changed under the view (an undo): the rows draw from the song, so there
	/// is
	///        nothing to take.
	void set_ports(const bind::Ports* ports) {
		ports_ = ports;
		launch_.set_ports(ports);
		tracks_.set_ports(ports);
	}
	/// @return The ports it runs over, none before they are set.
	[[nodiscard]] const bind::Ports* ports() const { return ports_; }
	/// @brief The shell's MIDI learn, which held LEARN engages and the song menu's MIDI learn enters through
	///        `enter_midi_learn`; the scene tells it what a pad under learn offers. Not owned; null for none.
	void set_learn(services::MidiLearn* learn) { learn_ = learn; }
	/// @brief The shell's global controls, told the session's mode after each event (legacy's
	///        `currentUIMode` (`origin/main:src/deluge/gui/ui/ui.h`), which `View::buttonAction`'s LOAD, SAVE and
	///        transport arms read): a hold, the arming view, X held or a transition make it a mode of the session's
	/// own. Not owned; null for none.
	void set_controls(services::GlobalControls* controls) { controls_ = controls; }
	/// @brief Every hold ends: no clip, status or section pad held, no arming view.
	void reset();

	/// @name The song menu's two modes over the session (`SongActions`)
	/// @{
	/// @brief MIDI learn from the song menu: the grid in its Launch mode, where a clip's pad learns its launch.
	/// @return False, and nothing changes, while a hold or the arming view is up (`View::startMIDILearn`'s guard).
	bool enter_midi_learn();
	/// @brief Out of the song menu's MIDI learn: the grid's mode as it was.
	void exit_midi_learn();
	/// @brief The macros configured: the grid shown (its scroll kept), its sidebar the eight macros.
	void enter_macros_config();
	/// @brief Out of the macros: the layout as it was before, the grid's mode its default.
	void exit_macros_config();
	/// @brief The macro slot selected for configuring, if any.
	[[nodiscard]] std::optional<uint8_t> selected_macro() const;
	/// @}

	/// @name The session beneath the performance view, which draws and takes the sidebar as the session would
	/// @{
	/// @brief The session's sidebar (the rows' status and section columns, or the grid's section and mode columns) and
	///        the grid's launch playhead over the top row.
	void render_under_performance(widgets::grid::GridFrame& frame);
	/// @brief A sidebar pad, taken as the session takes it (the grid's mode column aside: the view leaves for it).
	shell::Result performance_sidebar_pad(uint8_t x, uint8_t y, bool on, const shell::UiContext& ctx);
	/// @brief The select or vertical encoder, turned as the session turns it.
	shell::Result performance_turn(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @brief Whether a grid pad is held (legacy's `gridFirstPadActive`), which keeps SESSION's release from ending an
	///        arrangement record.
	[[nodiscard]] bool grid_pad_held() const { return grid_first_.has_value(); }
	/// @}

	[[nodiscard]] shell::SceneKind kind() const override { return kSessionSceneKind; }
	/// @return ClipHeld while a clip's pad is held.
	[[nodiscard]] shell::Gestures gestures() const override {
		shell::Gestures held;
		held.set(shell::Gesture::ClipHeld, held_.has_value());
		return held;
	}
	[[nodiscard]] RootFacts root_facts() const override;
	/// @return The song's VU meter, which takes the sidebar while it shows; none without ports.
	[[nodiscard]] bind::VuMeter* vu_port() const { return ports_ != nullptr ? ports_->vu_meter : nullptr; }
	void root_focus_regained() override;
	/// @brief The session view's graphics routine: the host's half, then the VU meter sampled and the sidebar drawn
	///        again when it shows, goes or moves a pad.
	void root_frame() override;
	/// @brief The resting screen draws the tempo and the root note and scale as they stand.
	[[nodiscard]] bool draws_song_readout(shell::SongReadout /*what*/) const override { return true; }
	/// @brief The rows layout's status and section columns: a launch, an arm or a section's arming lands at the press.
	[[nodiscard]] bool claims_live_pad(uint8_t x, uint8_t y) const override;
	void render_oled(shell::SurfaceRole role, widgets::oled::OledFrame& frame) override;
	void render_grid(widgets::grid::GridFrame& frame) override;
	/// @brief The VU meter over the sidebar while it shows (`SessionView::renderSidebar`); a sidebar drawn without it
	///        forgets its rows, so its next showing draws it whatever the level.
	void render_vu_meter(widgets::grid::GridFrame& frame);
	void leds(widgets::core::LedFrame& frame) override;
	shell::Result handle(const shell::UiEvent& event, const shell::UiContext& ctx) override;
	bool on_enter(const shell::SceneId& id) override;
	/// @brief Input back after a UI over the view took it (`SessionView::focusRegained`): a clip held then is held no
	///        more (`selectedClipYDisplay = 255`, `setCentralLEDStates`), nor a grid press or a status or section pad,
	///        their releases having gone to that UI.
	void on_resume() override;
	[[nodiscard]] bool occludes_grid() const override { return true; }
	/// @brief Legacy's `getGreyoutColsAndRows`: in the record-arming view every column but the status column, over
	///        the rows whose clip is not record-armed; while the arrangement plays, the sidebar.
	[[nodiscard]] widgets::grid::GreyoutMask greyout_mask() const override;
	[[nodiscard]] std::optional<uint32_t> next_timer() const override;
	/// @brief Woken every frame while the song plays: the tick squares move with it.
	[[nodiscard]] bool frame_driven() const override;
	/// @brief The timers, a new track landing, and the screen following a linear recording.
	void tick(uint32_t dt_ms) override;
	void tick_at(uint32_t now_ms, uint32_t dt_ms) override;

	[[nodiscard]] const std::optional<HeldClip>& held_clip() const { return held_; }
	/// @brief Whether MIDI learn is on, held LEARN's or the song menu's.
	[[nodiscard]] bool learning() const;
	/// @brief No hold, no arming view, X not held, not learning: legacy's `UI_MODE_NONE`.
	[[nodiscard]] bool idle() const;
	/// @brief Whether a stem export runs, not yet cancelled or finished (`main`'s `StemExport::processStarted`).
	[[nodiscard]] bool stem_export_running() const;
	/// @brief The arranger's pressed instance handed over as the rows layout's held clip (legacy's writes into the
	///        session's held-clip fields after `goToSongView`): @p clip held by the pad (@p x, @p y), on row @p row,
	///        its release doing nothing more.
	void take_held_clip(project::ClipAddress clip, uint8_t x, uint8_t y, int32_t row) {
		hold(HeldClip{.clip = clip, .x = x, .y = y, .row = row, .since_ms = now_ms_, .release_acts = false});
	}
	/// @brief The held clip's release does nothing more (legacy's `performActionOnPadRelease = false`, which the
	///        playback side and the gold knobs set once the press has been used).
	void keep_press_from_acting() {
		if (held_) {
			held_->release_acts = false;
		}
	}
	/// @brief The session's pads as the scene draws them now, main and sidebar, for a transition into or out of a clip
	///        (legacy's `renderMainPads` and `renderSidebar` into
	///        `PadLEDs::imageStore` (`origin/main:src/deluge/hid/led/pad_leds.h`), and `renderRow` for one row of the
	/// rows layout's collapse).
	[[nodiscard]] gfx::grid::PadGrid transition_pads();
	/// @param with_cells Whether the main pads' cells are worked out (none under the performance view, whose they are).
	[[nodiscard]] views::grid::SessionGrid present_grid(bool with_cells = true) const;
	/// @brief The playhead: in the grid, the launch countdown over the top row (legacy's
	///        `potentiallyRenderClipLaunchPlayhead`, with the community setting on); in the rows, each clip's tick
	///        square where it plays (`SessionView::graphicsRoutine`).
	[[nodiscard]] views::grid::Playhead present_playhead() const;
	/// @brief The launch countdown over the top row alone, in either layout (what the performance view shows of it).
	[[nodiscard]] views::grid::Playhead present_launch_playhead() const;
	/// @brief The rows layout as the present step draws it.
	/// @param[out] loading Set when a row on screen is not whole yet (its samples are still being read).
	[[nodiscard]] views::grid::SessionRows present_rows(bool& loading) const;
	/// @brief Clip @p c's single row on the rows layout: an audio clip's waveform (or a pending overdub's red) from its
	///        picture, an instrument clip's notes composited, each greyed past its end.
	/// @param[out] loading Set when the row is not whole yet.
	[[nodiscard]] std::array<gfx::Color, kMainColumns> clip_row_pads(const bind::SessionClipFact& c,
	                                                                 bool& loading) const;
	/// @brief The rows layout's sidebar alone.
	[[nodiscard]] views::grid::TrackSidebar present_rows_sidebar() const;
	/// @brief Main's screen as the present step draws it.
	[[nodiscard]] views::oled::SessionMain present_oled() const;

	/// @brief Every row whose clip does not play @p track, as a mask from the bottom row
	///        (`SessionView::getGreyedOutRowsNotRepresentingOutput`): what the audio input selector over the rows
	///        greys.
	[[nodiscard]] uint32_t rows_not_showing(std::optional<project::TrackId> track) const override;

private:
	shell::Result dispatch(const shell::UiEvent& event, const shell::UiContext& ctx);
	shell::Result pad(uint8_t x, uint8_t y, bool on, const shell::UiContext& ctx);
	shell::Result main_pad(uint8_t x, uint8_t y, bool on, const shell::UiContext& ctx);
	shell::Result grid_pad(uint8_t x, uint8_t y, bool on, const shell::UiContext& ctx);
	shell::Result grid_section_pad(uint8_t y, bool on, const shell::UiContext& ctx);
	shell::Result grid_launch_pad(uint8_t x, uint8_t y, bool on, const shell::UiContext& ctx);
	shell::Result grid_edit_pad(uint8_t x, uint8_t y, bool on, const shell::UiContext& ctx);
	/// @brief A Launch-mode press of @p clip: solo with X_ENC held, a record arm with RECORD held or in the arming
	/// view,
	///        otherwise a launch or stop (at once with SHIFT).
	void grid_toggle_arming(project::ClipAddress clip, bool immediate, const shell::UiContext& ctx);
	/// @brief The grid's track at column @p x (none past the tracks), and the section at row @p y.
	[[nodiscard]] std::optional<uint32_t> grid_track_at(uint8_t x) const;
	[[nodiscard]] int32_t grid_section_at(uint8_t y) const;
	[[nodiscard]] std::optional<bind::SessionClipFact> grid_clip_at(uint8_t x, uint8_t y) const;
	void grid_select(project::ClipAddress clip, const shell::UiContext& ctx);
	void grid_end_press();
	void grid_default_mode();
	/// @brief The grid's selected-clip pulse on the scene's clock (`SessionView::gridPulseSelectedClip` on its timer):
	///        started whenever the grid shows with the view current, one step each time its 50 ms come due.
	void advance_pulse();
	void pulse_step();
	/// @brief Stop the pulse, forgetting its clip and colour (`gridStopSelectedClipPulsing`).
	void stop_pulse();
	void restart_pulse(project::ClipAddress clip);
	/// @brief New Clip Type opened from the grid's new-track pad (@p x, @p y), when the column before it holds a track.
	/// @return Whether it opened.
	bool open_new_track_picker(uint8_t x, uint8_t y, bool enter);
	/// @brief Input while New Clip Type is up: the SELECT turn moves it, SELECT or a type button chooses, BACK backs
	/// out,
	///        the pad's release chooses the option shown.
	shell::Result picker_event(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @brief The picker's choice, made while its pad is held: the clip made on a new track, or its preset asked for.
	///        @p released: the choice is the pad's release, which ends the press once the clip is made.
	void choose_new_track(project::TrackKind kind, bool released, const shell::UiContext& ctx);
	/// @brief A grid new track's clip, made: it plays (Edit) or may (Launch), is selected and held by its pad. A pad
	/// let
	///        go already ends the hold after (`main`'s order: the tail, then the release's end).
	void land_grid_track(project::ClipAddress clip, bool enter, bool shift, uint8_t x, uint8_t y);
	/// @brief "COPY CLIPS" up until something takes it down: a second pad is held for a copy.
	void show_copy_clips();
	/// @brief The held clip copied to the grid's pad (@p x, @p y).
	void grid_copy(uint8_t x, uint8_t y);
	shell::Result button(const shell::UiEvent& event, const shell::UiContext& ctx);
	shell::Result turn(const shell::UiEvent& event, const shell::UiContext& ctx);
	shell::Result select_press(const shell::UiContext& ctx);
	/// @brief CLIP SETTINGS over the session for @p clip.
	shell::Result open_clip_settings(project::ClipAddress clip);
	/// @brief The rows layout's horizontal turn: the clip timeline zoomed with X held, otherwise scrolled, as legacy's
	///        `TimelineView::horizontalEncoderAction` does for the session.
	shell::Result rows_horizontal(int8_t offset, const shell::UiContext& ctx);
	/// @brief The zoom level's popup (`displayZoomLevel`), up until X is let go.
	void show_zoom() const;
	/// @brief The scroll position's popup (`displayScrollPos`).
	void show_scroll_position(int32_t x_scroll) const;
	/// @brief The clip on row @p y, by the rows scroll; none past the session's ends.
	[[nodiscard]] std::optional<bind::SessionClipFact> clip_on_row(uint8_t y) const;
	[[nodiscard]] services::ClipLaunch::Around around() const;
	/// @brief @p held becomes the held clip: the song's current clip, its knobs on the encoders.
	void hold(const HeldClip& held);
	/// @brief The hold ends: the knobs back on the song.
	void end_held_clip();
	/// @brief The held clip's tap: into its view (refused while the arrangement records).
	void enter_held_clip();
	/// @brief A pending synth or kit that has landed in its row takes its press: held while the pad is down, entered
	///        after a tap onto an idle session, nothing after a long press let go.
	void land_pending_track();
	/// @brief The rows' screen moved on to a linear recording past its right edge, and back when it ends.
	void follow_linear_recording();
	/// @brief The time-based state moved on to `now_ms_`: a landed track taken, a linear recording followed, the
	///        launches' timers and the selected clip's pulse stepped.
	void advance();
	shell::Result session_button(bool on, const shell::UiContext& ctx);
	/// @name MIDI learn and the macros (`session/learn.cpp`)
	/// @{
	/// @brief Learn's flash is in its on phase.
	[[nodiscard]] bool learn_flash() const;
	/// @brief @p target is what learn holds.
	[[nodiscard]] bool learning(const services::LearnTarget& target) const;
	/// @brief A rows pad under learn: a status pad its clip's launch, a section pad its section, a main pad its
	///        track's input (an audio track's input selector instead).
	shell::Result learn_rows_pad(uint8_t x, uint8_t y, bool on);
	/// @brief A grid pad under learn, by the mode: a section pad its section in Launch; a clip's pad its launch from
	///        the song menu, otherwise its track's input.
	shell::Result learn_grid_pad(uint8_t x, uint8_t y, bool on);
	/// @brief Held learn on @p clip's track: its MIDI input learned, or an audio track's input selector opened.
	shell::Result learn_track_input(const bind::SessionClipFact& clip, bool on);
	/// @brief A grid pad in the macros mode: the sidebar selects a slot, a clip's pad assigns it or cycles its kind.
	shell::Result macros_pad(uint8_t x, uint8_t y, bool on);
	/// @}
	[[nodiscard]] bind::RootViews* root_views() const { return ports_ != nullptr ? ports_->root_views : nullptr; }
	[[nodiscard]] bind::SessionEdits* edits() const { return ports_ != nullptr ? ports_->session_edits : nullptr; }
	[[nodiscard]] const bind::SessionFacts* facts() const { return ports_ != nullptr ? ports_->session : nullptr; }

	const bind::Ports* ports_ = nullptr;
	const project::Song* model_ = nullptr;
	std::optional<project::ClipAddress> clip_; ///< what the root view opened the scene on
	services::ClipLaunch launch_;
	services::TrackOps tracks_;
	std::optional<HeldClip> held_;
	std::optional<project::TrackKind> last_created_; ///< the kind of the last clip an empty row made
	/// @brief An empty row's synth or kit, its preset still being acquired: the press, which the clip takes when it
	///        lands (legacy's `newTrackPress_` and `completeNewTrack`).
	struct PendingTrack {
		uint8_t x = 0;
		uint8_t y = 0;
		int32_t index = 0;                   ///< the session index pressed
		std::vector<uint32_t> tracks_before; ///< the tracks at the press: the landing is a clip on a new one
		uint32_t since_ms = 0;
		bool with_shift = false;
		bool down = true;    ///< the pad is still pressed
		bool tapped = false; ///< it was let go within a tap
		project::TrackKind kind = project::TrackKind::SYNTH;
	};
	std::optional<PendingTrack> pending_track_;
	/// @brief The session's clips as the present steps read them: fetched once at a render's start and read from there
	///        until it ends, asked afresh outside one.
	[[nodiscard]] const std::vector<bind::SessionClipFact>& clips_now() const;
	mutable std::vector<bind::SessionClipFact> clips_now_;
	bool rendering_ = false; ///< inside a render, which fetched `clips_now_`
	/// @brief New Clip Type, up while the grid's new-track pad that opened it is held (legacy's
	/// `UI_MODE_CREATING_CLIP`):
	///        its option, the window's first row, and what the clip will be once a type is chosen.
	struct NewTrackPicker {
		bool enter = false; ///< the Edit mode's (the clip plays and the pad holds it) or the Launch mode's (selected)
		uint8_t x = 0;
		uint8_t y = 0;
		uint8_t section = 0;
		uint8_t option = 0; ///< Audio, Synth, Kit, MIDI, CV
		uint8_t first = 0;  ///< the window's first row (`scrollPos`)
	};
	std::optional<NewTrackPicker> picker_;
	/// @brief A grid new track's synth or kit, its preset being read: what the clip does once it lands.
	struct PendingGridTrack {
		bool enter = false;
		uint8_t x = 0;
		uint8_t y = 0;
		uint8_t section = 0;
		bool released = false; ///< its pad let go before the clip landed: the hold the landing enters ends
		bool shift = false;
		project::TrackKind kind = project::TrackKind::SYNTH;
		std::vector<uint32_t> tracks_before; ///< the tracks at the choice: the landing is a clip on a new one
	};
	std::optional<PendingGridTrack> pending_grid_track_;
	widgets::core::ScrollText picker_row_{};
	widgets::core::ScrollText picker_footer_{};
	/// @name The grid layout's state (legacy's `gridFirstPressed*`, `gridSecondPressed*`, `gridMode*`, the pulse).
	/// @{
	struct Press {
		uint8_t x = 0;
		uint8_t y = 0;
	};
	std::optional<Press> grid_first_;
	std::optional<Press> grid_second_;
	widgets::grid::GridMode grid_mode_ = widgets::grid::GridMode::Edit;
	widgets::grid::GridMode grid_mode_selected_ = widgets::grid::GridMode::Edit;
	bool grid_mode_used_ = false;
	bool pulse_running_ = false; ///< legacy's `gridSelectedClipPulsing`
	std::optional<project::ClipAddress> pulse_clip_;
	gfx::Color pulse_colour_{};
	int32_t pulse_progress_ = 0;
	bool pulse_forward_ = false;
	uint32_t pulse_due_ms_ = 0;
	std::array<uint8_t, kRows> flashed_ticks_ = {255, 255, 255, 255, 255, 255, 255, 255}; ///< the playhead's latch
	std::optional<std::pair<int32_t, int32_t>> vu_rows_; ///< the VU meter's rows last drawn; none while it is not
	/// @}
	/// @name MIDI learn and the macros
	/// @{
	services::MidiLearn* learn_ = nullptr;
	services::GlobalControls* controls_ = nullptr;
	bool learning_from_menu_ = false;                                           ///< the song menu's MIDI learn is up
	widgets::grid::GridMode mode_before_learn_ = widgets::grid::GridMode::Edit; ///< restored on its exit
	bool grid_before_macros_ = false;           ///< the layout restored on the macros' exit
	int8_t selected_macro_ = -1;                ///< the slot configured, or -1
	std::array<bool, kRows> macro_pads_held_{}; ///< the macros column's pads down
	/// @}
	timeline::TimelineState timeline_{}; ///< the rows' clip timeline, adopted from the song at each turn
	bool session_held_ = false;          ///< SESSION is down: SELECT switches the layout
	bool session_used_ = false;          ///< SESSION's hold switched the layout, so its release goes nowhere
	bool x_enc_held_ = false;
	bool blink_restart_ = false; ///< a hold began: the LEDs' shared blink restarts
	/// The clip whose track type LED blinks: the held one's, kept past a tap into it until a hold ends the
	/// way `clipPressEnded` ends it.
	std::optional<project::ClipAddress> type_led_clip_;
	bool record_held_ = false;
	uint32_t now_ms_ = 0;
	widgets::core::ScrollText name_scroll_{};
	widgets::core::ScrollText info_scroll_{};
};

SessionScene& session_scene();

} // namespace deluge::ui::scenes::session
