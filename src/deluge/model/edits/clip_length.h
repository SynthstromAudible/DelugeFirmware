#pragma once

/// @file
/// @brief A clip's length as model operations: SetClipLength (any clip), SetAudioClipLength (an audio clip's marker
///        and length together), their shared inverse, and the turns' run (a shortening run resumed by a lengthening).

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/reversible_edit.h"
#include "model/note/note_vector.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>
#include <vector>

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

/// @brief A clip's length state, as an inverse: its length, an audio marker, the notes and own lengths of the rows
///        a change of length reaches, and the lanes it trimmed. Undo restores the marker, the length, then the rows (a
///        restore that shortens would otherwise trim what it put back); the lanes go before a shortening and after a
///        lengthening, so the length's own trim never reaches them.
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

	/// @brief The state of @p clip that a change to @p new_length would change: its length, @p marker's position when
	///        given, and the rows a shortening trims or resets.
	/// @return The state, or an empty Inverse with no room or a reached row with no id (the history then breaks).
	[[nodiscard]] static Inverse of(::Clip& clip, uint32_t new_length, std::optional<AudioMarker::Which> marker);

	/// @param clip   The clip.
	/// @param length Its length.
	/// @param marker Its marker, when it had one moved.
	/// @param rows   The rows' state, taken.
	/// @param merges Whether a later length change of the clip in the step merges into this state. A take's extend
	///               does not: an instant stop after it would put its trimmed rows back at the extend's older place.
	ClipLengthState(project::ClipId clip, uint32_t length, std::optional<AudioMarker> marker, std::vector<Row>&& rows,
	                bool merges = true)
	    : clip_(clip), length_(length), marker_(marker), rows_(std::move(rows)), merges_(merges) {}

	/// @return The state before, as ClipLengthState; Error::BUG for a gone clip or a row that cannot be had.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Error::UNSPECIFIED where a lane it holds has changed since; else Error::NONE.
	[[nodiscard]] Error refusal(Context& ctx) const override;
	/// @return Whether it holds lanes.
	[[nodiscard]] bool may_refuse() const noexcept override { return lanes_ && !lanes_->empty(); }
	/// @brief Its lanes' offsets moved with a preset save's baselines.
	void keep_values(const project::OwnerKey& set, const project::DocBaselines& before,
	                 const project::DocBaselines& after) override;
	/// @return Its own bytes, its rows' notes and its lanes' records.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return CLIP_LENGTH: a run of one clip's turns keeps the oldest state; none for a state that does not merge.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override {
		return merges_ ? std::optional{MergeKey::CLIP_LENGTH} : std::nullopt;
	}
	/// @return The clip's scope.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;
	/// @brief Holds @p row's state too, unless it holds that row already.
	void hold(Row&& row);
	/// @brief Holds @p lanes, the way back of the lanes the change trimmed.
	void hold_lanes(RecordedLanes&& lanes) { lanes_ = std::move(lanes); }
	/// @brief Takes the rows a later turn of the run reached and this state does not hold, its marker when this
	///        holds none, and its lanes (undone before this state's): undoing the run restores every one.
	[[nodiscard]] bool absorb(ReversibleEdit& newer) override;

private:
	project::ClipId clip_;
	uint32_t length_;
	std::optional<AudioMarker> marker_;
	std::vector<Row> rows_;
	bool merges_;
	std::optional<RecordedLanes> lanes_;
};

/// @brief A clip's length set: a shortening trims its rows (their notes and automation, the lanes recorded) and resets
/// a row's own length
///        it shrinks to. One clip's shortening turns are one run.
class SetClipLength final : public ReversibleEdit {
public:
	/// @param clip       The clip.
	/// @param length     Its new length, in ticks.
	/// @param may_resync Whether the playing clip resyncs (false where a recording just finished it).
	SetClipLength(project::ClipAddress clip, uint32_t length, bool may_resync = true)
	    : clip_(clip), length_(length), may_resync_(may_resync) {}

	/// @return ClipLengthState of the clip before; Error::BUG for a gone clip.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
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

/// @brief An audio clip's marker moved (the length reads it), then its length: one inverse restores both.
class SetAudioClipLength final : public ReversibleEdit {
public:
	/// @param clip   The audio clip.
	/// @param length Its new length, in ticks.
	/// @param marker The marker moved first, when one is.
	SetAudioClipLength(project::ClipAddress clip, uint32_t length, std::optional<AudioMarker> marker)
	    : clip_(clip), length_(length), marker_(marker) {}

	/// @return ClipLengthState of the clip before; Error::BUG for a gone clip or one that is not audio.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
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
