#pragma once

/// @file
/// @brief The arranger as a root scene: each pad row a track of the song, its instances in time across the main pads,
///        its status and audition pads beside them; instances made, held, resized, deleted, cloned white, cycled
///        through the track's sections and entered from the pads.
///
/// The arrangement is read through `bind::ArrangementRows` and changed through `bind::ArrangementEdits` by track and
/// instance id; the clip a new instance takes is read from `bind::SessionFacts` and the clips' records. The status
/// column takes the same-moment path (`claims_live_pad`): a mute lands at the press, as `main` lands it.
/// The screen is main's: the session's resting screen, or the held track's or instance's names.

#include "base/notify/dirty_set.h"
#include "project/clip_address.h"
#include "project/device_settings.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "ui/scenes/arranger/arranger_state.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/services/clip_launch.h"
#include "ui/scenes/services/playback_edges.h"
#include "ui/scenes/services/track_ops.h"

import std.compat;

import deluge.ui.gfx.grid.pad_grid;
import deluge.base.containers.fixed_vector;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.widgets.core.state;
import deluge.ui.widgets.grid.columns;
import deluge.ui.widgets.grid.effects;
import deluge.ui.widgets.grid.frame;
import deluge.ui.widgets.grid.instance_row;
import deluge.ui.widgets.grid.slides;
import deluge.ui.widgets.oled.frame;
import deluge.ui.views.grid.arrangement;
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
} // namespace deluge::ui::scenes::services

namespace deluge::ui::scenes::arranger {

/// @brief The main pads' width and the grid's height.
inline constexpr uint8_t kMainColumns = 16;
inline constexpr uint8_t kRows = 8;
/// @brief The status and audition columns.
inline constexpr uint8_t kStatusColumn = 16;
inline constexpr uint8_t kAuditionColumn = 17;
/// @brief The short press: a held instance let go sooner is deleted (its head) or entered (its body).
inline constexpr uint32_t kShortPressMs = 500;

class ArrangerScene final : public RootScene {
public:
	/// @brief As a root view opens it: on the song's record. The arranger shows every track, so the current clip it is
	///        given is kept only for the root view's question (`clip()`).
	void open(std::optional<project::ClipAddress> clip, const project::Song* model) override;
	/// @brief The clip the root view last opened the scene on (the song's current clip then).
	[[nodiscard]] std::optional<project::ClipAddress> clip() const override { return clip_; }
	/// @brief The arrangement's scroll and zoom changed under the view (an undo): the rows are filled again.
	void navigation_restored() override { refresh_rows(); }
	void set_ports(const bind::Ports* ports) {
		ports_ = ports;
		launch_.set_ports(ports);
		launch_.share_arming(ports != nullptr ? ports->record_arming : nullptr);
		track_ops_.set_ports(ports);
	}
	/// @return The ports it runs over, none before they are set.
	[[nodiscard]] const bind::Ports* ports() const { return ports_; }
	/// @brief The shell's MIDI learn. Not owned; null for none.
	void set_learn(services::MidiLearn* learn) { learn_ = learn; }
	/// @brief The shell's global controls, told the arranger's mode after each event. Not owned; null for none.
	void set_controls(services::GlobalControls* controls) { controls_ = controls; }
	/// @brief Every hold ends, with nothing done on the model: no instance, track or status pad held, and RECORD taken
	///        as up.
	void reset();
	/// @brief Which track each row shows, read again from the arrangement's row scroll. The rows are filled where
	///        `main` fills them (the view opened or its focus back, a scroll, a track made or removed, an undo), not
	///        on every change to the song: a track converted under the view keeps its row until then. A new track
	///        still to land is forgotten: read with the rows, it lands unheld, and no later track takes its place.
	void refresh_rows();

