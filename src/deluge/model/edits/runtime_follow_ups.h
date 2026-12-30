#pragma once

/// @file
/// @brief The runtime's reactions to an Edit's data write: what the playing song does about it. An Edit changes data
///        and calls these after its write; they belong to the clip stage the reconciler runs (P5).

import std.compat;

class AudioClip;
class Clip;
class InstrumentClip;
class NoteRow;
class Song;

namespace deluge::edits::runtime {

/// @brief A note placed at @p pos on @p row of @p clip: while the clip plays, it expects an event, and with CatchNotes
///        on, a note the play position is already inside starts late.
void note_placed(Song& song, ::InstrumentClip& clip, ::NoteRow& row, int32_t pos);

/// @brief @p clip's length changed from @p old_length: its output follows, and while it plays it resyncs (when
///        @p may_resync and the song allows it) or expects an event, then resumes. The render plays the record's length
///        from now on (Clip::play_record_length()).
void clip_length_changed(Song& song, ::Clip& clip, uint32_t old_length, bool may_resync);
/// @brief @p clip follows the record a restore left: its engine cache derived again, and a sample the record names that
///        the clip does not hold bound from memory (the undo has read it in first, so this reads nothing from the
///        card) and resumed while the clip plays.
void sample_restored(Song& song, ::AudioClip& clip);

} // namespace deluge::edits::runtime
