#pragma once

/// @file
/// @brief The clip-screen edits a scene asks for: scale mode, the key, the instrument, a new kit row, the knobs' reach,
///        the keyboard's state, a quantize turn, the screen's transpose, and a kit's rows (a drum made, a row deleted,
///        dragged or re-ordered, a drum flipped). Named as the model's gestures; the host applies each as legacy's
///        clip screens do, the kit rows through their Edits.

#include "project/clip_address.h"
#include "project/drum_type.h"
#include "project/keyboard_state.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/error_code.h"

import std.compat;

import deluge.music.core;

namespace deluge::ui::scenes::bind {

/// @brief Which end of a kit clip's rows a new row goes at.
enum class KitRowEnd : uint8_t {
	Lowest,  ///< below its lowest row, the other rows keeping their colours
	Highest, ///< above its highest row
};

/// @brief Who presents a scale-mode change: what the host does beyond the clip's own rows.
enum class ScalePresentation : uint8_t {
	Scene,      ///< the scene redraws and shows the key itself; the host moves only the clip's rows and scroll
	ClipScreen, ///< the clip screen's entry or exit: the MIDI-transpose refusal and the device hook
};

/// @brief Where a scale-mode entry puts the root note, and who presents it.
///
/// A default entry has the song's default root, pinned where it shows. A root note is for
/// ScalePresentation::Scene and a pad row for ScalePresentation::ClipScreen.
struct ScaleEntry {
	ScalePresentation presentation{ScalePresentation::Scene};
	std::optional<int8_t> root_note; ///< the root's note, the scroll kept on the same notes
	std::optional<uint8_t> pad_row;  ///< the root is this pad row's pitch, that row kept where it is