	[[nodiscard]] shell::SceneKind kind() const override { return kArrangerSceneKind; }
	/// @return A track's audition pad held.
	[[nodiscard]] shell::Gestures gestures() const override {
		shell::Gestures held;
		held.set(shell::Gesture::ArrangementRowHeld, held_track_.has_value());
		return held;
	}
	[[nodiscard]] RootFacts root_facts() const override;
	void root_focus_regained() override;
	void root_frame() override { frame_following(true); }
	/// @brief A frame of the arranger's: the compressor's LEDs and the VU meter, the follow's step (@p follow) and the
	///        frame's tick squares while the cursor flashes, and the screen again for the tempo it shows. Under another
	///        root that draws the arrangement, the follow steps only in the modes it follows in there.
	void frame_following(bool follow);
	/// @brief The song's screen draws the root note and scale always, and the tempo except under an instance held
	///        alone, where the tempo is the held position's and shows as a popup. `origin/main:src/deluge/playback/
	///        playback_handler.cpp` `displayTempoBPM` compares the whole UI mode with the hold's, so a stutter the
	///        knobs hold over it (a further mode bit) puts the tempo on the screen again.
	[[nodiscard]] bool draws_song_readout(shell::SongReadout what) const override;
	/// @brief The status column: a mute, solo or arm lands at the press.
	[[nodiscard]] bool claims_live_pad(uint8_t x, uint8_t y) const override;
	void render_oled(shell::SurfaceRole role, widgets::oled::OledFrame& frame) override;
	/// @brief The pads, then the tick squares over them as `main`'s pad driver paints them: last.
	void render_grid(widgets::grid::GridFrame& frame) override;
	void leds(widgets::core::LedFrame& frame) override;
	shell::Result handle(const shell::UiEvent& event, const shell::UiContext& ctx) override;
	bool on_enter(const shell::SceneId& id) override;
	/// @brief The view left for another: every hold ends without acting, as the view's mode goes with it.
	void on_exit() override;
	/// @brief Input back after a UI over the view took it: the rows are filled again.
	void on_resume() override;
	[[nodiscard]] bool occludes_grid() const override { return true; }
	/// @brief The record-arming view: every column but the status column, over the rows whose track is not armed.
	[[nodiscard]] widgets::grid::GreyoutMask greyout_mask() const override;
	[[nodiscard]] std::optional<uint32_t> next_timer() const override;
	/// @brief Woken every frame while the arrangement plays: the tick squares and a recording's tail move with it.
	[[nodiscard]] bool frame_driven() const override;
	void tick(uint32_t dt_ms) override;
	void tick_at(uint32_t now_ms, uint32_t dt_ms) override;
	void on_model_changed(const base::notify::DirtySet& dirty) override;

