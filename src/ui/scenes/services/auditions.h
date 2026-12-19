#pragma once

/// @file
/// @brief The decisions of a clip screen's audition pads, shared by the instrument clip, automation and legacy views:
///        whether a press sounds, at what velocity a row sounds while edit pads are held on it, which row a release
///        reselects, when a release leaves the note to the sequence.
///
/// The service keeps nothing: the note-edit session holds the auditioned rows, their velocities and the silent flag,
/// the host's `bind::AuditionVoices` does the sound, the model and the screen.

#include "project/clip_address.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/bind/ports/note_holds.h"
#include "ui/scenes/services/note_edit_session.h"

import std.compat;

namespace deluge::ui::scenes::services {

/// @brief What an audition press or release did.
struct AuditionOutcome {
	bind::AuditionResult result{}; ///< the row or drum selection it changed
	bool found = false;            ///< false for a kit's pad row with no drum, which did nothing
	bool note_code = false;        ///< the press drew the row's note code (again by `show`'s @p again)
	bool alert_session = false;    ///< a press on a clip that is not its instrument's active clip
	bool operator==(const AuditionOutcome&) const = default;
};

/// @brief A sounding row's velocity and the length a sample it plays syncs to.
struct AuditionVelocity {
	uint8_t velocity = 0;
	uint32_t sync_length = 0; ///< ticks: the last edit pad held on the row's length; 0 for none
	bool operator==(const AuditionVelocity&) const = default;
};

/// @brief An audition pad's decisions over the session and the host's voices.
class Auditions {
public:
	Auditions(NoteEditSession& session, bind::AuditionVoices& voices) : session_{&session}, voices_{&voices} {}
	/// @brief Row @p press.y's audition pad pressed or released.
	AuditionOutcome press(const bind::AuditionPress& press);
	/// @brief After the caller's reaction to @p done: the note code drawn again with @p again. The caller alerts
	///        SESSION for `done.alert_session`, after the drum's selection, which resets the LEDs.
	void show(const bind::AuditionPress& press, const AuditionOutcome& done, bool again);
	/// @brief The velocity row @p y sounds at: the instrument's default while its audition is held and not silent,
	///        averaged with the velocities of the edit pads held on it while nothing plays. None for none.
	[[nodiscard]] std::optional<AuditionVelocity> velocity(project::ClipAddress clip, uint8_t y);
	/// @brief Row @p y's sound brought in line with `velocity`: stopped, started, or started again at another.
	void reassess(project::ClipAddress clip, uint8_t y);
	void reassess_all(project::ClipAddress clip);
	/// @brief An audition ended: with @p reselect the lowest row still held selected and named, else with none left
	///        the auditions end.
	void some_ended(project::ClipAddress clip, bool reselect);
	/// @brief Every audition let go and silenced. The caller decides whether any is held (legacy's auditioning mode).
	void cancel_all(project::ClipAddress clip);
	/// @brief Every audition but the selected row's let go.
	void cut_to_one(project::ClipAddress clip);

private:
	/// @brief What row @p y's audition names, shown and owned by the session's readout.
	void name(project::ClipAddress clip, uint8_t y);
	void start(const bind::AuditionPress& press, const bind::AuditionFacts& facts, const bind::AuditionTarget& target,
	           AuditionOutcome& out);
	void finish(const bind::AuditionPress& press, const bind::AuditionTarget& target);

	NoteEditSession* session_;
	bind::AuditionVoices* voices_;
};

} // namespace deluge::ui::scenes::services