	/// @return The scene's entry on @p root, or on the default root with none, its scroll kept on the same notes.
	[[nodiscard]] static constexpr ScaleEntry scene_on(std::optional<int8_t> root) {
		return {.presentation = ScalePresentation::Scene, .root_note = root, .pad_row = std::nullopt};
	}
	/// @return The clip screen's entry on pad row @p y's pitch, or on the default root with none.
	[[nodiscard]] static constexpr ScaleEntry clip_screen_on(std::optional<uint8_t> y) {
		return {.presentation = ScalePresentation::ClipScreen, .root_note = std::nullopt, .pad_row = y};
	}
	bool operator==(const ScaleEntry&) const = default;
};

/// @brief What a clip screen's scale command did, for the scene to show: the refusal, then the key, then "USER".
struct ScaleOutcome {
	bool ran = false;     ///< the clip is the current instrument clip, so the host ran the command
	bool refused = false; ///< a MIDI clip on the transpose channel under chromatic control: CAN'T ENTER SCALE
	bool key = false;     ///< the clip entered scale mode or the root moved: the key to show
	bool user = false;    ///< the song's scale learned from the notes: "USER" to show
	bool operator==(const ScaleOutcome&) const = default;
};

/// @brief What SHIFT + KIT + SAVE's sweep of a kit clip's empty rows did.
enum class RowSweep : uint8_t {
	NotAKit, ///< no current kit clip: nothing done, nothing said
	NoNotes, ///< no row has notes, so none went ("AT LEAST ONE ROW NEEDS TO HAVE NOTES")
	Deleted, ///< the rows with no notes went, one kept ("DELETED UNUSED ROWS")
};

/// @brief Applies a scene's clip-screen edits. The app applies each; a spec records them.
class ClipEdits {
public:
	virtual ~ClipEdits() = default;
	/// @brief Put @p clip in scale mode as @p entry says, its rows moved onto the scale: one undo step, the device
	///        hook told. Under ScalePresentation::ClipScreen, a MIDI clip on the transpose channel under chromatic
	///        control refuses it. Nothing is shown: the scene shows the outcome (a ScalePresentation::Scene entry
	///        answers only `ran`).
	virtual ScaleOutcome enter_scale_mode(project::ClipAddress clip, ScaleEntry entry) = 0;
	/// @brief Take @p clip out of scale mode, its scroll kept on the root note when one is on screen (under
	///        ScalePresentation::Scene, on the same notes).
	virtual bool exit_scale_mode(project::ClipAddress clip, ScalePresentation presentation) = 0;
	/// @brief SCALE pressed with no other arm taking it: the UI's scale-button mode, which the sidebar's audition pads
	///        draw under, and the default root note (the song's key root) taken now, which the scene flashes on them
	///        while SCALE is held. Acts only while @p clip is the current instrument clip.
	virtual bool hold_scale_button(project::ClipAddress clip) = 0;
	/// @brief SCALE let go: the scale-button mode ended, and with it the scene's flash of the default root.
	virtual void release_scale_button() = 0;
	/// @brief Pad row @p y's pitch the song's root, that row kept where it is, the auditions ended: one undo step, the
	///        device hook told.
	virtual ScaleOutcome root_from_row(project::ClipAddress clip, uint8_t y) = 0;
	/// @brief The song's scale learned from the notes of the clips in scale mode, @p clip put in scale mode first when
	///        it is out of it: one undo step, the device hook told.
	virtual ScaleOutcome learn_user_scale(project::ClipAddress clip) = 0;
	/// @brief Move the song's key to @p root, @p clip's scroll kept on the same notes: one undo step.
	virtual bool change_root_note(project::ClipAddress clip, int8_t root) = 0;
	/// @brief Cycle the song's scale to the next: one undo step.
	virtual bool cycle_scale() = 0;
	/// @brief Set the song's scale to @p scale, with the scale's name in a popup (legacy's `setScale`): one undo step.
	virtual bool set_scale(music::ScaleChoice scale) = 0;
	/// @brief The instrument button for @p kind on @p clip, as the keyboard's: with SHIFT held a new instrument (an FM
	///        synth with MOD7 held), otherwise the clip's instrument changed to @p kind. A synth or kit completes
	///        later, when the preset acquirer lands it; the keyboard's layout is refreshed then.
	virtual bool change_device(project::ClipAddress clip, project::TrackKind kind) = 0;
	/// @brief Start a new kit row on @p clip from its selected drum: the drum creator (the caller ends its audition
	///        first).
	/// @return Whether the creator opened; the error that made no drum or kept the creator shut.
	virtual std::expected<bool, ErrorCode> add_kit_row(project::ClipAddress clip) = 0;
	/// @brief Whether @p clip's knobs reach its whole kit rather than its selected drum.
	virtual void set_affect_entire(project::ClipAddress clip, bool on) = 0;
	/// @brief CROSS SCREEN's toggle of @p clip's wrap editing: off when on; otherwise on, at the clip navigation's
	///        screen width, when @p clip spans more than one screen, or @p row (the automation note editor's row, an
	///        existing one only) does.
	virtual void toggle_wrap_editing(project::ClipAddress clip, std::optional<project::RowAddress> row) = 0;
	/// @brief Mark @p clip as shown on the keyboard (saved with the song: a reload opens it there).
	virtual void set_on_keyboard(project::ClipAddress clip, bool on) = 0;
	/// @brief Whether @p clip's own view is its automation view (CLIP on the keyboard toggles it).
	virtual void set_on_automation(project::ClipAddress clip, bool on) = 0;
	/// @brief Move @p clip's colours along the hue wheel by @p offset (SHIFT + a vertical turn); no undo step, as
	/// legacy.
	virtual void shift_colour(project::ClipAddress clip, int32_t offset) = 0;
	/// @brief Keep @p state as @p clip's keyboard state. Saved with the clip; no undo step.
	virtual void set_keyboard_state(project::ClipAddress clip, const project::KeyboardState& state) = 0;
	/// @brief One turn of a held quantize gesture on @p clip: the notes of @p rows (none: every row of the clip) moved
	///        @p amount tenths of the way to @p square_ticks' grid, or, @p amount negative, as far toward a seeded
	///        random place near each (humanize). Each row starts from its notes before the gesture's first turn, so
	///        @p amount is the gesture's running total, not this turn's change; a row an earlier turn reached and
	///        this one does not goes back to those notes. The turns are one NOTE_NUDGE undo step, which a turn that
	///        reaches no notes files too, empty.
	/// @param amount       Tenths, -10 (humanize fully) to 10 (onto the grid).
	/// @param square_ticks The grid, in ticks: a square's width.
	/// @return The rows whose notes this turn changed, for the repaint.
	virtual std::vector<project::NoteRowAddress> quantize(project::ClipAddress clip,
	                                                      std::optional<std::span<const project::NoteRowAddress>> rows,
	                                                      int8_t amount, uint32_t square_ticks) = 0;
	/// @brief The notes of @p clip, a melodic clip, starting in [@p start, @p end) moved @p offset steps along the key
	///        (down for @p offset < 0; the chromatic scale outside scale mode), wrapping within their octave when @p
	///        in_octave (X held with a vertical turn, Y held too for the octave): each row's notes go to the row its
	///        pitch steps to, an accidental keeping its distance from the in-scale row it shows beside, their MPE with
	///        them, in a NOTE_EDIT undo step that a further turn joins while it is open. Nothing moves when one of the
	///        rows would leave the playable range.
	/// @param start The first tick of the screen.
	/// @param end   The tick after its last.
	/// @return Whether any note moved.
	virtual bool transpose_screen(project::ClipAddress clip, int32_t start, int32_t end, int8_t offset,
	                              bool in_octave) = 0;