	/// @name What the root and the code outside the view ask of it
	/// @{
	/// @brief The session's held clip handed over as the arranger's held instance (SESSION with a clip held): its
	///        instance @p instance on @p track, just placed as @p placed says, held by the pad (@p x, @p y), its
	///        release doing nothing more, then moved back under the pad where it may go (or left blinking where it
	///        landed).
	void take_held_instance(project::TrackId track, project::InstanceId instance, uint8_t x, uint8_t y,
	                        const bind::ArrangementPlacement& placed);
	/// @brief The way into the held instance's clip did not begin (its clip gone before the host could open it): the
	///        hold ends.
	void clip_entry_refused();
	/// @brief The held track now plays another clip: the knobs go to the track again.
	void refresh_held_track_knobs();
	/// @brief The arrangement slid to @p x_scroll (undo's scroll), when it moves by more than a square.
	/// @return Whether it slides; otherwise nothing changed.
	bool slide_scroll_to(int32_t x_scroll);
	/// @brief The arrangement's scroll set to @p x_scroll, its zoom already changed from @p zoom_before (undo's zoom),
	///        and the change slid when @p slide.
	void slide_zoom_to(int32_t x_scroll, uint32_t zoom_before, bool slide);
	/// @brief The sidebar as the scene draws it now, for a root that draws the arranger's sidebar beside its own pads
	///        (the automation view's arranger context).
	[[nodiscard]] gfx::grid::PadGrid sidebar_pads() const;
	/// @brief Whether the held instance's tap has asked for its clip's view, which has not opened yet: its screen and
	///        blink stay up, but the hold no longer acts as one.
	[[nodiscard]] bool entering_clip() const { return entering_; }
	/// @brief Whether an instance or a track's audition pad is held.
	[[nodiscard]] bool holding_row() const { return held_instance_.has_value() || held_track_.has_value(); }
	/// @brief The clip MIDI follow acts on: the held instance's, or the held track's first clip.
	[[nodiscard]] std::optional<project::ClipAddress> clip_for_selection() const;
	[[nodiscard]] const LastInteraction& last_interaction() const { return last_; }
	/// @brief Whether an instance is held and nothing more: X held over the hold makes it a mode of its own, in which
	///        the tempo shown and edited is the song's and the song's screen shows.
	[[nodiscard]] bool holding_instance_alone() const { return held_instance_.has_value() && !x_enc_mode_; }
	/// @brief The held instance's pressed column, where the tempo is shown and edited while the instance is held
	///        alone; none otherwise.
	[[nodiscard]] std::optional<uint8_t> pressed_x() const;
	/// @brief Every hold ends as a release that does nothing ends it: the playback and the transitions end them so.
	void exit_sub_mode();
	/// @brief Each frame while the flash cursor shows (the root view's graphics routine, under the automation view's
	///        arrangement context too): the screen follows the play cursor when @p follow, then the tick squares the
	///        frame shows are chosen (`present_ticks`), as `main`'s view sends them to the pad driver once a frame.
	void frame_ticks(bool follow);
	/// @brief The tick squares the last frame chose, which the pads show until the next: none until one has, and none
	///        again once playback stops.
	[[nodiscard]] const std::array<widgets::grid::TickSquare, kRows>& shown_ticks() const { return shown_ticks_; }
	/// @brief Each frame while the scene's view is shown: the VU meter sampled, and the sidebar drawn again when it
	///        shows, goes or moves a pad (the knobs' mode buttons show and hide it outside the scene's input).
	void follow_vu_meter();
	/// @brief Playback has stopped: a followed arrangement's screen goes back to where its playback began, or to the
	///        cursor's screen there when that lies further than the near bound from it; sliding only while the view
	///        is @p shown (the current UI).
	void playback_ended(bool shown) override;
	/// @brief The root drew its whole screen (`renderUIsForOled`): the names a gesture drew give way (a held
	///        instance's to the resting screen, a landed track's to the held track's own, a held track's under X to the
	///        resting screen), the tempo under a held instance is drawn as it stands, and a stem export that began or
	///        ended since the screen was last drawn is drawn.
	/// @return Whether the screen changed.
	bool whole_screen_rendered(uint32_t now_ms) override;
	/// @brief Whether a whole-screen render since the last call drew the song's resting screen afresh, its tempo with
	///        it: not one the scene asked for itself, nor one that drew a stem export or a held track's names. The root
	///        view's graphics routine takes the tempo it shows from there, as `main`'s session screen does.
	[[nodiscard]] bool take_song_screen_rendered() { return std::exchange(song_screen_rendered_, false); }
	/// @brief The zoom and scroll slides end at once, the view drawn settled.
	void finish_slides();
	/// @brief The held instance's release does nothing more: the press has been used (a PLAY, a gold knob).
	void keep_press_from_acting() {
		if (held_instance_) {
			held_instance_->release_acts = false;
		}
	}
	/// @}

