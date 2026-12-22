#pragma once

/// @file
/// @brief The session's edits of the song: a clip made, cloned, removed or turned into an audio clip, a pending
///        overdub, a held clip placed into the arrangement, and a clip's colour. Every clip is named by its model
///        address; a refusal names what legacy's popup said (the host shows that popup, as legacy did).

#include "project/clip_address.h"
#include "project/track_kind.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief Why an edit did nothing.
enum class EditRefusal : uint8_t {
	Pending,                ///< a preset is being acquired: the clip comes when it lands
	FinalClip,              ///< the song's last real session clip may not go
	SyncScalingClip,        ///< the clip the tempo scales to may not go
	RecordingInProgress,    ///< a linearly recording clip may not be cloned
	CantCloneRecording,     ///< (grid) a recording clip may not be copied
	TargetFull,             ///< (grid) the target pad already holds a clip
	CantConvertType,        ///< an audio clip may not become an instrument clip, nor the reverse
	InstrumentHasClips,     ///< a track with other clips or arrangement instances may not become audio
	NotEmpty,               ///< only an empty clip may change to or from a kit, or become audio
	RecordingToArrangement, ///< the song records to the arrangement
	BreachesMaxLength,      ///< the arrangement instance would run past the arrangement's end
	OverdubWhileSoloing,    ///< no overdub while clips solo
	NothingThere,           ///< no clip, or nothing to do
	InsufficientRam,
	NoUnusedChannels, ///< a MIDI or CV change found no channel free
	Overlaps, ///< (arranger) the instance's new place overlaps another, runs outside the arrangement, or its clip
	          ///< cannot leave its track
	NotAudio, ///< (arranger) an instance with a clip moves to another track only from audio track to audio track
	TrackHasSessionClips, ///< a track whose clips are still in the session may not go
	EmptyInstance,        ///< (arranger) an instance with no clip may not move to the session
};

/// @brief Where a new or cloned clip goes: a row of the rows layout (the session index it takes), or a track and
///        section of the grid.
struct ClipPlace {
	std::optional<int32_t> row;    ///< the rows layout's session index
	std::optional<uint32_t> track; ///< the grid's track, by output id; none for a new track
	uint8_t section = 0;           ///< the grid's section
	bool operator==(const ClipPlace&) const = default;
};

/// @brief Where a held clip's arrangement instance went, for the arranger to take the hold over.
struct ArrangementPlacement {
	uint32_t output_id = 0;
	uint32_t instance_id = 0;
	int32_t pos = 0;        ///< the instance's start
	int32_t length = 0;     ///< the clip's loop length
	int32_t later_by = 0;   ///< how far after the pressed position it landed
	int32_t row_scroll = 0; ///< the arrangement's y scroll that puts the output under the pressed row
	bool operator==(const ArrangementPlacement&) const = default;
};

