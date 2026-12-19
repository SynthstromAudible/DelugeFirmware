#pragma once

/// @file
/// @brief Where a scene plays notes on a clip's instrument: the clip's note-play port. The keyboard plays through it
///        now; the instrument clip view's audition pads are its next caller.
///
/// A note sounds, and records into the clip while the song records, through the one live-note entry MIDI input uses
/// (`model/instrument/live_note.h`). What the host does around a note is legacy's: the auditioning UI mode, resampling
/// while RECORD is held, the sound editor's range picker, the song LED when another clip of the instrument plays.

#include "project/clip_address.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief A note a pad plays: a melodic clip's note by pitch, or a kit clip's row by its index on the clip. (A kit row
/// is
///        named by index until every live row carries its `KitRowId`; P5-2 moves the kit form onto it.)
struct PadNote {
	project::ClipAddress clip;
	int32_t note = 0; ///< melodic: the note code; kit: the row's index on the clip
	bool kit = false;
	bool operator==(const PadNote&) const = default;
};

/// @brief Why a note starts.
enum class NoteOnCause : uint8_t {
	Retrigger, ///< a held note played again (a layout's change moved it)
	Press,     ///< a new press
	SolePress, ///< a new press that is the only note held, not one a chord generated
};

/// @brief What a pad's note did.
struct NoteOnResult {
	bool sounded = false;       ///< the note sounds: its release ends it
	bool alert_session = false; ///< SESSION's alert: the clip could not be made its instrument's active clip
	bool operator==(const NoteOnResult&) const = default;
};

/// @brief Plays a scene's notes. The app sounds and records them; a spec logs them.
class ClipNotes {
public:
	virtual ~ClipNotes() = default;
	/// @brief Start @p note at @p velocity with @p mpe, recording it while the song records.
	/// @return Whether it sounded (not while its row plays its sequence, so its release ends nothing), and whether
	///         SESSION alerts: another clip of the instrument plays, so the press could not make this one active.
	virtual NoteOnResult note_on(PadNote note, uint8_t velocity, std::array<int16_t, 3> mpe, NoteOnCause cause) = 0;
	/// @brief End @p note, recording its end as its start was recorded.
	virtual void note_off(PadNote note) = 0;
	/// @brief Make @p note's kit row the selected drum, as a fresh press on velocity drums does (the gold knobs and
	///        the menus then edit it).
	virtual void select_drum(PadNote note) = 0;
	/// @brief Whether any note is held: legacy's auditioning UI mode, on with the first and off with the last.
	virtual void set_auditioning(bool on) = 0;
};

} // namespace deluge::ui::scenes::bind