	/// @brief The drum creator's result on @p row, a kit clip's row: a new drum of @p type, selected (the scene names
	///        it). A MIDI or gate drum and its kit row are one undo step, and a row already playing a drum of that
	///        type is refused; a sound drum ends in the synth preset browser for the row, whose visit is one undo step.
	///        The row's old drum is the caller's to silence first, as its audition ends before the drum changes.
	/// @return Whether the drum was made or the browser opened; the error when no drum could be made.
	virtual std::expected<bool, ErrorCode> create_drum(project::NoteRowAddress row, project::DrumType type) = 0;
	/// @brief The drum creator's result for a new row at @p end of @p clip, a kit clip: the row made, then its drum as
	///        `create_drum` makes it, the row in the drum's undo step (a sound's: the browser visit's, which a cancel
	///        undoes, row and all).
	/// @return The row made; none when refused; the error when no row or no drum could be made.
	virtual std::expected<std::optional<project::NoteRowAddress>, ErrorCode>
	create_drum_row(project::ClipAddress clip, KitRowEnd end, project::DrumType type) = 0;
	/// @brief A kit row deleted (a held note's SAVE): one undo step, its drum staying in the kit; the rows' scroll
	///        kept on the rows that stay, no drum selected. Refused for a clip's only row.
	virtual bool delete_kit_row(project::NoteRowAddress row) = 0;
	/// @brief @p clip's rows with no notes deleted, one kept (SHIFT + KIT + SAVE): one undo step, the rows scrolled to
	///        the lowest. Nothing when no row has notes.
	/// @return What the sweep did, for `services::show_row_sweep`.
	virtual RowSweep delete_unused_kit_rows(project::ClipAddress clip) = 0;
	/// @brief A kit row dragged one place up (@p rows > 0) or down, the clip's rows scrolled by @p rows with it (the
	///        whole turn, so the row stays under the finger): one undo step a turn, which a redo scrolls back to.
	virtual bool move_kit_row(project::NoteRowAddress row, int32_t rows) = 0;
	/// @brief @p row moved to @p onto's place (two auditions held and the vertical encoder pressed): one undo step.
	virtual bool reorder_kit_row(project::NoteRowAddress row, project::NoteRowAddress onto) = 0;
	/// @brief @p row's drum changed to the kit's next (@p offset >= 0) or previous drum no row of the clip plays, or to
	///        none, wrapping back to its own when there is no other: one undo step; the drum it plays selected.
	/// @return The kit row it now plays; none for no drum, or when refused; the error when the change failed.
	virtual std::expected<std::optional<project::KitRowId>, ErrorCode> flip_drum(project::NoteRowAddress row,
	                                                                             int8_t offset) = 0;
	/// @brief The kit row @p drum of @p clip's kit removed with its drum (the drum creator's discarded drum): the row
	///        that played it plays the kit's first drum no row plays, and goes when that leaves it with no drum and
	///        no notes (the clip keeping a row). Recorded in no undo step.
	virtual void remove_drum(project::ClipAddress clip, project::KitRowId drum) = 0;
};

} // namespace deluge::ui::scenes::bind