/// @brief The session's edits. The app runs them on the song; a spec records them.
class SessionEdits {
public:
	virtual ~SessionEdits() = default;
	/// @brief A new clip of @p kind at @p place, on a new track. A synth or kit acquires its preset first and answers
	///        `Pending`; its completion makes the clip.
	virtual std::expected<project::ClipAddress, EditRefusal> create_clip(project::TrackKind kind, ClipPlace place) = 0;
	/// @brief A copy of @p from at @p place: the rows layout's next section, or the grid's pad.
	virtual std::expected<project::ClipAddress, EditRefusal> clone_clip(project::ClipAddress from, ClipPlace place) = 0;
	/// @brief A clip of @p kind on a new track in @p section (the grid's new-track column, the kind New Clip Type
	///        chose). A synth or kit acquires its preset first and answers `Pending`; its completion makes the clip.
	virtual std::expected<project::ClipAddress, EditRefusal> create_grid_track(project::TrackKind kind,
	                                                                           uint8_t section) = 0;
	/// @brief A new empty clip on track @p output_id in @p section (the grid's empty pad on an existing track).
	virtual std::expected<project::ClipAddress, EditRefusal> create_clip_in_track(uint32_t output_id,
	                                                                              uint8_t section) = 0;
	/// @brief @p clip taken out by the session itself (a pending overdub's pad): no undo step.
	virtual std::expected<void, EditRefusal> remove_clip(project::ClipAddress clip) = 0;
	/// @brief @p clip deleted by the user (SAVE with it held): one undo step where the song allows one.
	virtual std::expected<void, EditRefusal> delete_clip(project::ClipAddress clip) = 0;
	/// @brief An empty instrument clip, alone on its track, replaced by an audio clip.
	virtual std::expected<project::ClipAddress, EditRefusal> convert_to_audio(project::ClipAddress clip) = 0;
	/// @brief A pending overdub below @p above (session index @p row), recording from the clip's next loop.
	virtual std::expected<project::ClipAddress, EditRefusal> pending_overdub(project::ClipAddress above, int32_t row,
	                                                                         bool continuous_layering) = 0;
	/// @brief @p clip's instance placed into the arrangement at the arranger's column @p pressed_x, after any
	///        instance already there, with the arranger's scroll putting the output on @p pressed_y.
	virtual std::expected<ArrangementPlacement, EditRefusal>
	insert_into_arrangement(project::ClipAddress clip, int32_t pressed_x, int32_t pressed_y) = 0;
	/// @brief The layout switched to the grid (@p grid) or the rows with each scroll as it stands: the macros' way in
	///        and out of the grid, which the switch's own reset of the scroll would undo.
	virtual void show_layout(bool grid) = 0;
	/// @brief @p clip held: the song's current clip, its knobs on the mod encoders (`beginHoldingClipPress`); none,
	///        the hold over: the knobs back on the song (`clipPressEnded`), the current clip left as it is.
	virtual void focus_clip(std::optional<project::ClipAddress> clip) = 0;
	/// @brief RECORD held as SESSION goes down with the song stopped: the arrangement recorded from the arranger's
	///        scroll, every active clip's first instance placed there and playback started
	///        (`SessionView::buttonAction`'s SESSION arm). RECORD's press is used up either way.
	/// @return Whether recording began; false when the song is already playing or the placement fails (its error
	///         shown).
	virtual bool record_arrangement() = 0;
	/// @brief The arrangement record ended by SESSION's release: each active clip's instance ends where the record has
	///        got to, the clips cloned for it resume.
	/// @return Whether one was under way to end.
	virtual bool end_arrangement_record() = 0;
	/// @brief The song's affect-entire flipped (AFFECT ENTIRE from no mode), the knobs on the song again.
	virtual void toggle_affect_entire() = 0;
	/// @brief The song transposed by @p offset (Y_ENC held while the vertical encoder turns): a semitone a detent in
	///        a chromatic song, a scale degree in a scale.
	/// @param master SHIFT is down: the master transpose interval moves by @p offset instead, and the song is left as
	/// it
	///        is.
	/// @return Whether anything moved: false when the song has no scale-mode clip to transpose.
	virtual bool transpose(int8_t offset, bool master) = 0;
	/// @brief @p clip's colour moved @p offset steps.
	virtual void shift_clip_colour(project::ClipAddress clip, int8_t offset) = 0;
	/// @brief @p clip moved one place along the session's order (@p direction +1 up, -1 down), as the rows layout's
	///        vertical turn drags a held clip.
	/// @return Whether it moved (not past either end).
	virtual bool move_clip(project::ClipAddress clip, int8_t direction) = 0;
	/// @brief The session's layout switched (SESSION held + SELECT): to the rows, scrolled to show the last clips at
	/// the
	///        bottom; to the grid, scrolled home.
	virtual void set_layout(bool grid) = 0;
	/// @brief The grid scrolled by @p dx tracks and @p dy sections, clamped to the tracks and sections there are.
	virtual void scroll_grid(int32_t dx, int32_t dy) = 0;
	/// @brief The rows layout scrolled to @p scroll (the session index on the bottom row), as the song keeps it.
	virtual void set_rows_scroll(int32_t scroll) = 0;
};

} // namespace deluge::ui::scenes::bind
