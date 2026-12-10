#pragma once

/// @file
/// @brief What the legacy automation view and the shell host's row edits still ask of the instrument clip view's code:
///        drawing, the scale, instrument and mod-encoder buttons, the legacy audition path, the note editor's edit
///        pads, and the clip screen's rows and timeline.
///
/// Each is a free function forwarding to the instrument clip view's member of the same job, with that member's
/// parameters, so the automation view names no view but its own. They are shims: the instrument clip scene re-bodies
/// them on its ports, and the automation scene stops calling them.

#include "definitions_cxx.hpp"
#include "gui/ui/note_edit_seam.h"
#include "gui/ui/shell_clock.h"
#include "project/note_params.h"
#include "storage/preset_acquisition.h"

#include <cstdint>
#include <optional>

class Drum;
class Instrument;
class InstrumentClip;
class Kit;
class ModelStackWithNoteRow;
class ModelStackWithTimelineCounter;
class NoteRow;

/// @brief How long after the last press a release still counts as a tap: `kShortPressTime` on the shell's clock.
inline constexpr uint32_t kEditPadTapMs = kShortPressTime / deluge::gui::ui::SampleClockMs::kSamplesPerMs;

namespace deluge::gui::views {

/// @name Drawing and the clip screen's buttons
/// @{
/// @brief Every pad row's colour recalculated from the clip's colour offset and its rows'.
void clip_recalculate_colours();
/// @brief The clip screen's button LEDs.
void clip_set_led_states();
/// @brief The clip screen's per-frame cues: the play cursor, the pulsing notes.
void clip_graphics_routine();
/// @brief Pad row @p y_display's note or drum name on the display.
void clip_draw_note_code(uint8_t y_display);
/// @brief @p drum's name on the display (none: the new-row choice's).
void clip_draw_drum_name(Drum* drum);
/// @brief The clip screen's pad rows in @p main_rows and sidebar rows in @p side_rows redrawn, a bit each.
void clip_needs_rendering(uint32_t main_rows = 0xFFFFFFFF, uint32_t side_rows = 0xFFFFFFFF);
/// @brief A mod encoder's button: its knob selection, or the copy and paste of its automation.
void clip_mod_encoder_button(uint8_t which_mod_encoder, bool on);
/// @brief The SCALE button.
ActionResult clip_scale_button(bool on);
/// @brief The KIT or SYNTH button: the current clip's instrument changed to @p output_type, or a new one with SHIFT.
bool clip_instrument_change(
    OutputType output_type,
    deluge::storage::PresetConsumer new_instrument_consumer = deluge::storage::PresetConsumer::ViewNewInstrument,
    deluge::storage::PresetConsumer change_type_consumer = deluge::storage::PresetConsumer::ViewChangeType);
/// @brief The MIDI or CV button: the current clip's output changed to @p new_output_type.
bool clip_change_output_type(OutputType new_output_type, deluge::storage::PresetConsumer consumer =
                                                             deluge::storage::PresetConsumer::ViewChangeType);
/// @}

/// @name The audition path
/// @{
/// @brief The sound editor's multi-range menu moved to the range pad row @p y_display's audition plays, while it is up.
void clip_update_multi_range_menu(int32_t velocity, int32_t y_display, Instrument* instrument);
/// @brief An audition pad's press begun: the row sounds (unless silent), the row selected, its note code shown.
/// @return Whether the pad row needs redrawing.
bool clip_start_auditioning_row(int32_t velocity, int32_t y_display, bool shift_button_down, bool is_kit,
                                NoteRow* note_row_on_active_clip, Drum* drum, bool display_note_code = true);
/// @brief An audition pad's release: the row stops sounding, the selection kept or moved as @p change_row_selection
///        says.
void clip_finish_auditioning_row(int32_t y_display, ModelStackWithNoteRow* model_stack,
                                 NoteRow* note_row_on_active_clip, bool change_row_selection = true);
/// @brief Every held audition's sound brought in line with whether it should sound now.
void clip_reassess_all_audition_status();
/// @brief An audition press or release recorded into the clip while it records.
void clip_record_audition_pad(bool clip_is_active_on_instrument, int32_t velocity, int32_t y_display,
                              Instrument* instrument, bool is_kit,
                              ModelStackWithTimelineCounter* model_stack_with_timeline_counter,
                              ModelStackWithNoteRow* model_stack_with_note_row_on_current_clip, Drum* drum);
/// @return The row pad row @p y_display auditions on the instrument's active clip, which may not be the current one.
NoteRow* clip_note_row_on_active_clip(int32_t y_display, Instrument* instrument, bool clip_is_active_on_instrument,
                                      ModelStackWithNoteRow* model_stack_with_note_row_on_current_clip, Drum* drum);
/// @brief @p note_row of @p clip changed under the view: the current clip's pad rows that may show it redrawn.
void clip_note_row_changed(InstrumentClip* clip, NoteRow* note_row);
/// @brief @p drum selected on the current kit.
void clip_set_selected_drum(Drum* drum, bool should_redraw_stuff = true, Kit* selected_kit = nullptr,
                            bool should_send_midi_feedback = true);
/// @brief The selected row's pad row; the bottom row before a row is selected.
[[nodiscard]] uint8_t clip_selected_row_y();
/// @brief The selected row's blink started, its pad rows in @p which_main_rows redrawn.
void clip_blink_selected_row(int32_t which_main_rows = 0);
/// @brief The selected row's blink stopped, its timer with it.
void clip_reset_selected_row_blinking();
/// @return The row pad row @p y shows on the current clip: its address, or the pitch of a melodic pad row with none.
[[nodiscard]] deluge::project::RowAddress clip_row_address_at(uint8_t y);
/// @return The pad row the current clip draws @p row on (the selected row where the selection shows it); none for a
///         row the current clip does not hold.
[[nodiscard]] std::optional<int32_t> clip_row_display_y(const deluge::project::RowAddress& row);
/// @brief The selection named again from what its pad row shows now: a pitch's row once it is made.
void clip_reselect_display_row();
/// @brief The clip screen's rows scrolled by @p rows as the vertical encoder scrolls them, the held auditions and a
///        kit's selected drum following.
ActionResult clip_scroll_rows(int32_t rows);
/// @return Where square @p square of the clip screen starts, in ticks, at its zoom and scroll.
[[nodiscard]] int32_t clip_pos_from_square(int32_t square);
/// @brief The clip screen scrolled right, animated as the encoder's own scrolls, to show the end of @p length ticks,
///        unless it already shows it or lies past it. @return Whether it scrolls.
bool clip_scroll_right_to_end(int32_t length);
/// @brief The clip screen scrolled a screen left, animated, when it starts at or past @p length ticks.
/// @return Whether it scrolls.
bool clip_scroll_left_if_past_end(int32_t length);
/// @brief The clip screen zoomed out to show the whole clip, or only in (@p in_only) when it shows more.
/// @return Whether it zoomed.
bool clip_zoom_to_max(bool in_only = false);
/// @brief The clip screen's zoom level on the display.
void clip_display_zoom_level();
/// @return Whether the automation view is the current UI and takes the note edits (its note editor or its params).
[[nodiscard]] bool clip_automation_current();
/// @return Whether the automation view's note editor is the root, whatever lies over it.
[[nodiscard]] bool clip_automation_notes_root();
/// @brief Each auditioned row's colour offset moved by @p offset (SHIFT and the vertical encoder on a kit).
/// @return The pad rows to redraw, a bit each.
uint32_t clip_shift_auditioned_row_colours(int32_t offset);
/// @brief @p row's colour offset moved by @p offset, wrapping within the 72 colours, its pad row's colour recalculated.
/// @return The row's pad row; none when the row has no NoteRow.
std::optional<int32_t> clip_shift_row_colour(project::RowAddress row, int32_t offset);
/// @}

/// @name The automation note editor's edit pads, until its flip: the note placement stays the instrument clip's code
/// @{
void clip_edit_pad_action(bool state, uint8_t y_display, uint8_t x_display, uint32_t x_zoom);
/// @brief Hold @p press, its slot's caches emptied for it.
/// @return Its slot; none when every slot is held.
std::optional<uint8_t> clip_begin_edit_pad_press(const deluge::gui::ui::note_edit::Press& press);
/// @brief Let go of the press in @p slot.
/// @return What it held; none for an empty slot.
std::optional<deluge::gui::ui::note_edit::Press> clip_end_edit_pad_press(uint8_t slot);
void clip_check_all_edit_pad_presses_ended(bool may_render_sidebar = true);
void clip_end_all_edit_pad_presses();
/// @return The mean velocity of the square under the press in @p slot, as the clip screen last read it; none when it
///         has not read one.
[[nodiscard]] std::optional<uint8_t> clip_press_square_velocity(uint8_t slot);
/// @brief The square under the press in @p slot shows @p velocity: a turn on the press changed its notes to it.
void clip_set_press_square_velocity(uint8_t slot, uint8_t velocity);
/// @}

} // namespace deluge::gui::views
