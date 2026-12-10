#pragma once

/// @file
/// @brief A bend range change, by its owner's record.
///
/// A gesture (MIDI learn) and an incoming bend-range message name a bend range by where it plays: a track's active
/// clip, a kit row of it, or a track with no clip. Each is a model setting with an Edit, which writes the record a save
/// reads and projects it onto the expression set the players read: the clip's two ranges are its clip values
/// ("bendRange", "bendRangeMPE"), a kit row's is the note row's "bendRange" (a drum bends by its finger range alone),
/// and a clipless track's two are its track settings of the same names, which its expression set carries to its first
/// clip (P5-4a2c3b3, decision 8).

#include <cstdint>

class InstrumentClip;
class NoteRow;
class Output;

namespace deluge::edits {

/// @brief Set bend range @p which (BEND_RANGE_MAIN or BEND_RANGE_FINGER_LEVEL) where @p output plays it.
/// @param output    The track.
/// @param clip      Its active clip, or null for a track with none.
/// @param row       The kit row of @p clip whose range it is, or null for the clip's (or the clipless track's) own.
/// @param which     Which range; a kit row takes only BEND_RANGE_FINGER_LEVEL, which is the one a drum plays.
/// @param semitones The new range.
void bendRangeFor(::Output& output, ::InstrumentClip* clip, ::NoteRow* row, int32_t which, int32_t semitones);

} // namespace deluge::edits
