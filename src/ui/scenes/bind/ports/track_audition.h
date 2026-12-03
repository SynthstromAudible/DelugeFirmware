#pragma once

/// @file
/// @brief A track auditioned from its arrangement row's audition pad.

#include "project/topology/ids.h"

namespace deluge::ui::scenes::bind {

/// @brief A track's audition from its arrangement row: the root note (a kit's selected drum), and the knobs on it.
class TrackAudition {
public:
	virtual ~TrackAudition() = default;
	/// @brief @p track sounds its audition note: a melodic track the key's root in octave 5, a kit its audition drum
	///        (a SNAR row, else its selected drum's, else its first). Nothing while the song plays, nor with SHIFT
	///        held, nor for an audio track.
	virtual void begin_audition(project::TrackId track) = 0;
	/// @brief @p track's audition note ends (nothing while the song plays: playback ended it).
	virtual void end_audition(project::TrackId track) = 0;
	/// @brief The gold knobs pointed at @p track: its active clip, or with none its own params.
	virtual void point_knobs(project::TrackId track) = 0;
};

} // namespace deluge::ui::scenes::bind
