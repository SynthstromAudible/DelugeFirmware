#pragma once

/// @file
/// @brief The popups a track edit's refusal raises, from why the track edits port refused it and which edit asked.

#include "base/error.h"
#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/session_edits.h"

import std.compat;

namespace deluge::ui::scenes::services {

/// @brief The track edit a refusal answers: a type button or a preset step, a conversion to audio, or a deletion.
enum class TrackRefusalFrom : uint8_t { ChangeType, BecomeAudio, Delete };

namespace detail {
/// @return The popup @p why shows for the edit @p from; none for a refusal shown only by what did not change.
inline std::optional<l10n::String> track_refusal_text(bind::EditRefusal why, TrackRefusalFrom from) {
	using bind::EditRefusal;
	using l10n::String;
	if (why == EditRefusal::RecordingToArrangement && from != TrackRefusalFrom::Delete) {
		return String::STRING_FOR_RECORDING_TO_ARRANGEMENT;
	}
	switch (from) {
	case TrackRefusalFrom::ChangeType:
		if (why == EditRefusal::CantConvertType) {
			return String::STRING_FOR_CANT_CONVERT_TYPE;
		}
		break;
	case TrackRefusalFrom::BecomeAudio:
		// A track with notes says what one with other clips says.
		if (why == EditRefusal::InstrumentHasClips || why == EditRefusal::NotEmpty) {
			return String::STRING_FOR_INSTRUMENTS_WITH_CLIPS_CANT_BE_TURNED_INTO_AUDIO_TRACKS;
		}
		break;
	case TrackRefusalFrom::Delete:
		switch (why) {
		case EditRefusal::FinalClip:
			return String::STRING_FOR_CANT_DELETE_FINAL_CLIP;
		case EditRefusal::InstrumentHasClips:
			return String::STRING_FOR_DELETE_ALL_TRACKS_CLIPS_FIRST;
		case EditRefusal::TrackHasSessionClips:
			return String::STRING_FOR_TRACK_STILL_HAS_CLIPS_IN_SESSION;
		default:
			break;
		}
		break;
	}
	return std::nullopt;
}
} // namespace detail

/// @brief What a track edit refused for @p why says, as the edit @p from words it. A refusal the track shows only by
///        not changing (a kit to or from a track with notes, nothing there, a preset still loading) says nothing.
inline void show_track_refusal(bind::EditRefusal why, TrackRefusalFrom from) {
	if (why == bind::EditRefusal::InsufficientRam) {
		base::notify::notice_error_code(static_cast<int16_t>(std::to_underlying(Error::INSUFFICIENT_RAM)));
		return;
	}
	if (const std::optional<l10n::String> text = detail::track_refusal_text(why, from)) {
		(void)base::notify::notice_popup(static_cast<uint16_t>(std::to_underlying(*text)), 0, false);
	}
}

/// @brief @p done's refusal, if it has one, said as the arranger says it: the error it ran into, or that an empty
///        instance may not move to the session; any other refusal is taken silently.
template <typename T>
void show_instance_refusal(const std::expected<T, bind::InstanceRefusal>& done) {
	if (done) {
		return;
	}
	if (done.error().error.has_value()) {
		base::notify::notice_error_code(done.error().error->code);
		return;
	}
	if (done.error().why == bind::EditRefusal::EmptyInstance) {
		(void)base::notify::notice_popup(
		    static_cast<uint16_t>(
		        std::to_underlying(l10n::String::STRING_FOR_EMPTY_CLIP_INSTANCES_CANT_BE_MOVED_TO_THE_SESSION)),
		    0, false);
	}
}

/// @brief @p done's refusal, if it has one, said as show_track_refusal says it.
inline void show_track_refusal(const std::expected<void, bind::EditRefusal>& done, TrackRefusalFrom from) {
	if (!done) {
		show_track_refusal(done.error(), from);
	}
}

} // namespace deluge::ui::scenes::services
