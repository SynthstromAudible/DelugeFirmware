#pragma once

/// @file
/// @brief The host's `TrackEdits`: a held clip's track type, preset and colour, as legacy's session view changed them
///        (its type buttons, LOAD, SELECT and the grid's colour turn), and a track's by its id, as the arranger's held
///        row changes them (its type buttons, LOAD, SELECT turned and pressed, the vertical encoder, SAVE and the empty
///        row's pad). The views call these, so each has one copy.

#include "ui/scenes/bind/ports/session_edits.h"
import std.compat;

namespace deluge::project {
enum class TrackId : uint32_t;
enum class TrackKind : uint8_t;
} // namespace deluge::project

namespace deluge::storage {
struct AcquireResult;
struct PresetRequest;
} // namespace deluge::storage

namespace deluge::ui::scenes::bind {
class TrackEdits;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief A track's type, preset and colour (`shell_host/track_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::TrackEdits& track_edits();

/// @name The arranger's held-row arms, through `track_edits()`' track members
/// @{

/// @brief A new synth track at @p place in the song's order, its preset acquired first.
std::expected<void, deluge::ui::scenes::bind::EditRefusal> create_track(int32_t place);

std::expected<void, deluge::ui::scenes::bind::EditRefusal> change_track_type(project::TrackId track,
                                                                             project::TrackKind kind);

std::expected<void, deluge::ui::scenes::bind::EditRefusal> open_track_preset_browser(project::TrackId track,
                                                                                     project::TrackKind kind);

void step_track_preset(project::TrackId track, int8_t offset);

std::expected<void, deluge::ui::scenes::bind::EditRefusal> convert_track_to_audio(project::TrackId track);

bool move_track(project::TrackId track, int8_t direction);

void track_moves_scrolled(project::TrackId track);

void end_track_moves(project::TrackId track);

std::expected<void, deluge::ui::scenes::bind::EditRefusal> delete_track(project::TrackId track);

/// @}

/// @name The preset acquirer's completions of the track members, each once its preset has landed
/// @{

/// @brief `create_track`'s synth taken into the song at the request's place. The press the arranger's pad made goes
///        on to audition it there; with none, nothing is pointed at it.
void complete_new_track(const storage::PresetRequest& request, const storage::AcquireResult& acquired);

/// @brief `change_track_type`'s synth or kit put in place of the request's old instrument.
void complete_track_type(const storage::PresetRequest& request, const storage::AcquireResult& acquired);

/// @brief `step_track_preset`'s next preset put in place of the request's old instrument.
void complete_track_preset(const storage::PresetRequest& request, const storage::AcquireResult& acquired);

/// @}

} // namespace deluge::gui::shell_host
