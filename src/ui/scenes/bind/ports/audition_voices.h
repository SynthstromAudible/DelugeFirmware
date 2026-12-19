#pragma once

/// @file
/// @brief The sound, the recording and the screen around an audition pad, for `services::Auditions`, which decides.
///
/// Rows are a clip's pad rows (`y`, 0 lowest), as the clip shows them now. Velocities are MIDI velocities (1..127);
/// lengths are the clip's ticks.

#include "project/clip_address.h"
#include "project/drum_type.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief A kit row's drum as the clip views name it: its name ("NONE" for no drum) and its kind.
struct DrumShown {
	std::string name;
	project::DrumType type = project::DrumType::SOUND;
	bool operator==(const DrumShown&) const = default;
};
/// @brief A pitched row's note, as the audition popup names it.
struct NoteShown {
	int16_t note_code = 0;
	bool sharps = true; ///< the song spells accidentals as sharps
	bool operator==(const NoteShown&) const = default;
};
/// @brief What an audition shows: a note, a drum, or nothing (a chord keyboard names its own chord; a kit with no
///        drum selected; no clip screen current).
using ShownNote = std::optional<std::variant<NoteShown, DrumShown>>;

/// @brief What an audition reads of its clip and of the controls.
struct AuditionFacts {
	uint8_t default_velocity = 64; ///< the instrument's default velocity
	bool kit = false;
	bool synth = false;
	bool stopped = true;         ///< nothing plays: the edit pads held on a row sound with it
	bool clock_active = false;   ///< a clock runs: a sequenced row's audition is silent
	bool record = false;         ///< the song records notes now, the clip active in it and armed
	bool count_in = false;       ///< the record's count-in runs: a note-on records early
	bool range_picker = false;   ///< the sound editor's range picker is open: a synth audition picks its range
	bool y_encoder_held = false; ///< a press holds its row without sounding it, as SHIFT does
	bool quantizing = false;     ///< the tempo encoder quantizes: a press joins it silently, as SHIFT does
	bool operator==(const AuditionFacts&) const = default;
};

/// @brief An audition pad's row, as the clip plays it.
struct AuditionTarget {
	bool found = false;        ///< false for a kit's pad row with no drum, which nothing auditions
	bool drum_changed = false; ///< a kit row whose drum is not the kit's selected drum
	bool sequenced = false;    ///< the row on the instrument's active clip plays from the sequence
	bool droning = false;      ///< ... and drones: a release hands its sustain to the sequence
	bool operator==(const AuditionTarget&) const = default;
};

/// @brief The host's side of an audition: the model, the sound and the screen, each a primitive.
class AuditionVoices {
public:
	virtual ~AuditionVoices() = default;
	[[nodiscard]] virtual AuditionFacts facts(project::ClipAddress clip) const = 0;
	/// @brief Before a press or release is looked at: what the render changed in the take recorded while notes record,
	///        and with @p close_nudge the row's open quantize or humanize step closed.
	virtual void prepare(project::ClipAddress clip, bool close_nudge) = 0;
	/// @brief @p clip made its instrument's active clip where it can be. @return Whether it is.
	virtual bool make_active(project::ClipAddress clip) = 0;
	/// @brief Pad row @p y's row as the clip plays it, the instrument's active clip being @p clip when @p active.
	[[nodiscard]] virtual AuditionTarget target(project::ClipAddress clip, uint8_t y, bool active) const = 0;
	/// @brief The range picker follows row @p y's pitch.
	virtual void range_follow(project::ClipAddress clip, uint8_t y) = 0;
	/// @brief A note-on at @p velocity (early, during the count-in) or a note-off (none) recorded on row @p y, the
	///        row made where a note-on has none.
	virtual void record(project::ClipAddress clip, uint8_t y, std::optional<uint8_t> velocity, bool early) = 0;
	/// @brief Row @p y's audition held in the session, selecting its row, and its drum held in the model.
	virtual void hold(project::ClipAddress clip, uint8_t y) = 0;
	/// @brief Row @p y selected in the session without an audition.
	virtual void select(project::ClipAddress clip, uint8_t y) = 0;
	/// @brief Row @p y's held drum let go in the model, the session's audition already let go; with @p forget the
	///        instrument forgets the audition too (no more MPE recorded on it) and the row's sidebar pad is drawn
	///        again.
	virtual void let_go(project::ClipAddress clip, uint8_t y, bool forget) = 0;
	virtual void sound(project::ClipAddress clip, uint8_t y, uint8_t velocity, uint32_t sync_length) = 0;
	virtual void silence(project::ClipAddress clip, uint8_t y) = 0;
	/// @brief Whether the file browser may preview the auditioned sound: not while a press holds without sounding.
	virtual void preview(bool allowed) = 0;
	/// @brief The UI's auditioning mode entered where it is not.
	virtual void enter_auditioning() = 0;
	/// @brief After a press: the menus follow another melodic row (@p row_changed), RECORD held starts recording the
	///        output, a kit selects the row's drum.
	virtual void pressed(project::ClipAddress clip, uint8_t y, bool row_changed) = 0;
	/// @return What row @p y's audition names: its note, or its kit's selected drum. A MIDI or gate drum's LED blinks
	///         once as it is read.
	virtual ShownNote shown(project::ClipAddress clip, uint8_t y) = 0;
	/// @brief The last audition let go: the auditioning mode left.
	virtual void auditions_ended() = 0;
	/// @brief A release: the row's euclidean and rotate steps closed.
	virtual void close_row_edits() = 0;
	/// @brief Every audition cancelled: the auditioning mode left, the clip drawn again.
	virtual void auditions_cancelled() = 0;
	/// @brief The sidebar pads of rows @p rows (bit `y`) drawn again, whichever view shows them.
	virtual void render_sidebar(uint32_t rows) = 0;
};

} // namespace deluge::ui::scenes::bind
