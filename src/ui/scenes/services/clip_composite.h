#pragma once

/// @file
/// @brief A clip's note rows as the row widgets take them, and a clip drawn as one row from its notes: the session's
///        row of an instrument clip and the clip screen's rows just off its edges.

#include "project/clip_address.h"
#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/views/grid/row_composite.h"
#include "ui/widgets/grid/rows.h"

#include <array>
#include <span>

namespace deluge::ui::scenes::services {

/// @brief The note cells a row's facts give the row widgets.
using NoteCells = std::array<widgets::grid::NoteCell, bind::kMaxRowCells>;

/// @brief @p from as the row widgets take it, each note drawing its tail when @p tails, into @p out.
/// @return The span of @p out written.
std::span<const widgets::grid::NoteCell> note_cells(const bind::RowCells& from, bool tails, NoteCells& out);

/// @brief The note rows of @p clip that @p span covers, composited into one row over @p at's columns (its scroll and
///        zoom, triplets included), as legacy's `InstrumentClip::renderAsSingleRow` draws them: each row's notes in
///        its colour, a note starting within a column blurred, fill notes recoloured while @p fill_mode.
/// @note The clip's columns past its end are left as they are: the caller greys them where it wants them.
[[nodiscard]] views::grid::RowComposite clip_composite(const bind::ClipRowFacts& facts, project::ClipAddress clip,
                                                       bind::RowSpan span, const timeline::TimelineState& at,
                                                       bool fill_mode);

} // namespace deluge::ui::scenes::services
