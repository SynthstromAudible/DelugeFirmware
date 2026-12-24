#pragma once

/// @file
/// @brief The session's model edits as the host runs them, by the model's own objects: the bodies the session view's
///        create, clone, remove, convert, overdub and arrangement-insert gestures run, and the preset acquisitions'
///        completions. The `SessionEdits` port runs them by address; legacy's session view calls them directly.
///
/// Each reports its refusals, failures and what the UI does after it as outcomes, so a refusal shows the same whichever
/// side asked.

#include "definitions_cxx.hpp"
#include "project/play_request.h"
#include "ui/scenes/bind/ports/session_edits.h"

import std.compat;

class AudioClip;
class Clip;
class Instrument;
class InstrumentClip;
class Output;

namespace deluge::edits {
struct StepOpening;
}
namespace deluge::storage {
struct AcquireResult;
}
namespace deluge::ui::scenes::bind {
class ArrangementEdits;
}

namespace deluge::model::session_model {

using ::deluge::ui::scenes::bind::ArrangementPlacement;
using ::deluge::ui::scenes::bind::EditRefusal;

/// @brief A new instrument clip of @p type on a new track: placed at session index @p index in the rows layout (the
///        index clamped into the session), or left unplaced (none) for the grid to place. A synth or kit takes the
///        preset @p acquired holds.
[[nodiscard]] std::expected<Clip*, EditRefusal> create_instrument_clip(OutputType type, std::optional<int32_t> index,
                                                                       const storage::AcquireResult* acquired);
/// @brief A new audio clip on a new audio track, placed or left unplaced as `create_instrument_clip`'s.
[[nodiscard]] std::expected<Clip*, EditRefusal> create_audio_clip(std::optional<int32_t> index);
/// @brief A copy of @p source at session index @p index, in the section after its own; @p above when the copy goes
///        above the source (the rows scroll follows it).
[[nodiscard]] std::expected<Clip*, EditRefusal> clone_rows(Clip& source, int32_t index, bool above);
/// @param gesture The user's delete: one undo step where the song allows one (`Song::removeSessionClip`'s `undoable`),
///                otherwise the history cleared.
[[nodiscard]] std::expected<void, EditRefusal> remove_clip(Clip& clip, bool gesture);
[[nodiscard]] std::expected<Clip*, EditRefusal> convert_to_audio(Clip& clip);
/// @brief A pending overdub below @p source, at session index @p index.
[[nodiscard]] std::expected<Clip*, EditRefusal> pending_overdub(Clip& source, int32_t index, OverDubType nature);
/// @brief @p clip's instance placed in the arrangement at or after @p pressed_pos on the row the session shows at
///        @p pressed_y, through @p arrangement, the arranger's rows scrolled to show it there.
[[nodiscard]] std::expected<ArrangementPlacement, EditRefusal>
insert_into_arrangement(Clip& clip, int32_t pressed_pos, int32_t pressed_y,
                        ui::scenes::bind::ArrangementEdits& arrangement);
void shift_clip_colour(Clip& clip, int8_t offset);
/// @brief @p clip held: the song's current clip, its knobs on the mod encoders; null, the hold over: the knobs back on
///        the song, the current clip as it was.
void focus_clip(Clip* clip);
/// @brief RECORD + SESSION with the song stopped: the arrangement recorded from the arranger's scroll (its record
///        mode, the active clips' first instances placed, playback started, RECORD and SESSION blinking). The caller
///        spends RECORD's press.
/// @param request What the UI's press asks of the start (the restart shortcut held); the arrangement records from the
///                arranger's scroll whatever it asks.
/// @return Whether recording began: not while playing, nor when placing the instances fails (its error shown).
[[nodiscard]] bool record_arrangement(const project::PlayRequest& request);
/// @brief The arrangement record ended where it has got to, the cloned clips resumed.
/// @return Whether one was under way.
bool end_arrangement_record();
/// @brief @p output given the next hue of the grid's sequence (each an eighth of the wheel past the last), when it
///        has none: legacy's grid gives a track its hue as it first draws it.
void give_track_a_hue(Output& output);
/// @brief Every track with a session clip and no hue given one, in the session's order, as the grid's first draw does.
void give_tracks_hues();
/// @brief The hue sequence new tracks take back at its start, where boot leaves it (main's process-long
///        `lastColour`): a differential that builds the session afresh for each case, on both sides, starts it there.
void restart_track_hues();
/// @brief The session's layout switched: to the rows scrolled to the last clips, to the grid scrolled home.
void set_layout(bool grid);
/// @brief The grid scrolled by @p dx tracks and @p dy sections (up is positive), clamped.
void scroll_grid(int32_t dx, int32_t dy);
/// @brief @p clip swapped with its neighbour one place along the session (@p direction +1 or -1); false at either end.
[[nodiscard]] bool move_clip(Clip& clip, int8_t direction);

/// @name The grid layout's clip creation.
/// @{
/// @brief A copy of @p source into @p target_output (null: a new track) in @p section, renamed after it. One onto its
///        own track is one undo step; one onto another track or a new one breaks the history.
[[nodiscard]] std::expected<Clip*, EditRefusal> grid_create_clip(uint32_t section, Output* target_output, Clip* source,
                                                                 const storage::AcquireResult* acquired);
/// @brief A clip of @p type on a new track placed in @p section (the grid's new-track column, New Clip Type's
///        choice), a synth or kit on the preset @p acquired holds.
[[nodiscard]] std::expected<Clip*, EditRefusal> grid_new_track(OutputType type, uint32_t section,
                                                               const storage::AcquireResult* acquired);
/// @name A session gesture's preset, landed (legacy's `SessionView::complete*`): the song changed, the session redrawn
///       through `Dirty::OutputChanged` at a tick this wakes, where the scene takes what landed.
/// @{
/// @brief The rows' new track (`completeNewTrack`): a clip of @p type on a new track at session index @p index,
///        clamped into the session.
void complete_new_track(OutputType type, int32_t index, const storage::AcquireResult* acquired);
/// @brief A held clip's track changed to @p type (`completeChangeOutputType`): MIDI and CV at once (null
///        @p acquired), a synth or kit onto the preset @p acquired holds; the knobs and the track's name follow.
/// @param opening The step the replace or re-channel records into (edits::kTrackStep).
void complete_change_output_type(OutputType type, Instrument* old, const storage::AcquireResult* acquired,
                                 const edits::StepOpening& opening);
/// @brief A held clip's track stepped @p offset presets (`completeNavigate`): MIDI and CV re-channelled at once (null
///        @p acquired), a synth or kit onto the preset @p acquired holds.
/// @param held The clip the session holds, whose type blinks when a MIDI or CV track moves channel; null for none.
/// @param opening The step the replace or re-channel records into (edits::preset_step_on).
void complete_navigate(int32_t offset, Output* old, const storage::AcquireResult* acquired,
                       const edits::StepOpening& opening, const ::Clip* held = nullptr);
/// @brief A clip copied onto the grid's new-track column (`completeNewTrackClone`): its new track's preset landed.
void complete_new_track_clone(uint32_t section, Clip* source, const storage::AcquireResult* acquired);
/// @}
/// @brief A new empty clip on @p target_output in @p section, a copy of the track's first clip emptied: one undo step.
[[nodiscard]] std::expected<Clip*, EditRefusal> grid_create_clip_in_track(uint32_t section, Output& target_output);
/// @brief @p clip (new, unplaced) placed in @p section, moved to @p target_output or a new track when it came from
///        @p source.
[[nodiscard]] std::expected<Clip*, EditRefusal> grid_place_new_clip(Clip* clip, uint32_t section, Output* target_output,
                                                                    Clip* source,
                                                                    const storage::AcquireResult* acquired);
/// @}

} // namespace deluge::model::session_model
