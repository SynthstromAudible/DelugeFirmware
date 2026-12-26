#pragma once

/// @file
/// @brief A clip's length as model operations: SetClipLength (any clip), SetAudioClipLength (an audio clip's marker
///        and length together), and the turns' run (a shortening run resumed by a lengthening).

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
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
