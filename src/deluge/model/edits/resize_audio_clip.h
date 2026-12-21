#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "project/clip_address.h"

import std.compat;

class Action;

namespace deluge::edits {

/// @brief Resize an audio clip by one of its length gestures: the gesture's arithmetic (the sample's markers and the
///        length each kind gives), applied as SetAudioClipLength.
///
/// A marker drag (END, START, and NO_STRETCH with a sample) is one undo step of its own, whose undo restores marker and
/// length together. A length turn (STRETCH, NO_STRETCH without a sample, TO_SAMPLE_LENGTH) goes through
/// apply_clip_length: a lengthening resumes a shortening run of the clip, successive turns coalesce by clip, a paste
/// being built absorbs either.
class ResizeAudioClip final : public Edit {
public:
	/// @brief What the gesture moves.
	enum class Kind : uint8_t {
		END,              ///< the sample's end (its start, reversed) dragged to a new clip length
		START,            ///< the sample's start (its end, reversed) dragged to a new start tick
		STRETCH,          ///< the clip lengthened or shortened, the sample timestretched to fill it
		NO_STRETCH,       ///< STRETCH, then the sample's end moved with it so it keeps its speed
		TO_SAMPLE_LENGTH, ///< the clip's length set to its sample's
	};

	/// @param clip       The audio clip.
	/// @param kind       What the gesture moves.
	/// @param new_length The new length in ticks; START's new start tick; not read for TO_SAMPLE_LENGTH.
	/// @param old_length The length the gesture started from, which says whether it lengthens or shortens.
	ResizeAudioClip(project::ClipAddress clip, Kind kind, int32_t new_length, int32_t old_length)
	    : clip_(clip), kind_(kind), new_length_(new_length), old_length_(old_length) {}

	/// @copydoc Edit::apply
	/// @return Error::UNSPECIFIED where the clip is not an audio clip of the song, START or TO_SAMPLE_LENGTH has no
	/// sample to measure, or NO_STRETCH asks for no length or more than kMaxSequenceLength.
	Error apply(Context& ctx) override;

	/// @brief The undo step a length turn or NO_STRETCH was logged in (not an END or START drag's), or null: what a
	/// redo of it scrolls the view back to, which the view learns only after it scrolls.
	[[nodiscard]] ::Action* lengthAction() const { return length_action_; }

private:
	project::ClipAddress clip_;
	Kind kind_;
	int32_t new_length_;
	int32_t old_length_;
	::Action* length_action_{nullptr};
};

} // namespace deluge::edits
