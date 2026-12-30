#pragma once
/// @file
/// @brief The instrument clip view as a root scene: a synth, kit, MIDI or CV clip's note rows on the main pads, each
///        row's mute and audition pads in the sidebar, and the clip's name on the screen.
///
/// What it draws comes from the row-facts port (`bind::ClipRowFacts`) at the scene's own scroll and zoom
/// (`timeline::TimelineState`); the presses and auditions it shares with the automation view's note editor live in
/// the note-edit session (`services::NoteEditSession`). `instrument_clip/present.cpp` turns the facts into the grid
/// views' data and `instrument_clip/present_oled.cpp` the name screen.

#include "base/notify/dirty_set.h"
#include "project/clip_address.h"
#include "project/device_settings.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/song.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/drum_creator.h"
#include "ui/scenes/bind/ports/instrument_clip_root.h"
#include "ui/scenes/bind/ports/note_clipboard.h"
#include "ui/scenes/bind/ports/note_writes.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_state.h"
#include "ui/scenes/root_kinds.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/services/clip_controls.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/playback_edges.h"
#include "ui/scenes/services/quantize_gesture.h"
#include "ui/scenes/services/row_blink.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/views/grid/clip_sidebar.h"
#include "ui/views/grid/note_grid.h"
#include "ui/views/oled/clip_name.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/grid/columns.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/rows.h"
#include "ui/widgets/grid/slides.h"
#include "ui/widgets/oled/frame.h"

import std.compat;

import deluge.ui.gfx.color;

namespace deluge::ui::scenes::services {
class GlobalControls;
class MidiLearn;
class NoteEditSession;
} // namespace deluge::ui::scenes::services

namespace deluge::ui::scenes::instrument_clip {

/// @brief The scene's kind (`root_kinds.h`).
inline constexpr deluge::ui::shell::SceneKind kInstrumentClipSceneKind = deluge::ui::scenes::root_kind::kInstrumentClip;

inline constexpr uint8_t kMainColumns = 16;
inline constexpr uint8_t kRows = 8;
inline constexpr uint8_t kMuteColumn = 16;
inline constexpr uint8_t kAuditionColumn = 17;

/// @brief The note cells one `NoteGridRow` points into: the row's own, and each of its hidden rows'.
struct RowCellBuffers {
	using Cells = std::array<widgets::grid::NoteCell, bind::kMaxRowCells>;
	Cells own{};
	std::array<Cells, bind::kMaxHiddenRows> hidden{};
	std::array<std::span<const widgets::grid::NoteCell>, bind::kMaxHiddenRows> hidden_spans{};
};

/// @brief The note cells a `NoteGrid`'s rows point into, a row's buffers each.
struct GridCells {
	std::array<RowCellBuffers, kRows> rows{};
};

/// @brief The instrument clip view.
class InstrumentClipScene final : public RootScene {
public:
	/// @brief Show @p clip of @p model, at the song's stored scroll and zoom.
	void open(std::optional<project::ClipAddress> clip, const project::Song* model) override;
	[[nodiscard]] std::optional<project::ClipAddress> clip() const override { return clip_; }
	/// @brief The song's scroll and zoom were put back (an undo's): the scene takes them.
	void navigation_restored() override;
	/// @name The menu's note and note-row editors (`note_editors.cpp`)
	/// @{
	/// @brief SELECT with notes held: the note editor opened on them, the held notes left undeleted; "Select Note"
	///        when no held press is on a note. @return Whether it opened.
	bool open_note_editor(project::ClipAddress clip);
	/// @brief SELECT with one row auditioned (or the menu's play-direction shortcut, @p play_direction): the note-row
	///        editor opened on it, the row auditioned again silently and blinking; a refusal popup for a pad row with
	///        no row in a kit, or more than one row auditioned. @return Whether it opened.
	bool open_note_row_editor(project::ClipAddress clip, bool play_direction);
	/// @brief The note editor closed: the remembered notes forgotten and every edit press ended.
	void note_editor_closed();
	/// @brief The note-row editor closed: the selected row's audition let go, silently, and its blink stopped.
	void note_row_editor_closed();
	/// @}
	void set_ports(const bind::Ports* ports);
	/// @return The ports it runs over, none before they are set.
	[[nodiscard]] const bind::Ports* ports() const { return ports_; }
	void set_learn(services::MidiLearn* learn) { learn_ = learn; }
	void set_controls(services::GlobalControls* controls) {
		controls_ = controls;
		clip_controls_.set_controls(controls);
	}
	/// @brief Every hold of the scene's own ends (the session's presses and auditions are the session's).
	void reset();
	/// @brief A scroll or zoom slide running, or asked for.
	[[nodiscard]] bool sliding() const { return slides_.running(); }
	/// @brief A gold knob turned over the view: the held notes stay held past their release, as legacy's
	///        `modEncoderAction` begins.
	void gold_knob_turned();
	/// @return Whether a tempo encoder turn now is the scene's: a quantize running, or one an audition starts.
	[[nodiscard]] bool takes_tempo_turn() const;
	/// @return Whether a tempo encoder press now is the scene's: over an audition it shows quantize-all's hint.
	[[nodiscard]] bool takes_tempo_press() const;
	/// @return Whether SESSION is held from rest, the song-button mode legacy reads.
	[[nodiscard]] bool session_held() const { return state_.session_held; }
	/// @brief The slide asked for or running ends at once.
	void finish_slides() { slides_.finish(); }