	/// @name The arranger beneath the performance view, which draws and takes the sidebar as the arranger would
	/// @{
	/// @brief The sidebar: each row's status and audition pads; dark while the VU meter takes it, which the view draws
	///        over it.
	void render_under_performance(widgets::grid::GridFrame& frame);
	/// @brief A sidebar pad, taken as the arranger takes it.
	shell::Result performance_sidebar_pad(uint8_t x, uint8_t y, bool on, const shell::UiContext& ctx);
	/// @brief The select or vertical encoder, turned as the arranger turns it.
	shell::Result performance_turn(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @brief X pressed (@p on) or let go under the view, which holds it as the arranger's X hold: a status pad then
	///        solos its track, an audition pad does nothing, and a held track's pad is drawn unpressed.
	void performance_x_button(bool on) { x_enc_mode_ = on; }
	/// @brief Whether a held track's names are on the screen: a track's audition pad pressed draws them, and the view's
	///        own whole-screen draw ends them.
	[[nodiscard]] bool names_under_performance() const { return held_track_.has_value() && names_drawn_; }
	/// @brief The held track's names, as the arranger's screen draws them, when `names_under_performance`.
	/// @return Whether they were drawn.
	bool render_names_under_performance(widgets::oled::OledFrame& frame);
	/// @brief The view drew its whole screen (`whole_screen_rendered`): a held track's names give way, unless the draw
	///        is the one a landing asked for.
	/// @return Whether the screen changed.
	bool names_end_under_performance();
	/// @brief The view drew a whole screen it asked for itself: a landing's ask for one is spent with it.
	void own_render_seen() { own_render_pending_ = false; }
	/// @brief The view drew over a held track's names (an FX display, its own display after a knob turn).
	/// @return Whether names were showing.
	bool hide_names_under_performance() { return std::exchange(names_drawn_, false) && held_track_.has_value(); }
	/// @brief The type LEDs a track's names leave: lit while a track is held, or while one that landed after its pad
	///        was let go blinks its type, as the arranger's own LEDs show them.
	struct TypeLeds {
		bool shown = false;                           ///< a track's names' LEDs, KEYBOARD out
		std::optional<project::TrackKind> blinking{}; ///< the type that blinks (none for an audio track)
	};
	[[nodiscard]] TypeLeds type_leds_under_performance() const;
	/// @brief Whether a hold began since the last call: the LEDs' shared blink restarts.
	[[nodiscard]] bool take_blink_restart() { return std::exchange(blink_restart_, false); }
	/// @brief The performance view opened over the arranger: the rows at its scroll, no track held, no type blinking,
	///        no X held.
	void performance_entered();
	/// @brief The performance view left over the arranger: X, the names, a held instance and a track still acquiring
	///        its preset go, and no type blinks. A held track's hold and audition end too, unless the view leaves for
	///        the arranger's own scene (`carry_track_hold`), whose pad release then ends them, as main's mode does.
	void performance_left();
	/// @brief The performance view is leaving for the arranger's own scene: a held track's hold and audition go on
	///        into it at `performance_left`.
	void carry_track_hold() { hold_carries_ = true; }
	/// @brief The performance view's leave is over: a carry it asked for and no leave took ends.
	void carry_ended() { hold_carries_ = false; }
	/// @}

	[[nodiscard]] Mode mode() const;
	/// @brief Whether an undo or redo must wait: any mode but a track's audition (an instance held, the record-arming
	///        view, LOAD or SAVE held, MIDI learn, a stem export), or the way into a clip under way. The root view
	///        answers the reversion's gate with it.
	[[nodiscard]] bool refuses_reversion() const override;
	/// @brief Whether recording may not be toggled now: a hold, X held, SAVE's hold, or the record-arming view (but for
	///        RECORD's own release, which ends the view first). The root view answers the transport's record arm with
	///        it.
	[[nodiscard]] bool refuses_record_toggle() const override;
	[[nodiscard]] const std::optional<HeldInstance>& held_instance() const { return held_instance_; }
	[[nodiscard]] const std::optional<HeldTrack>& held_track() const { return held_track_; }
	/// @brief Every row but the first that shows @p track, as a mask from the bottom row: what a UI over the view about
	///        that track greys.
	[[nodiscard]] uint32_t rows_not_showing(std::optional<project::TrackId> track) const override;
	/// @brief The track each row shows, bottom up.
	[[nodiscard]] const std::array<std::optional<project::TrackId>, kRows>& rows() const { return rows_; }

	/// @name The present step (`arranger/present.cpp`)
	/// @{
	/// @brief The pads: each row's instances at the scroll and zoom, and the sidebar (`present_sidebar`).
	[[nodiscard]] views::grid::Arrangement present_grid() const;
	/// @brief The sidebar from the tracks' facts: each row's status pad and its audition pad; dark while the VU meter
	///        takes it.
	[[nodiscard]] views::grid::TrackSidebar present_sidebar() const;
	/// @brief The tick squares the root view sends beside the frame, which the pad driver paints over it (and keeps
	///        while another view draws, until it sends its own): while the arrangement plays and no transition runs,
	///        each row's column of the play position, none on a row that does not solo while another does; each row's
	///        colour red recording, muted muted. None while the flash cursor is off.
	[[nodiscard]] std::array<widgets::grid::TickSquare, kRows> present_ticks() const;
	/// @brief The flash cursor setting (`pads/playCursor`).
	[[nodiscard]] project::FlashCursor flash_cursor() const;
	/// @brief Main's screen: a running stem export's count, the held track's names, the held instance's names and clip
	///        line, otherwise the session's resting screen.
	/// @note Not const: the resting screen takes the tempo a whole-screen render made due.
	[[nodiscard]] views::oled::SessionMain present_oled();
	/// @}

private:
	/// @brief Open the audio input selector for @p track over the view, its rows not showing the track greyed
	///        (`AudioInputSelector`, which `ArrangerView`'s learn arm opened).
	shell::Result open_audio_input(project::TrackId track);
	/// @brief The arrangement's pads and its tracks' sidebar, under the tick squares.
	void render_pads(widgets::grid::GridFrame& frame);
	shell::Result dispatch(const shell::UiEvent& event, const shell::UiContext& ctx);
	shell::Result button(const shell::UiEvent& event, const shell::UiContext& ctx);
	shell::Result turn(const shell::UiEvent& event, const shell::UiContext& ctx);
	shell::Result status_pad(uint8_t y, bool on, const shell::UiContext& ctx);

	/// @name The tracks (`arranger/track_gestures.cpp`)
	/// @{
	/// @brief An audition pad: its track held and auditioned, a new track made on an empty row, or under MIDI learn
	///        the track's input learned (an audio track's input chosen instead).
	shell::Result audition_pad(uint8_t y, bool on);
	/// @brief The buttons a held track takes (its type, deletion, conversion), RECORD (the arming view's timer, and
	///        with SAVE held a stem export), and every button while a stem export runs. None for the rest.
	[[nodiscard]] std::optional<shell::Result> track_button(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @brief The vertical turn: with Y_ENC held a transpose; otherwise the rows scrolled, a held track moved with
	///        them.
	shell::Result vertical_turn(int8_t offset, const shell::UiContext& ctx);
	/// @brief The main pads while a track is held: the NAME pad opens the rename of its name.
	void held_track_pad(uint8_t x, uint8_t y, bool on);
	/// @brief The song's tracks changed: a track that replaced another (a new type, a preset, a conversion) takes its
	///        rows and its hold, a new track lands on its row and is auditioned while its pad is down, and any other
	///        change fills the rows again.
	/// @param from_output_changed The change comes with `Dirty::OutputChanged`: a track that appears alone, one no
	///        pad made, is a take's new output, and the hold the view was in ends and MIDI learn with it.
	void reconcile_tracks(bool from_output_changed = false);
	/// @brief A take's new output ends the stutter the knobs hold, the hold the view was in, and MIDI learn: a track
	///        that appeared alone, with no pad having made it (`pending_track_`), while `Dirty::OutputChanged` came and
	///        the view is the one on screen.
	/// @param from_output_changed `Dirty::OutputChanged` is among the facts.
	/// @param none_gone No track went away with the new one.
	void end_hold_for_new_output(bool from_output_changed, bool none_gone);
	/// @brief A track's audition hold begins on row @p y (its pad @p pad_row): the note, the knobs and its screen.
	void begin_track_hold(uint8_t y, uint8_t pad_row, project::TrackId track);
	/// @brief Whether a stem export runs: every button but BACK is ignored meanwhile.
	[[nodiscard]] bool stem_export_running() const;
	/// @return Whether a stem export runs and has not been cancelled: its BACK still offers the cancel.
	[[nodiscard]] bool stem_export_cancellable() const;
	/// @}

	/// @name Time and navigation (`arranger/time_gestures.cpp`)
	/// @{
	/// @brief X held (the zoom popup), CROSS SCREEN let go (the follow mode), BACK with X held (the clear).
	shell::Result time_button(const shell::UiEvent& event);
	/// @brief The horizontal turn: with X held a zoom, with SHIFT a time insert or delete, else a scroll or a drag.
	shell::Result horizontal_turn(int8_t offset, const shell::UiContext& ctx);
	/// @brief Zoomed one step in (@p offset < 0) or out, within the limits, the play cursor kept on its square while
	///        following; the zoom's slide and popup.
	void zoom(int8_t offset);
	/// @brief Scrolled @p squares within the arrangement's limits, the held instance dragged with it; the position
	///        popup.
	void scroll_by(int32_t squares);
	/// @brief The held instance moved by the scroll since it last sat validly, onto its pressed row's track, or left
	///        where it was and marked invalid, blinking where it may not go.
	void place_dragged();
	/// @brief The screen at @p x_scroll, the zoom and rows kept.
	void set_scroll(int32_t x_scroll);
	/// @brief Following judged again at the play position.
	void reassess_follow();
	/// @brief The follow's step each frame while the arrangement plays.
	void follow_frame();
	/// @brief A hold has ended (@p instance: an instance's): a drag's negative scroll back to 0, X's mode over, the
	///        follow judged again while it follows.
	void after_hold(bool instance);
	/// @brief The drag's blink stepped at @p now_ms.
	void advance_blink(uint32_t now_ms);
	/// @brief @p ticks as bars, beats and sixteenths, counted from one, in a popup.
	void show_bars_and_beats(int32_t ticks) const;
	/// @brief The zoom as a note length a column, in a popup that stays up.
	void show_zoom() const;
	/// @brief Whether a slide is asked for or running: no horizontal turn is taken meanwhile.
	[[nodiscard]] bool slide_running() const;
	/// @brief No mode, no X held, no slide.
	[[nodiscard]] bool no_mode() const;
	/// @}

	/// @name The instance gestures (`arranger/instance_gestures.cpp`)
	/// @{
	shell::Result main_pad(uint8_t x, uint8_t y, bool on, const shell::UiContext& ctx);
	/// @brief A press on @p track's row at column @p x with nothing held: the instance under it held, or a new one made
	///        there and held.
	void press_time(project::TrackId track, uint8_t x, uint8_t y, const shell::UiContext& ctx);
	/// @brief SHIFT and a press: the instance under it made white (a unique arrangement-only clone), and held.
	void clone_white(project::TrackId track, uint8_t x, uint8_t y, const shell::UiContext& ctx);
	/// @brief A second pad to the right of the held one on its row: the held instance resized to end there.
	void resize_held(uint8_t x);
	/// @brief The held pad let go: an empty instance given its clip, then on a tap its head deleted or its clip
	/// entered.
	void release_held(const shell::UiContext& ctx);
	/// @brief SELECT turned with an instance held: the instance plays the track's next or previous session clip, or
	///        none past either end.
	void cycle_held(int8_t offset);
	/// @brief The clip a new instance on @p track takes: the last touched instance's own clip on its own track; on
	///        another, a clip in that instance's section, which becomes the section remembered; otherwise one from the
	///        section remembered.
	[[nodiscard]] std::optional<project::ClipId> clip_for_new_instance(project::TrackId track);
	/// @brief @p track's session clip in the last touched section, or its first; none after an empty or white one.
	[[nodiscard]] std::optional<project::ClipId> clip_from_section(project::TrackId track) const;
	/// @brief @p instance on @p track becomes the held one, pressed at (@p x, @p y): touched, its clip current and the
	///        knobs on it.
	void hold_instance(project::TrackId track, const bind::ArrangementInstance& instance, uint8_t x, uint8_t y,
	                   bool on_head, bool release_acts, const shell::UiContext& ctx);
	/// @brief @p instance, on @p track, is the last touched: what the next new instance takes its clip from.
	void touch(project::TrackId track, const bind::ArrangementInstance& instance);
	/// @brief The song's tracks, fetched once a tick and read from there until the next tick or event.
	[[nodiscard]] const std::vector<bind::ArrangementTrack>& tracks_now() const;
	/// @brief The track @p track's facts, from `tracks_now()`, or none for a track the song no longer has.
	[[nodiscard]] const bind::ArrangementTrack* track_facts(project::TrackId track) const;
	/// @brief The facts of the track on row @p y, or none for an empty row.
	[[nodiscard]] const bind::ArrangementTrack* row_facts(uint8_t y) const {
		return rows_[y] ? track_facts(*rows_[y]) : nullptr;
	}
	/// @brief The instance hold ends: its step closed, the knobs back on the song.
	void end_held_instance();
	/// @brief The held track let go with no other ending (a rename, the browser, the view left): its moves' step
	///        closes, so its next hold is a step of its own.
	void drop_held_track();
	/// @brief The track hold ends: its audition note off, the knobs back on the song.
	void end_held_track();
	/// @}

	/// @brief @p track's instance @p id as the arrangement holds it now, or none once it is gone.
	[[nodiscard]] std::optional<bind::ArrangementInstance> instance_now(project::TrackId track,
	                                                                    project::InstanceId id) const;
	/// @brief The instance of @p track starting last before @p end.
	[[nodiscard]] std::optional<bind::ArrangementInstance> instance_before(project::TrackId track, int32_t end) const;
	/// @brief Where column @p x starts, in ticks, at the arrangement's scroll and zoom.
	[[nodiscard]] int32_t column_pos(int32_t x) const;
	/// @brief The colour @p instance is drawn in: its section's, or white for an arrangement-only or empty one.
	[[nodiscard]] gfx::Color instance_colour(const bind::ArrangementInstance& instance) const;
	/// @brief The clip's loop length from its record, or none for a clip the record does not hold.
	[[nodiscard]] std::optional<int32_t> clip_length(project::ClipId clip) const;
	/// @brief What is held around a status pad on row @p y, which decides its mute, solo or arm.
	[[nodiscard]] services::ClipLaunch::Around around(uint8_t y, const shell::UiContext& ctx) const;

	[[nodiscard]] bind::ArrangementEdits* edits() const {
		return ports_ != nullptr ? ports_->arrangement_edits : nullptr;
	}
	[[nodiscard]] const bind::ArrangementRows* rows_port() const {
		return ports_ != nullptr ? ports_->arrangement : nullptr;
	}
	[[nodiscard]] const bind::SessionFacts* session() const { return ports_ != nullptr ? ports_->session : nullptr; }

	const bind::Ports* ports_ = nullptr;
	const project::Song* model_ = nullptr;
	std::optional<project::ClipAddress> clip_; ///< what the root view opened the scene on
	services::ClipLaunch launch_;
	services::TrackOps track_ops_;
	services::MidiLearn* learn_ = nullptr;
	services::GlobalControls* controls_ = nullptr;
	std::array<std::optional<project::TrackId>, kRows> rows_{};
	std::optional<HeldInstance> held_instance_;
	std::optional<HeldTrack> held_track_;
	LastInteraction last_{};
	/// The held instance's tap asked for its clip's view: its screen and blink stay up until the view opens (its
	/// return ends the hold) or the host refuses it.
	bool entering_ = false;
	bool blink_restart_ = false; ///< a hold began: the LEDs' shared blink restarts
	bool hold_carries_ = false;  ///< the performance view leaves for this scene: a held track stays held
	std::optional<std::pair<int32_t, int32_t>> vu_rows_; ///< the VU meter's rows last drawn; none while it is not
	/// The tick squares the last frame chose (`frame_ticks`).
	std::array<widgets::grid::TickSquare, kRows> shown_ticks_{};
	services::PlaybackEdges edges_; ///< playback's start and stop, as `on_model_changed` last saw them
	/// The flash latch: each row's square at the last flash.
	std::array<uint8_t, kRows> flashed_ticks_ = [] {
		std::array<uint8_t, kRows> a{};
		a.fill(widgets::grid::kNoTickSquare);
		return a;
	}();
	bool export_seen_ = false;  ///< a stem export ran as `on_model_changed` last looked; its end reads the rows again
	bool names_drawn_ = false;  ///< the screen shows a hold's names, until the root's whole-screen render ends them
	bool landed_names_ = false; ///< those names are a track's that landed over another row's hold
	/// The scene asked for the next whole-screen render itself. Under a UI over the view that render draws the UI, so
	/// the view's return (or entry) drops the ask: the render the UI's closing brings is the root's own.
	bool own_render_pending_ = false;
	bool song_screen_rendered_ = false; ///< a whole-screen render drew the resting screen afresh
	bool tempo_due_ = true; ///< the next resting screen under a held instance alone draws the tempo as it stands
	std::optional<PendingTrack> pending_track_; ///< a new track acquiring its preset, made from an empty row
	/// A track whose new type or preset landed after its pad was let go: its type LED blinks until a hold sets the
	/// LEDs, and over another row's hold its names show until that hold ends.
	std::optional<project::TrackId> blinking_track_;
	std::vector<project::TrackId> known_tracks_; ///< the song's tracks when last reconciled
	uint32_t now_ms_ = 0;
	bool x_enc_mode_ = false;              ///< X's held mode: set at its press, ended at its release or by a hold
	bool x_enc_down_ = false;              ///< X physically down
	bool cross_screen_toggles_ = false;    ///< CROSS SCREEN pressed, and no other button since: its release toggles
	bool blink_lit_ = false;               ///< the invalid drag's ghost lit
	std::optional<uint32_t> blink_due_ms_; ///< the drag's blink's next step, on its own clock
	bool blink_clock_stale_ = false;       ///< the blink's step was set while the scene's clock stood still
	bool scrolling_ = false; ///< a scroll's slide asked for or running: following is judged again at its end
	widgets::grid::Slides slides_;
	/// The tracks `tracks_now()` fetched, until a tick, an event or a change to the model drops them.
	mutable std::optional<std::vector<bind::ArrangementTrack>> tracks_now_;

	/// @name What the present step draws from, which a view only borrows
	/// @{
	mutable std::array<base::containers::FixedVector<widgets::grid::InstanceSpan, kMainColumns>, kRows> spans_{};
	mutable std::string type_text_;
	mutable std::string name_text_;
	mutable std::string info_text_;
	mutable std::string tempo_text_;
	mutable std::string song_text_;
	mutable std::string scale_text_;
	widgets::core::ScrollText name_scroll_{};
	widgets::core::ScrollText info_scroll_{};
	/// @}
};

ArrangerScene& arranger_scene();

} // namespace deluge::ui::scenes::arranger
