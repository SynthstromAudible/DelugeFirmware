#pragma once

/// @file
/// @brief The host's `ClipEdits`: the clip-screen edits a scene asks for. The scale-mode and root-note setup, the scale
///        edits, the instrument buttons' acquisition and the drum creator go through the one legacy function that makes
///        each, so the scene and the legacy clip screens share it. A quantize turn applies `QuantizeRow` to each row it
///        reaches and answers the rows it changed; the screen's transpose moves the screen's notes with `MoveNotes`. A
///        kit's rows are resolved from their addresses and written through their Edits (`model/edits/kit_row_edits.h`);
///        the clip view's kit-row gestures call these, so each has this one body. The clip screen's redraw a gesture
///        asks for is the clip root's (`redraw_clip_grid`).

#include "project/note_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/error_code.h"
import std.compat;

class Drum;
class InstrumentClip;
class Kit;

namespace deluge::project {
enum class DrumType;
struct ClipAddress;
} // namespace deluge::project

namespace deluge::ui::scenes::bind {
class ClipEdits;
enum class KitRowEnd : uint8_t;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The clip-screen edits (`shell_host/clip_edits.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::ClipEdits& clip_edits();

/// @brief Send the kit-row functions below to @p edits instead of `clip_edits()`, for specs, which record what the
///        clip view's gestures ask. Nothing outside a spec calls this.
/// @param edits The edits, or null to put the host's back.
void route_clip_edits(deluge::ui::scenes::bind::ClipEdits* edits);

/// @brief A turn of the clip views' held quantize gesture, through `clip_edits()` (`ClipEdits::quantize`).
/// @return The rows whose notes the turn changed.
std::vector<project::NoteRowAddress> quantize(project::ClipAddress clip,
                                              std::optional<std::span<const project::NoteRowAddress>> rows,
                                              int8_t amount, uint32_t square_ticks);

/// @brief The clip view's screen transpose (X held with a vertical turn), through `clip_edits()`
///        (`ClipEdits::transpose_screen`).
/// @return Whether any note moved.
bool transpose_screen(project::ClipAddress clip, int32_t start, int32_t end, int8_t offset, bool in_octave);

/// @name The clip view's kit-row gestures, through `clip_edits()`
/// @{

std::expected<bool, deluge::ui::scenes::bind::ErrorCode> create_drum(project::NoteRowAddress row,
                                                                     project::DrumType type);

std::expected<std::optional<project::NoteRowAddress>, deluge::ui::scenes::bind::ErrorCode>
create_drum_row(project::ClipAddress clip, deluge::ui::scenes::bind::KitRowEnd end, project::DrumType type);

bool delete_kit_row(project::NoteRowAddress row);

deluge::ui::scenes::bind::RowSweep delete_unused_kit_rows(project::ClipAddress clip);

bool move_kit_row(project::NoteRowAddress row, int32_t rows);

bool reorder_kit_row(project::NoteRowAddress row, project::NoteRowAddress onto);

std::expected<std::optional<project::KitRowId>, deluge::ui::scenes::bind::ErrorCode>
flip_drum(project::NoteRowAddress row, int8_t offset);

void remove_drum(project::ClipAddress clip, project::KitRowId drum);

/// @}

/// @brief The drum a flip of @p offset (forward when >= 0) from @p from (null: no drum) lands on in @p kit: the next
///        (or previous) of the kit's drums, in its rows' order and with no drum between its last and its first, that
///        is no drum or one no row of @p clip plays; @p from itself when there is none.
[[nodiscard]] ::Drum* next_unused_drum(::Kit& kit, ::InstrumentClip& clip, ::Drum* from, int8_t offset);

} // namespace deluge::gui::shell_host
