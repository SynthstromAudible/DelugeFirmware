#include "model/edits/resize_audio_clip.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/consequence/consequence.h"
#include "model/edits/clip_length.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/model_stack.h"
#include "model/sample/sample.h"
#include "model/sample/sample_recorder.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"

import std.compat;

namespace deluge::edits {

namespace {

using Marker = AudioMarker::Which;

/// The steps of one resize, over the clip it resolved.
class Resize {
public:
	Resize(Context& ctx, project::ClipAddress address, ::AudioClip& clip) : ctx_(ctx), address_(address), clip_(clip) {}

	/// The sample the clip plays: the take while it records linearly, else its file.
	[[nodiscard]] ::Sample* playedSample() const {
		if (clip_.getCurrentlyRecordingLinearly()) {
			return clip_.recorder != nullptr ? clip_.recorder->sample : nullptr;
		}
		return static_cast<::Sample*>(clip_.sampleHolder.audioFile);
	}

	/// The sample the playback guide holds, which a length change without timestretching measures against.
	[[nodiscard]] ::Sample* guideSample() const {
		auto* holder = static_cast<SampleHolder*>(clip_.guide.audioFileHolder);
		return holder != nullptr ? static_cast<::Sample*>(holder->audioFile) : nullptr;
	}

	/// Drag the sample's end (its start, reversed) to make the clip @p newLength long. A missing @p sample clamps
	/// nothing.
	/// @return The undo step it was logged in, or null.
	::Action* sampleLength(const ::Sample* sample, int32_t newLength, int32_t oldLength, uint64_t oldLengthSamples) {
		if (oldLength == 0) {
			return nullptr;
		}
		const uint64_t newLengthSamples =
		    static_cast<uint64_t>(oldLengthSamples * static_cast<uint64_t>(newLength) + (oldLength >> 1))
		    / static_cast<uint32_t>(oldLength);
		int64_t newPos = 0;
		Marker marker = Marker::END;
		if (clip_.sampleControls.isCurrentlyReversed()) {
			newPos = std::max<int64_t>(
			    static_cast<int64_t>(clip_.sampleHolder.endPos) - static_cast<int64_t>(newLengthSamples), 0);
			marker = Marker::START;
		}
		else {
			newPos = static_cast<int64_t>(clip_.sampleHolder.startPos) + static_cast<int64_t>(newLengthSamples);
			if (sample != nullptr) {
				newPos = std::min<int64_t>(newPos, static_cast<int64_t>(sample->lengthInSamples));
				// Snap to the loop marker written in the file, within ten samples of it.
				if (sample->fileLoopStartSamples != 0
				    && std::abs(newPos - static_cast<int64_t>(sample->fileLoopStartSamples)) < 10) {
					newPos = static_cast<int64_t>(sample->fileLoopStartSamples);
				}
			}
		}
		const ActionType type =
		    newLength < oldLength ? ActionType::CLIP_LENGTH_DECREASE : ActionType::CLIP_LENGTH_INCREASE;
		return markedLength(marker, newPos, static_cast<uint32_t>(newLength), type);
	}

	/// Drag the sample's start (its end, reversed) to start the clip at @p newStartTicks.
	void sampleStart(const ::Sample& sample, int32_t newStartTicks, int32_t oldLength, uint64_t oldLengthSamples) {
		if (oldLength == 0) {
			return;
		}
		const int32_t newLengthTicks = std::max(oldLength - newStartTicks, 1);
		const uint64_t newLengthSamples =
		    static_cast<uint64_t>(oldLengthSamples * static_cast<uint64_t>(newLengthTicks) + (oldLength / 2))
		    / static_cast<uint32_t>(oldLength);
		Marker marker = Marker::START;
		int64_t newPos = 0;
		if (clip_.sampleControls.isCurrentlyReversed()) {
			newPos = static_cast<int64_t>(
			    std::min<uint64_t>(clip_.sampleHolder.startPos + newLengthSamples, sample.lengthInSamples));
			marker = Marker::END;
		}
		else {
			newPos = std::max<int64_t>(static_cast<int64_t>(clip_.sampleHolder.endPos - newLengthSamples), 0);
		}
		const ActionType type =
		    newLengthTicks < oldLength ? ActionType::CLIP_LENGTH_DECREASE : ActionType::CLIP_LENGTH_INCREASE;
		markedLength(marker, newPos, static_cast<uint32_t>(newLengthTicks), type);
	}