	[[nodiscard]] shell::SceneKind kind() const override { return kInstrumentClipSceneKind; }
	/// @return The quantize turn, the held horizontal encoder, SCALE held for its chord and a kit row dragged or
	///        being added.
	[[nodiscard]] shell::Gestures gestures() const override;
	[[nodiscard]] RootFacts root_facts() const override;
	void root_opening() override;
	void root_focus_regained() override;
	void root_frame() override;
	bool root_pad_claimed(int32_t x, int32_t y, int32_t velocity) override;
	void root_playback_changed() override;
	bool root_button_claimed(shell::ButtonId b, bool on) override;
	bool root_knob_turn_claimed(int32_t which, int32_t offset) override;
	void root_knob_turned() override { gold_knob_turned(); }
	[[nodiscard]] bool root_takes_tempo_turn() const override { return takes_tempo_turn(); }
	/// @brief The main pads (a note placed while recording lands at the press) and the audition column (a note
	///        sounds and records at the press).
	[[nodiscard]] bool claims_live_pad(uint8_t x, uint8_t y) const override;
	/// @brief True: the view auditions its rows from the column a browser or marker editor over it leaves.
	[[nodiscard]] bool takes_audition_column() const override { return true; }
	void render_oled(shell::SurfaceRole role, widgets::oled::OledFrame& frame) override;
	/// @brief Legacy rendered the whole screen (`renderUIsForOled`), where the clip's `renderOLED` draws the output's
	///        name afresh and sets its side scrollers up again: they start over, their pause timed from the render.
	/// @param now_ms The render's time.
	/// @return Whether the display changed: a label went back to its start, or the name or the clip's line is not
	///         what was last drawn (a preset load renames the output without a frame of its own).
	bool whole_screen_rendered(uint32_t now_ms) override;
	void render_grid(widgets::grid::GridFrame& frame) override;
	/// @brief A transition's image of the clip, as the pads slide it: row 0 the clip's rows below the screen, rows 1
	///        to 8 the screen, row 9 those above; in each the main columns, then the mute and audition columns.
	using TransitionImage = std::array<std::array<gfx::Color, kMainColumns + 2>, kRows + 2>;
	/// @brief @p clip's image for a transition: the screen at the clip's stored scroll and zoom with no grey, no tick
	///        square and none of the scene's holds or overlays. A draw: the scene's state is as it was after it.
	/// @param sidebar Draw the mute and audition columns; else they are black.
	/// @param off_screen Draw the rows just off the screen; else they are black.
	/// @param undefined_area Draw the columns past the clip's loop as the view draws them; else they are black.
	[[nodiscard]] TransitionImage transition_image(project::ClipAddress clip, bool sidebar, bool off_screen,
	                                               bool undefined_area = false);
	/// @brief `transition_image`, read through @p ports from @p model whatever the scene was opened on (or none): the
	///        transition frames of a clip the scene does not host. The scene's ports and model are as they were after.
	[[nodiscard]] TransitionImage transition_image_on(const bind::Ports& ports, const project::Song& model,
	                                                  project::ClipAddress clip, bool sidebar, bool off_screen,
	                                                  bool undefined_area = false);
	void leds(widgets::core::LedFrame& frame) override;
	shell::Result handle(const shell::UiEvent& event, const shell::UiContext& ctx) override;
	bool on_enter(const shell::SceneId& id) override;
	void on_resume() override;
	void on_model_changed(const base::notify::DirtySet& dirty) override;
	/// @brief Playback began or ended (@p edge), or neither: the held auditions are judged again.
	void playback_edge(std::optional<services::PlaybackEdge> edge);
	[[nodiscard]] bool occludes_grid() const override { return true; }
	[[nodiscard]] bool frame_driven() const override;
	[[nodiscard]] std::optional<uint32_t> next_timer() const override;
	void tick_at(uint32_t now_ms, uint32_t dt_ms) override;
	/// @return Whether a scale-mode change's rows are still sliding to their new pad rows at @p now_ms.
	[[nodiscard]] bool collapsing(uint32_t now_ms) const;

