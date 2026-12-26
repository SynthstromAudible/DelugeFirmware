#pragma once

/// @file
/// @brief A clip's length as model operations: SetClipLength (any clip), SetAudioClipLength (an audio clip's marker
///        and length together), a take's length state (ClipLengthState), and the turns' run (a shortening run resumed
///        by a lengthening).

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/note/note_vector.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"

import std.compat;

class Action;
class Clip;

namespace deluge::edits {

/// @brief An audio clip's sample marker at a position.
struct AudioMarker {
	/// @brief Which marker.
	enum class Which : uint8_t {
		START, ///< The sample's start.
		END,   ///< The sample's end.
	};
	Which which;  ///< The marker.
	uint64_t pos; ///< Its position, in samples.
};

/// @brief A take's extend undone: the clip's length before it, and the notes and own lengths of the rows that undoing
///        the extend reaches. Undo restores the length, then the rows (a restore that shortens would otherwise trim
///        what it put back); the step's lane record holds the lanes the change trimmed.
class ClipLengthState final : public ReversibleEdit {
public:
	/// @brief One row a length change reaches: trimmed, or its own length reset to the clip's.
	struct Row {
		project::NoteRowId id; ///< The row.
		int32_t y;             ///< Its y, where it is made again if gone.
		bool kit;              ///< Whether it is a kit's.
		NoteVector notes;      ///< Its notes.
		int32_t own_length;    ///< Its own loop length; 0 for the clip's.
	};

	/// @brief The state of @p clip that a change to @p new_length would change: its length, and the rows a shortening
	///        trims or resets.
	/// @return The state, or an empty Inverse with no room or a reached row with no id (the history then breaks).
	[[nodiscard]] static Inverse of(::Clip& clip, uint32_t new_length);

	/// @param clip   The clip.
	/// @param length Its length.
	/// @param rows   The rows' state, taken.
	ClipLengthState(project::ClipId clip, uint32_t length, std::vector<Row>&& rows = {})
	    : clip_(clip), length_(length), rows_(std::move(rows)) {}

	/// @return The state before, as ClipLengthState; Error::BUG for a gone clip or a row that cannot be had.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @brief In a step's pre-check, says what its revert leaves the clip's length and its rows holding, so the step's
	///        pairs that run after it are judged by that.
	/// @return Error::BUG for a clip neither the step's newer records nor the song hold; else Error::NONE.
	[[nodiscard]] Error refusal(Context& ctx) const override;
	/// @return True: a length change it makes back meets the lanes as the step's lane record leaves them (a shortening
	///         then finds nothing past the end to trim).
	[[nodiscard]] bool follows_lane_record() const noexcept override { return true; }
	/// @return Its own bytes and its rows' notes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;

private:
	project::ClipId clip_;
	uint32_t length_;
	std::vector<Row> rows_;
};

/// @brief A clip's length set: a shortening trims its rows (their notes, and the lanes, which the step's lane record
///        holds) and resets a row's own length it shrinks to. One clip's shortening turns are one run.
class SetClipLength final : public ReversibleEdit {
public:
	/// @param clip       The clip.
	/// @param length     Its new length, in ticks.
	/// @param may_resync Whether the playing clip resyncs (false where a recording just finished it).
	SetClipLength(project::ClipAddress clip, uint32_t length, bool may_resync = true)
	    : clip_(clip), length_(length), may_resync_(may_resync) {}

	/// @return Inverse{}: the step's pairs undo it (the clip's length, its rows, its lanes); Error::BUG for a gone
	///         clip.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return CLIP_LENGTH.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::CLIP_LENGTH; }
	/// @return The clip's scope.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::ClipAddress clip_;
	uint32_t length_;
	bool may_resync_;
};

/// @brief An audio clip's marker moved (the length reads it), then its length: one step's pairs restore both.
class SetAudioClipLength final : public ReversibleEdit {
public:
	/// @param clip   The audio clip.
	/// @param length Its new length, in ticks.
	/// @param marker The marker moved first, when one is.
	SetAudioClipLength(project::ClipAddress clip, uint32_t length, std::optional<AudioMarker> marker)
	    : clip_(clip), length_(length), marker_(marker) {}

	/// @return Inverse{}: the step's pairs undo it (the marker, the length, its lanes); Error::BUG for a gone clip or
	///         one that is not audio.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return CLIP_LENGTH.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::CLIP_LENGTH; }
	/// @return The clip's scope.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::ClipAddress clip_;
	uint32_t length_;
	std::optional<AudioMarker> marker_;
};

/// @brief [interaction] A recording's own length write (an instant stop's trim, a tempoless take's length):
/// SetClipLength
///        without a resync, in the take's RECORD step; with no step to open (a menu up), applied unrecorded.
/// @return The edit's error, with nothing changed; or Error::NONE.
Error set_recorded_length(Context& ctx, project::ClipId clip, uint32_t length);

/// @brief [interaction] A lengthening right after a shortening of @p clip: the open shortening run is undone first, so
///        what it trimmed comes back. The clip does not resync across the undo.
/// @return Whether a run was undone.
bool resume_trimmed_clip_run(Context& ctx, project::ClipId clip);

/// @brief [interaction] A clip-length turn of a gesture applied in its step: a lengthening resumes a shortening run
///        first; a turn joins a pattern paste being built, or its own clip's run of the same direction.
/// @param edit       The turn: SetClipLength or SetAudioClipLength of @p clip.
/// @param clip       The clip.
/// @param new_length The turn's length.
/// @param step       Set to the step the turn recorded into (null when none, or when the resume reached the length).
/// @return The turn's error, with nothing changed; or Error::NONE.
[[nodiscard]] Error apply_clip_length(Context& ctx, ReversibleEdit& edit, project::ClipId clip, uint32_t new_length,
                                      Action** step = nullptr);

} // namespace deluge::edits
