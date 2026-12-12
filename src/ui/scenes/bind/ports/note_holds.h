#pragma once

/// @file
/// @brief What a clip screen's held pads do beyond the note-edit session's record of them: an edit pad's hold on its
///        notes (the knobs, the sound, the undo step) and an audition pad's press and release on its row.
///
/// The session keeps who holds what; this port is the model and the sound around it, which the session does not
/// touch. Velocities are MIDI velocities (1..127); ticks are the clip's.

#include "project/clip_address.h"
#include "project/note_params.h"

#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::bind {

/// @brief An edit pad held on notes: where, and the square it was pressed on.
struct HeldNotes {
	project::NoteSpan notes{}; ///< the note (`length` 0), or a blurred square's span
	uint32_t first_note = 0;   ///< ticks: the first note's start
	uint32_t width = 0;        ///< ticks: the square's width
	uint8_t y = 0;             ///< the pad's row
	/// The press's slot in the session, whose held note the MPE played while it is held edits; none for none.
	std::optional<uint8_t> slot;
	bool operator==(const HeldNotes&) const = default;
};

/// @brief An audition pad pressed or released.
struct AuditionPress {
	project::ClipAddress clip{};
	uint8_t y = 0;
	bool on = false;                 ///< pressed; false for a release
	std::optional<uint8_t> velocity; ///< the strike of a press; none for the instrument's default
	bool silent = false;             ///< held without sounding: SHIFT held
	bool note_editor = false;        ///< the note editor shows the row's name already: no note code drawn over it
	bool keep_row = false; ///< a release leaves the selected row where it is: a note is held in the note editor
	bool operator==(const AuditionPress&) const = default;
};

/// @brief What an audition press did to the selection.
struct AuditionResult {
	bool row_changed = false;  ///< a melodic press selected another row
	bool drum_changed = false; ///< a kit press selected another drum
	bool operator==(const AuditionResult&) const = default;
};

/// @brief The model and the sound around a clip screen's held pads.
class NoteHolds {
public:
	virtual ~NoteHolds() = default;
	/// @brief An edit pad held on @p held's notes, the session holding it already: the hold's `NOTE_EDIT` undo step
	///        opened or joined, a kit row's drum selected, the knobs on the notes' region, the held note sounded.
	virtual void hold(const HeldNotes& held) = 0;
	/// @brief The press on pad row @p y let go, the session no longer holding it: the open note nudge closed and the
	///        row's sound reassessed; with @p last (no press left), the knobs back on the whole clip and the hold's
	///        `NOTE_EDIT` step closed.
	virtual void release(uint8_t y, bool last) = 0;
	/// @brief The press on pad row @p y ended by a scale change, the session no longer holding it: with no press left
	///        the hold's `NOTE_EDIT` step closed and the knobs back on the whole clip, and while no clock runs the
	///        row's sound reassessed. No popup or nudge is touched.
	virtual void end_press(uint8_t y) = 0;
	/// @brief An edit pad let go without deleting: its note's velocity becomes the instrument's default.
	virtual void set_default_velocity(project::ClipAddress clip, uint8_t velocity) = 0;
	/// @brief An edit pad pressed on a kit's pad row with no row: no drum is selected.
	virtual void press_without_row(project::ClipAddress clip) = 0;
	/// @brief An audition pad pressed or released on its clip's row: the row sounded or stopped, recorded while the
	///        song records (what the render changed in the take recorded first), the row selected in the session.
	/// @return What the press changed of the selection; nothing for a kit row with no drum, which does nothing.
	virtual AuditionResult audition(const AuditionPress& press) = 0;
	/// @brief The last audition press's note code or drum name on the screen, and SESSION's LED alerted while another
	///        clip of the instrument plays: after the caller's own reaction (a selection cleared takes its popup down).
	/// @param again Draw the note code again over the one the press drew (the automation view's second draw); the
	///        clip view draws it once.
	virtual void show_audition(bool again) = 0;
};

} // namespace deluge::ui::scenes::bind