	[[nodiscard]] timeline::TimelineState& timeline() { return timeline_; }
	[[nodiscard]] const timeline::TimelineState& timeline() const { return timeline_; }

	/// @name Present steps (const; `instrument_clip/present.cpp`, `instrument_clip/present_oled.cpp`)
	/// @{
	/// @brief The main pads: each row's notes and hidden accidentals, the undefined area and the tick squares.
	/// @param cells The note cells the rows' spans point into: the caller's, alive while the result is drawn.
	[[nodiscard]] views::grid::NoteGrid present_grid(GridCells& cells) const;
	/// @brief The mute and audition columns, or the session macros while SESSION is held.
	/// @param frame The grid frame drawn: its time and the held sidebar pads (the macro column's brightened pad).
	[[nodiscard]] views::grid::ClipSidebar present_sidebar(const widgets::grid::GridFrame& frame) const;
	/// @brief The resting screen: the clip's output's kind and name.
	[[nodiscard]] std::optional<views::oled::ClipNameScreen> present_name() const;
	/// @brief @p name's type, name and clip line, one after another, each ended by a newline; empty without one.
	[[nodiscard]] static std::string name_key(const std::optional<views::oled::ClipNameScreen>& name);
	/// @}

private:
	/// @brief `focusRegained`: the follow's restore point cleared and the session's root surface taken.
	void focus_regained();
	/// @brief The song's stored scroll and zoom into the timeline.
	void adopt_navigation();
	[[nodiscard]] project::FlashCursor flash_cursor() const;
	/// @brief `graphicsRoutine`'s tick square: the clip's play position's column, the follow of a linear recording
	///        moved along; none with no clock, the clip inactive or a count-in running.
	/// @param now_ms The frame's clock, which a row collapse in progress is measured against.
	void compute_tick_square(uint32_t now_ms);
	/// @brief The play position's follow of a linear recording moved the view from @p before_scroll: the clip's
	///        navigation written, the pads slid when @p idle, and the scroll position shown.
	void follow_linear_recording(int32_t before_scroll, bool idle);
	/// @brief @p pos's column, or none off the screen.
	[[nodiscard]] uint8_t tick_column(int32_t pos) const;
	/// @brief A row's tick square colour: muted, else red while recording linearly, else normal.
	[[nodiscard]] static widgets::grid::TickColour tick_colour(bool muted, bool recording);
	/// @brief One pad row with a row behind it: its colours, notes, hidden accidentals and its own tick square.
	void present_row(const bind::ClipRowFacts& facts, const bind::RowFact& fact, const bind::ClipScreenFacts& screen,
	                 const bind::SquareEdges& edges, RowCellBuffers& cells, views::grid::NoteGridRow& out,
	                 widgets::grid::TickSquare& tick) const;
	/// @name Edit pads and the held notes' encoders (`edit_pads.cpp`)
	/// @{
	/// @brief Where an edit pad's press lands: the screen, the pad row, the row it edits (none where the pad row has
	///        no row yet) and the hidden accidental it is on.
	struct PressRow {
		bind::ClipScreenFacts screen;
		std::optional<bind::RowFact> fact;
		std::optional<project::NoteRowAddress> row;
		std::optional<int16_t> accidental;
	};
	[[nodiscard]] shell::Result edit_pad(const shell::UiEvent& event, const shell::UiContext& ctx);
	[[nodiscard]] bool edit_pads_allowed() const;
	[[nodiscard]] std::optional<PressRow> press_row(uint8_t x, uint8_t y, const shell::UiContext& ctx) const;
	/// @brief The press on row @p y to the right of which a press at @p x is a tail: the row's only press, held long
	///        enough and left of @p x.
	[[nodiscard]] std::optional<services::PressSlot> tail_press_of(uint8_t x, uint8_t y, uint32_t now_ms) const;
	/// @brief The hidden accidental row square @p x shows, if the press goes to it.
	void route_to_hidden(const bind::ClipRowFacts& facts, const bind::RowFact& fact, uint8_t x, PressRow& out) const;
	/// @brief A pitch's row made for a press on a pad row with none. @return Whether there is a row to press on.
	bool make_press_row(PressRow& at, uint32_t start, project::ClipAddress clip);
	/// @brief The row a press holds, and the hidden accidental it is on.
	struct HeldRow {
		project::NoteRowAddress row;
		std::optional<int16_t> accidental;
	};
	void edit_pad_press(uint8_t x, uint8_t y, const shell::UiContext& ctx);
	void hold_square(uint8_t x, uint8_t y, const HeldRow& at, const bind::SquareHold& hold, uint32_t now_ms);
	void edit_pad_tail(services::PressSlot slot, uint32_t start, uint32_t end);
	void edit_pad_release(uint8_t x, uint8_t y, const shell::UiContext& ctx);
	/// @name Under the menu's note editors (`note_editors.cpp`)
	/// @{
	/// @brief A main pad under the note editor.
	[[nodiscard]] shell::Result note_editor_pad(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @brief Any pad under the note-row editor.
	[[nodiscard]] shell::Result note_row_editor_pad(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @brief A button under either note editor. @return Its result when it was the editor's; none for the screen's
	///        own arms (X and fill).
	[[nodiscard]] std::optional<shell::Result> note_editor_button(const shell::UiEvent& event);
	/// @brief A main pad pressed (@p on) or let go under the note-row editor.
	void note_row_editor_main_pad(uint8_t x, uint8_t y, bool on, const shell::UiContext& ctx);
	/// @brief A turn under the note-row editor. @return Its result when it was the editor's; none for the screen's own
	///        arms.
	[[nodiscard]] std::optional<shell::Result> note_row_editor_turn(const shell::UiEvent& event,
	                                                                const shell::UiContext& ctx);
	[[nodiscard]] std::optional<shell::Result> note_row_editor_vertical(const shell::UiContext& ctx);
	[[nodiscard]] std::optional<shell::Result> note_row_editor_horizontal(int8_t offset, const shell::UiContext& ctx);
	/// @brief Pad row @p y chosen under the note-row editor: its audition taken up silently in place of the selected
	///        row's, which a pad row with no row in a kit refuses.
	void note_row_editor_choose(uint8_t y);
	/// @brief Row @p y's audition pressed (@p on) or let go silently, as the note-row editor holds a row.
	void silent_audition(project::ClipAddress clip, uint8_t y, bool on);
	/// @return Whether pad row @p y has a row the note-row editor can edit: a kit's needs a row, a melodic pitch with
	///         none is edited as it is.
	[[nodiscard]] bool editable_row_at(uint8_t y) const;
	/// @brief The selected row blinks.
	void blink_selected_row();
	/// @brief The vertical encoder pressed with two kit rows auditioned: the lowest row held but the selected one moved
	///        onto the selected row's place, the auditions ended.
	/// @return Whether a row moved.
	[[nodiscard]] bool reorder_auditioned_kit_rows();
	/// @brief Every edit press ended without deleting, as a scale change or a closing note editor ends them.
	void end_all_presses();
	/// @return Whether the remembered notes pulse: the note editor is open with nothing held and a note remembered.
	[[nodiscard]] bool pulsing() const;
	/// @brief The pulse one step on, at @p now_ms, turning at either end.
	void pulse_step(uint32_t now_ms);
	/// @brief The pulse, blink and flash brought to the frame's clock, a repaint asked for at the soonest next change.
	void advance_timers(widgets::grid::GridFrame& frame);
	/// @brief Over the main pads @p main the grid @p grid drew, under the note editor: the held presses as their rows'
	///        blur colour, or with none held the remembered notes' squares blended toward it by the pulse.
	void draw_note_pulse(widgets::grid::GridFrame& main, const views::grid::NoteGrid& grid) const;
	/// @brief One remembered note's squares on pad row @p y pulsed toward @p row_colour's blur, each square once
	///        (@p pulsed holds the row's squares drawn already).
	void pulse_remembered(widgets::grid::GridFrame& main, const services::EditPress& remembered, uint8_t y,
	                      gfx::Color row_colour, uint32_t& pulsed) const;
	/// @}
	/// @brief X pressed or released: legacy's clip view arms, then the timeline's X mode.
	void x_button(bool on, const shell::UiContext& ctx);
	/// @brief X pressed with notes held: the nudge popup shown. @return Whether it acted.
	bool held_x_button();
	/// @return Whether the turn was the held notes'.
	bool held_horizontal(int8_t offset, const shell::UiContext& ctx);
	bool held_vertical(int8_t offset, const shell::UiContext& ctx);
	/// @brief Y's button over held notes alone: the press shows the held row's note repeat, the release cancels it.
	bool held_y_button(bool on);
	/// @brief The held auditions re-addressed to the rows a vertical scroll put under their pads.
	void follow_scroll_auditions(project::ClipAddress clip);
	/// @brief SELECT's turn no hold takes: the clip's presets or MIDI channel (the clip screen's minder), then scale
	///        mode left where the clip now plays the transpose channel under chromatic control.
	bool preset_select(int8_t offset, const shell::UiContext& ctx);
	bool held_select(int8_t offset);
	void nudge(int32_t offset);
	/// @brief A single press's note's offset from its square, as the nudge popup shows it.
	[[nodiscard]] int32_t single_nudge_offset();
	/// @}
	/// @name Mute and audition pads and the auditioned row's encoders (`instrument_clip/rows.cpp`)
	/// @{
	[[nodiscard]] shell::Result sidebar_pad(const shell::UiEvent& event, const shell::UiContext& ctx);
	[[nodiscard]] shell::Result audition(project::ClipAddress clip, uint8_t y, uint8_t velocity,
	                                     const shell::UiContext& ctx);
	/// @brief Legacy's "auditioning exclusively": a row auditioned, no notes, SESSION, LOAD or SAVE held.
	/// @param pressed The button this event presses, which the held set already counts: not a hold of its own.
	[[nodiscard]] bool auditioning_only(const shell::UiContext& ctx,
	                                    std::optional<shell::ButtonId> pressed = std::nullopt) const;
	[[nodiscard]] std::optional<project::RowAddress> auditioned_row() const;
	/// @return Whether the turn or button was the auditioned row's.
	bool audition_horizontal(int8_t offset, const shell::UiContext& ctx);
	/// @brief @p row's length changed by @p offset at @p now_ms, the screen following the song's view to its end.
	void change_row_length(const project::RowAddress& row, int8_t offset, uint32_t now_ms);
	bool audition_vertical(int8_t offset, const shell::UiContext& ctx);
	bool audition_select(int8_t offset, const shell::UiContext& ctx);
	bool audition_button(shell::ButtonId button, bool on, const shell::UiContext& ctx);
	/// @}
	/// @name Kit rows: the drag, the drum flip, the drum creator, the row scroll (`instrument_clip/kit_rows.cpp`)
	/// @{
	/// @return Whether the mute pad press or release was the selected kit row's drag.
	bool kit_row_drag_pad(uint8_t y, bool on, const shell::UiContext& ctx);
	/// @return Whether the audition pad press or release was the drum creator's (a kit's pad row with no drum).
	bool creator_pad(uint8_t y, bool on, const shell::UiContext& ctx);
	/// @return Whether the button was the drum creator's, or an auditioned kit row's instrument button.
	bool kit_row_button(shell::ButtonId button, bool on, const shell::UiContext& ctx);
	/// @return Whether SAVE was taken by an audition alone: a kit's sound-drum row opens its save browser, ending the
	///         auditions; every other press is taken and does nothing.
	bool audition_save(bool on, const shell::UiContext& ctx);
	bool creator_button(bind::DrumCreator& creator, project::ClipAddress clip, NewKitRow made, shell::ButtonId button,
	                    bool on, const shell::UiContext& ctx);
	bool audition_kit_button(bind::DrumCreator& creator, project::ClipAddress clip, shell::ButtonId button, bool on,
	                         const shell::UiContext& ctx);
	/// @return Whether the select turn chose the creator's drum or flipped the auditioned row's.
	bool kit_row_select(int8_t offset, const shell::UiContext& ctx);
	/// @return Whether SAVE deleted the held note's kit row, or (SHIFT and KIT held) the kit's rows without notes.
	bool kit_row_delete(bool on, const shell::UiContext& ctx);
	/// @return Whether the press at (@p x, @p y), LOAD held, started the Drum Randomizer.
	bool randomize_pad(uint8_t x, uint8_t y, const shell::UiContext& ctx);
	/// @name SCALE and the row collapse (`scale.cpp`)
	/// @{
	/// @return Whether SCALE was this view's (not with LOAD held).
	/// @brief An audition pad pressed while SCALE is held: the root from its row, or scale mode entered on it.
	/// @return Whether the press was the scale's.
	bool scale_root_pad(uint8_t y, const shell::UiContext& ctx);
	bool scale_button(bool on, const shell::UiContext& ctx);
	void scale_press(project::ClipAddress clip, bool in_scale, const shell::UiContext& ctx);
	void scale_release(project::ClipAddress clip, bool in_scale, const shell::UiContext& ctx);
	/// @return The one auditioned pad row, in the auditioning mode exactly; none otherwise.
	[[nodiscard]] std::optional<uint8_t> sole_auditioned_y(const shell::UiContext& ctx) const;
	/// @brief The rows the scale-mode change just made moved, from where they were at @p scroll_before, start sliding.
	void begin_collapse(project::ClipAddress clip, int32_t scroll_before, uint32_t now_ms);
	/// @brief The collapse's rows drawn as the view draws them, read back off @p frame (which the collapse then
	///        paints over).
	void draw_moved_rows(widgets::grid::GridFrame& frame);
	/// @brief Keeps the moved rows of batch @p first, just drawn into @p frame's pad rows, with their mute pads.
	void store_moved_rows(widgets::grid::GridFrame& frame, size_t first,
	                      const std::optional<bind::ClipSidebarFact>& sidebar);
	[[nodiscard]] bool kit_alerting(uint32_t now_ms) const;
	/// @}
	/// @return Whether the vertical turn dragged a kit row or scrolled the rows.
	bool scroll_vertical(int8_t offset, const shell::UiContext& ctx);

	// navigation.cpp
	/// @brief Legacy's `isNoUIModeActive`: none of the scene's holds, presses, auditions, slides or gestures.
	[[nodiscard]] bool navigation_idle(const shell::UiContext& ctx) const;
	/// @brief No mode of the view's but an audition's:
	///        `!currentUIMode || currentUIMode == UI_MODE_AUDITIONING` (`origin/main:src/deluge/gui/ui/ui.h`).
	/// @param now_ms The clock a row collapse is measured against.
	[[nodiscard]] bool idle_but_auditions(uint32_t now_ms) const;
	/// @brief The timeline written to the song, and the slide from @p before_scroll and @p before_zoom asked for.
	void publish_timeline(int32_t before_scroll, uint32_t before_zoom);
	void show_zoom_level() const;
	void show_bars_and_beats(uint32_t ticks, bool count_from_one) const;
	/// @return One pad column's width in ticks at the scene's zoom.
	[[nodiscard]] uint32_t square_ticks() const;
	/// @return The screen's window of the clip.
	[[nodiscard]] bind::ClipWindow shown_window() const;
	bool nav_horizontal(int8_t offset, const shell::UiContext& ctx);
	void length_turn(int8_t offset, const bind::ClipScreenFacts& screen);
	/// @brief X pressed: the copy, paste, zoom-out and double arms, and the zoom level shown.
	/// @return Whether the press was spent, leaving X's own mode unentered.
	bool x_press(const shell::UiContext& ctx);
	/// @brief SHIFT + X with nothing else going on: the paste with CROSS SCREEN, else the zoom-out or the double.
	void shift_x_press(project::ClipAddress clip, const shell::UiContext& ctx);
	/// @brief The event taken by the scene's arms, before its mode is published.
	shell::Result handle_input(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @brief LEARN and a gold knob's press: the knob's automation over the shown window copied, or with SHIFT pasted.
	/// @return The press taken, or none: a release or a push without LEARN, which the knobs take.
	std::optional<shell::Result> learn_knob_push(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @brief A button or encoder button, by the scene's arms.
	shell::Result button_input(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @brief A pad, by the scene's arms.
	shell::Result pad_input(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @brief An encoder turn, by the scene's arms.
	shell::Result encoder_input(const shell::UiEvent& event, const shell::UiContext& ctx);
	/// @brief The scene's mode as the services after it read it, at the event's clock: learn refused and the view's
	///        mode held while a pad or one of the scene's holds is down.
	void publish_mode(const shell::UiContext& ctx);
	/// @brief SESSION, CLIP, KEYBOARD and SELECT's menu editors, then the clip screens' own arms.
	/// @return Whether one took the button.
	bool mode_button(shell::ButtonId b, bool on, const shell::UiContext& ctx);
	/// @brief SESSION: the song-button hold, and a short press's release to the session or the arranger.
	void session_button(bool on, const shell::UiContext& ctx);
	/// @brief SELECT with notes held or rows auditioned: the note editor or the note-row editor.
	/// @return Whether an editor opened.
	bool select_opens_editor(project::ClipAddress clip);
	/// @return SAVE's or LOAD's hold: the host's under a legacy root, else the global controls'.
	[[nodiscard]] bind::SaveLoadHold save_load_hold() const;
	/// @brief SAVE's or LOAD's hold ended, whichever holds it.
	void end_save_load_hold();
	void triplets_button();
	bool nav_vertical(int8_t offset, const shell::UiContext& ctx);
	void shift_colour(int8_t offset, const bind::ClipScreenFacts& screen, const shell::UiContext& ctx);
	[[nodiscard]] bool quantize_feature() const;
	bool tempo_turn(int8_t offset, const shell::UiContext& ctx);
	bool tempo_button();
	/// @brief SYNC_SCALING under the Fill setting (`main`'s `View::buttonAction` arm, which names the clip view): a
	///        press with notes held steps their fill, over an audition alone its row's. Anything else, the menu's note
	///        editors and every release included, is the fill mode's, which the global controls toggle.
	/// @return Whether the press was the notes' or the row's.
	bool sync_scaling_fill(bool on, const shell::UiContext& ctx);
	/// @brief CROSS SCREEN's release with no other button pressed since its press and no mode held: wrap editing
	///        toggled.
	void cross_screen_button(bool on, const shell::UiContext& ctx);
	/// @brief BACK while a stem export runs, which offers its cancel, and RECORD with SAVE held, the clip view's own
	///        press: on a kit it exports the drums' stems, refused while a clock runs, something records or the
	///        arrangement plays.
	/// @return Whether the press was one of these.
	bool stem_export_button(shell::ButtonId button, bool on);
	/// @brief An audition let go while quantize runs: the host ends it once none is held.
	void quantize_released(project::ClipAddress clip);
	/// @brief The creator opened or closed, and the UI's legacy mode with it.
	void set_creator(std::optional<NewKitRow> creator);
	/// @brief The drag begun or ended, and the UI's legacy mode with it.
	void set_dragging(bool dragging);
	/// @return Whether pad row @p y of the clip shows a kit row with no drum, or no row at all.
	[[nodiscard]] bool kit_pad_row_without_drum(uint8_t y) const;
	/// @}
	[[nodiscard]] services::NoteEditSession* session() const {
		return ports_ != nullptr ? ports_->note_session : nullptr;
	}

	/// @return The host's half of the view's steps, none before the ports are set.
	[[nodiscard]] bind::InstrumentClipRoot* host() const;
	const bind::Ports* ports_ = nullptr;
	const project::Song* model_ = nullptr;
	std::optional<project::ClipAddress> clip_;
	services::PlaybackEdges edges_; ///< playback's start and stop, as `on_model_changed` last saw them
	InstrumentClipState state_{};
	timeline::TimelineState timeline_{};
	widgets::grid::Slides slides_;
	/// The note cells a presented grid's rows point into, one draw's at a time: 6 KB, too big for a frame's stack.
	mutable GridCells cells_{};
	services::QuantizeGesture quantize_;
	services::ClipControls clip_controls_;
	services::MidiLearn* learn_ = nullptr;
	services::GlobalControls* controls_ = nullptr;
	/// The view's mode as its last event left it (`publish_mode`), which `root_facts` answers.
	RootMode mode_{RootMode::None};
	/// The clip's tick square as of the last draw, `widgets::grid::kNoTickSquare` for none.
	uint8_t tick_square_ = widgets::grid::kNoTickSquare;
	/// ms: the last tick's or event's clock, which `next_timer` measures from and a blink starts from.
	uint32_t now_ms_ = 0;
	/// The note editor's remembered notes pulsing (legacy's `SELECTED_NOTE_PULSE` timer): how far each square has
	/// blended toward its row's blur colour, out of 65536, and which way it is going.
	struct NotePulse {
		int32_t progress = 1;
		bool rising = true;
		std::optional<uint32_t> since_ms; ///< the last step; none while it does not pulse
	};
	NotePulse pulse_{};
	/// The note-row editor's selected row blinking (legacy's `NOTE_ROW_BLINK` timer).
	services::RowBlink row_blink_{services::kRowBlinkMs};
	/// SCALE held: the default root note's flash (`main`'s `DEFAULT_ROOT_NOTE` timer).
	services::RowBlink root_flash_{static_cast<uint32_t>(widgets::core::kFlashTime)};
	widgets::core::ScrollText name_scroll_{};
	widgets::core::ScrollText info_scroll_{};
	/// The type, name and clip line last drawn, one after another, each ended by a newline.
	std::string shown_name_;
};

InstrumentClipScene& instrument_clip_scene();

} // namespace deluge::ui::scenes::instrument_clip
