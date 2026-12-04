#pragma once

/// @file
/// @brief The runtime's reactions to an Edit's data write: what the playing song does about it. An Edit changes data
///        and calls these after its write; they belong to the clip stage the reconciler runs (P5).

#include <cstdint>

class Clip;
class InstrumentClip;
class NoteRow;
class Song;

namespace deluge::edits::runtime {

/// @brief A note placed at @p pos on @p row of @p clip: while the clip plays, it expects an event, and with CatchNotes
///        on, a note the play position is already inside starts late.
void note_placed(Song& song, ::InstrumentClip& clip, ::NoteRow& row, int32_t pos);

/// @brief @p clip's length changed from @p old_length: its output follows, and while it plays it resyncs (when
///        @p may_resync and the song allows it) or expects an event, then resumes.
void clip_length_changed(Song& song, ::Clip& clip, uint32_t old_length, bool may_resync);

} // namespace deluge::edits::runtime