	/// Lengthen or shorten the clip to @p newLength, the sample timestretched to fill it.
	/// @return The undo step it was logged in, or null.
	::Action* length(int32_t newLength, int32_t oldLength) {
		if (newLength > oldLength) {
			if (newLength <= static_cast<int32_t>(kMaxSequenceLength)) {
				return setLength(static_cast<uint32_t>(newLength));
			}
		}
		else if (newLength < oldLength && newLength > 0) {
			return setLength(static_cast<uint32_t>(newLength));
		}
		return nullptr;
	}

private:
	/// Move @p marker to @p newPos, then the length, as one undo step of its own (a drag never joins a run): its
	/// inverse restores both.
	/// @return The undo step, or null.
	::Action* markedLength(Marker marker, int64_t newPos, uint32_t newLength, ActionType type) {
		SetAudioClipLength edit{address_, newLength,
		                        AudioMarker{.which = marker, .pos = static_cast<uint64_t>(newPos)}};
		::Action* step = nullptr;
		(void)deluge::edits::apply(ctx_, edit, StepOpening{.type = type, .addition = ActionAddition::NOT_ALLOWED},
		                           &step);
		actionLogger.closeAction(type);
		return step;
	}

	/// A lengthening resumes a shortening run of this clip first; successive turns coalesce; a paste being built
	/// absorbs either.
	::Action* setLength(uint32_t newLength) {
		SetAudioClipLength edit{address_, newLength, std::nullopt};
		::Action* step = nullptr;
		(void)apply_clip_length(ctx_, edit, project::ClipId{address_.clip_id}, newLength, &step);
		return step;
	}

	Context& ctx_;
	project::ClipAddress address_;
	::AudioClip& clip_;
};

} // namespace

Error ResizeAudioClip::apply(Context& ctx) {
	::Clip* found = ctx.song.clipForId(clip_.clip_id);
	if (found == nullptr || found->type != ClipType::AUDIO) {
		return Error::UNSPECIFIED;
	}
	auto& clip = *static_cast<::AudioClip*>(found);
	Resize resize{ctx, clip_, clip};
	const int32_t oldLength = clip.loopLength();
	const auto oldLengthSamples = static_cast<uint64_t>(clip.sampleHolder.getDurationInSamples(true));

	switch (kind_) {
	case Kind::END:
		(void)resize.sampleLength(resize.playedSample(), new_length_, oldLength, oldLengthSamples);
		return Error::NONE;
	case Kind::START: {
		const ::Sample* sample = resize.playedSample();
		if (sample == nullptr) {
			return Error::UNSPECIFIED;
		}
		resize.sampleStart(*sample, new_length_, oldLength, oldLengthSamples);
		return Error::NONE;
	}
	case Kind::STRETCH:
		length_action_ = resize.length(new_length_, old_length_);
		return Error::NONE;
	case Kind::NO_STRETCH:
		// The sample's end moves to whatever length the clip gets, so a length no clip may have is refused whole.
		if (new_length_ <= 0 || new_length_ > static_cast<int32_t>(kMaxSequenceLength)) {
			return Error::UNSPECIFIED;
		}
		// With a sample, the length and its end marker move as one step, so one undo restores both. Without one there
		// is no marker to move, and it is a plain length turn.
		if (const ::Sample* sample = resize.guideSample(); sample != nullptr) {
			if (new_length_ != oldLength) {
				length_action_ = resize.sampleLength(sample, new_length_, oldLength, oldLengthSamples);
			}
			return Error::NONE;
		}
		length_action_ = resize.length(new_length_, old_length_);
		return Error::NONE;
	case Kind::TO_SAMPLE_LENGTH: {
		auto* holder = static_cast<SampleHolder*>(clip.guide.audioFileHolder);
		if (holder == nullptr) {
			return Error::UNSPECIFIED;
		}
		length_action_ = resize.length(holder->getLoopLengthAtSystemSampleRate(true), oldLength);
		return Error::NONE;
	}
	}
	return Error::UNSPECIFIED;
}

} // namespace deluge::edits
