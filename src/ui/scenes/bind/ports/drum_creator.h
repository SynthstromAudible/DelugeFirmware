#pragma once

/// @file
/// @brief A kit clip's drum creator: what a press on a pad row with no drum, and the instrument buttons with a kit
///        row's audition held, make of the row.

#include "project/clip_address.h"
#include "project/drum_type.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/bind/ports/error_code.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief Which of the UI's legacy modes a kit row gesture holds while it lasts.
enum class KitRowMode : uint8_t {
	AddingRow,   ///< the drum creator is open
	DraggingRow, ///< a kit row is dragged
};

/// @brief What MIDI, CV or SYNTH did with the drum creator open.
struct DrumMade {
	bool closes;                    ///< whether the creator closes
	std::optional<DrumShown> shown; ///< the drum made, for the scene to name; none when none was (a browser opened)
};

/// @brief The drum creator, answered by the host for the current kit clip; another clip is left alone.
///
/// The creator opens on a press of an audition pad whose pad row shows no drum: the pad row it lands on, no further
/// than one past either end of the rows, is the caller's to hold, as is the drum the select encoder chooses for it.
class DrumCreator {
public:
	virtual ~DrumCreator() = default;
	/// @return Whether a press may open the creator now: the view takes the input, with no screen over it (`main`'s
	///         "not if we're actually not on this screen").
	[[nodiscard]] virtual bool may_open() const = 0;
	/// @return The kit's next (@p offset >= 0) or previous drum after @p from that no row of @p clip plays, no drum
	///         taking its turn in the cycle; none for no drum.
	[[nodiscard]] virtual std::optional<project::KitRowId>
	next_unused_drum(project::ClipAddress clip, std::optional<project::KitRowId> from, int8_t offset) const = 0;
	/// @return @p drum as the creator names it: its name and kind, "NONE" (a sound drum's kind) for none.
	[[nodiscard]] virtual DrumShown drum(project::ClipAddress clip, std::optional<project::KitRowId> drum) const = 0;
	/// @brief The creator let go: with @p drum chosen, the row with no drum pad row @p y shows, or a new row at that
	///        end of the rows, plays it (no undo step, as legacy).
	virtual void release(project::ClipAddress clip, int16_t y, std::optional<project::KitRowId> drum) = 0;
	/// @brief MIDI, CV or SYNTH with the creator open on pad row @p y: a new drum of @p type for the row there (or a
	///        new row at that end), the row selected and its audition resumed while it is on the screen.
	/// @return Whether the creator closes (not, with nothing done, for a MIDI or gate drum on a kit with no id or
	///         during a count-in), and the drum made. The error when no row or no drum could be made (the creator
	///         closes).
	virtual std::expected<DrumMade, ErrorCode> create_drum(project::ClipAddress clip, int16_t y,
	                                                       project::DrumType type) = 0;
	/// @brief MIDI, CV or SYNTH with kit rows auditioned: every audition but the selected row's ended, that row's drum
	///        replaced by a new one of @p type (refused for one already of that type, but SYNTH) and its audition
	///        resumed. Nothing during a count-in.
	/// @return The drum made, for the scene to name (none when nothing was, or a browser opened); the error when no
	///         drum could be made.
	virtual std::expected<std::optional<DrumShown>, ErrorCode> replace_drum(project::ClipAddress clip,
	                                                                        project::DrumType type) = 0;
	/// @brief LOAD or KIT (the sample browser) or RECORD (@p record: the recorder) with the creator open on pad row
	///        @p y: the row with no drum there, or a new row at that end, gets a new sound drum and the guest opens on
	///        it. @p quiet (SHIFT held at the creator's press) keeps the browser from previewing samples.
	/// @return Whether the creator closes; false, with nothing done, for RECORD while a take records or audio is
	///         recorded, or during a count-in. The error when no row could be had or no drum made, or the guest
	///         refused to open.
	virtual std::expected<bool, ErrorCode> open(project::ClipAddress clip, int16_t y, bool record, bool quiet) = 0;
	/// @brief The same with kit rows auditioned, on the selected row: every audition ended, its drum silenced first.
	///        With a synth's rows auditioned, LOAD or KIT (not RECORD) ends every audition and opens the synth's first
	///        oscillator's file selector.
	/// @return Whether the guest opens; false, with nothing done, for RECORD while a take records or audio is
	///         recorded, during a count-in, or for a clip that is neither a kit nor (without @p record) a synth. The
	///         error when no drum could be made or the guest refused to open.
	virtual std::expected<bool, ErrorCode> open_on_audition(project::ClipAddress clip, bool record) = 0;
	/// @brief SELECT held with a turn while kit rows are auditioned: every audition but the selected row's ended, the
	///        row's sounding note and audition stopped, its drum flipped to the next (@p offset > 0) or previous
	///        unused drum (`ClipEdits::flip_drum`), then its audition resumed. Nothing during a count-in.
	/// @return The pad row whose drum flipped, for the caller to show its name (`AuditionVoices::shown`); none when
	///         nothing was done; the error when the drum could not change (its audition is resumed all the same).
	virtual std::expected<std::optional<uint8_t>, ErrorCode> flip_auditioned(project::ClipAddress clip,
	                                                                         int8_t offset) = 0;
	/// @brief LOAD held with the randomizer's pad: the Drum Randomizer over every unmuted row with notes (AFFECT_ENTIRE
	///        held), the auditioned rows, or else the selected drum, each landing on a random file from its sample's
	///        folder. Nothing while a randomize still walks.
	/// @return Whether some chosen row's drum could be randomized; if not, the press is an edit pad's. LOAD's hold
	///         ends either way.
	virtual bool randomize(project::ClipAddress clip) = 0;
	/// @brief SAVE over a kit row's one held note, the press already ended in the session: the press's end and the
	///        row's audition reassessed (pad row @p y), then @p row deleted in one undo step, its drum kept in the kit
	///        until a save prunes it (`ClipEdits::delete_kit_row`).
	virtual void delete_row(project::NoteRowAddress row, uint8_t y) = 0;
	/// @brief @p mode held (@p held) or let go, for the legacy readers of the UI's mode. Letting go of the creator's
	///        mode leaves a mode `create_drum` moved on to.
	virtual void hold_mode(KitRowMode mode, bool held) {
		(void)mode;
		(void)held;
	}
	/// @brief Whether a walk of loads holds the UI's gate (a drum randomize or a folder import:
	///        `UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES`), in which the view's buttons, LOAD's among them, act on
	///        nothing.
	[[nodiscard]] virtual bool loading() const { return false; }
};

} // namespace deluge::ui::scenes::bind
