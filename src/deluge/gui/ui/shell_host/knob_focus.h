#pragma once

/// @file
/// @brief Where the gold knobs point, from the app's side: the focus a legacy view's owner resolves to, and the entry
///        points that set it on the shared `ModKnobs` and read it back against the song.

#include "model/lane_owner.h"
#include "project/note_address.h"
#include "ui/controls/knob_focus.h"

#include <cstdint>
#include <optional>

class Clip;
class NoteRow;
class Song;
class TimelineCounter;

namespace deluge::bridge {
struct LaneTarget;
}

namespace deluge::ui::scenes::services {
class ModKnobs;
}

namespace deluge::gui::shell_host {

/// @brief What @p owner is, as the knobs' focus: the song's chain, a synth or a kit row (with its
///        clip and note row), a kit's or an audio track's chain, a MIDI track; none for a CV track or no target. A take
///        the arrangement records is named by the session clip it records, as the focus keeps.
/// @param song    The song the owner is in.
/// @param counter The clip or song its lanes are in (none: no clip).
/// @param owner   The owner the knobs move.
/// @return The focus's owner, with no region, compressor view or VU meter: those are the knobs' own view state.
[[nodiscard]] deluge::ui::controls::KnobFocus knob_focus_from(::Song& song, TimelineCounter* counter,
                                                              const deluge::model::LaneOwner& owner);

/// @brief What @p clip's owner is, as the focus MIDI follow's CCs move params of: a synth, a kit with affect-entire, an
///        audio track, or a kit's selected sound row; none for a kit whose selected drum is not a sound with a note row
///        in @p clip, a clip with no output, or an output with no id.
/// @param clip The clip follow is on: the selected or active clip.
[[nodiscard]] deluge::ui::controls::KnobFocus knob_focus_of_clip(::Clip& clip);

/// @brief [interaction] Put the knobs on what @p counter plays (a clip, or the song), then refresh the mod LEDs, the
///        knob indicators and a showing VU meter.
/// @param counter            The clip or song; none takes the knobs off.
/// @param send_midi_feedback Re-send MIDI follow's CCs, whose learned params' values may have changed.
void focus_knobs_on(TimelineCounter* counter, bool send_midi_feedback = true);

/// @brief [interaction] Put the knobs on @p owner with no timeline: a drum or an output picked outside a clip.
void focus_knobs_on(const deluge::model::LaneOwner& owner);

/// @brief [interaction] Take the knobs off whatever they are on: what they were on is about to go. Writes only the
///        focus; the knob indicators and mod LEDs are left to the caller.
void release_knobs();

/// @brief [interaction] Hold the region a knob turn writes at: from @p pos for @p length (none at 0), on @p row's
///        expression params when a note is held.
void set_mod_region(uint32_t pos = 0xFFFFFFFF, uint32_t length = 0,
                    std::optional<deluge::project::NoteRowAddress> row = std::nullopt);

/// @brief [interaction] What the gold knobs point at, as addresses.
[[nodiscard]] const deluge::ui::controls::KnobFocus& knob_focus();

/// @brief [interaction] The mod button the knobs follow: the song's, a track's, a kit row's kit's.
/// @return The mode; -1 with no focus (a CV track's included, which has no modes) or one the model retired.
[[nodiscard]] int32_t knob_mode();

/// @brief [interaction] Whether the knobs are on something of a clip (a track's knobs, a CV track's included), not the
///        song's or nothing.
[[nodiscard]] bool knobs_on_clip_context();

/// @brief [interaction] The clip the knobs are on, by id: none for the song, an arranger row with no clip, or no focus.
[[nodiscard]] std::optional<uint32_t> knobs_clip_id();

/// @brief [interaction] The held region's start, or 0xFFFFFFFF for none (an automation's "current value" position).
[[nodiscard]] uint32_t mod_pos();

/// @brief [interaction] The held region's length; 0 for none.
[[nodiscard]] uint32_t mod_length();

/// @brief [interaction] Publish the knobs' owner again: a turn's write may have made the lane the render now plays.
void refresh_knob_owner();

/// @brief [interaction] Whether the knobs point at something of the current song: nothing the model retired since.
[[nodiscard]] bool knobs_on_current_song();

/// @brief [interaction] The lane of the owner the knobs move (no param), resolved from the focus.
/// @return The owner's lane; none while the knobs point at nothing.
[[nodiscard]] std::optional<deluge::bridge::LaneTarget> knob_owner_lane();

/// @brief [interaction] The clip (its take while the arrangement records it) or the song the knobs are on, or null.
[[nodiscard]] TimelineCounter* knob_timeline_counter();

/// @brief [interaction] Whether a held pad's step-edit region holds on @p counter: a clip of the current song the
///        knobs are on, or the take the arrangement records it into.
[[nodiscard]] bool step_edit_region_holds(const TimelineCounter& counter);

/// @brief [interaction] As `step_edit_region_holds(counter)`, and on @p row of that clip: the region's row, or, in a
///        take the arrangement records, the take's row at its place.
[[nodiscard]] bool step_edit_region_holds(const TimelineCounter& counter, const NoteRow& row);

/// @brief [interaction] End the stutter of the owner the knobs are on.
void end_knobs_stutter();

/// @brief [interaction] Whether the UI mode lets a mod button change the knobs' mode: none does, and those a held pad
///        or row or a song load holds.
[[nodiscard]] bool mod_button_ui_mode_in_range();

/// @brief [interaction] The compressor view the knobs' owner follows: the focus's for the song, which alone has one;
///        none for any other owner.
[[nodiscard]] const deluge::ui::controls::CompView& knob_comp();

/// @brief Give @p knobs the app's side: what a focus request does (`focus_knobs_on` the clip it names), and the owner
///        the render matches automation against, for a focus.
void install_knob_resolvers(deluge::ui::scenes::services::ModKnobs& knobs);

/// @brief Set the knobs' LEDs again, as main's `View::setModLedStates` call there did: the blinks they declare start
///        their phase over (`ModKnobs::rewrite_leds`).
void rewrite_view_leds();

/// @brief Send the knobs' LEDs again on the next frame, whatever the shell last sent: legacy may have set them since.
void resend_view_leds();

} // namespace deluge::gui::shell_host
