#pragma once

/// @file
/// @brief The popups a track edit's refusal raises, from why the track edits port refused it and which edit asked.

#include "base/error.h"
#include "base/notify/notice_queue.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/session_edits.h"

import std.compat;
import deluge.ui.l10n.id;

namespace deluge::ui::scenes::services {

/// @brief The track edit a refusal answers: a type button or a preset step, a conversion to audio, or a deletion.
enum class TrackRefusalFrom : uint8_t { ChangeType, BecomeAudio, Delete };

namespace detail {
/// @return The popup @p why shows for the edit @p from; none for a refusal shown only by what did not change.
inline std::optional<l10n::TextId> track_refusal_text(bind::EditRefusal why, TrackRefusalFrom from) {
	using bind::EditRefusal;
	using l10n::TextId;
	if (why == EditRefusal::RecordingToArrangement && from != TrackRefusalFrom::Delete) {
		return TextId::RecordingToArrangement;
	}
	switch (from) {
	case TrackRefusalFrom::ChangeType:
		if (why == EditRefusal::CantConvertType) {
			return TextId::CantConvertType;
		}
		break;
	case TrackRefusalFrom::BecomeAudio:
		// A track with notes says what one with other clips says.
		if (why == EditRefusal::InstrumentHasClips || why == EditRefusal::NotEmpty) {
			return TextId::InstrumentsWithClipsCantBeTurnedIntoAudioTracks;
		}
		break;
	case TrackRefusalFrom::Delete:
		switch (why) {
		case EditRefusal::FinalClip:
			return TextId::CantDeleteFinalClip;
		case EditRefusal::InstrumentHasClips:
			return TextId::DeleteAllTracksClipsFirst;
		case EditRefusal::TrackHasSessionClips:
			return TextId::TrackStillHasClipsInSession;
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
	if (const std::optional<l10n::TextId> text = detail::track_refusal_text(why, from)) {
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
		    static_cast<uint16_t>(std::to_underlying(l10n::TextId::EmptyClipInstancesCantBeMovedToTheSession)), 0,
		    false);
	}
}

/// @brief @p done's refusal, if it has one, said as show_track_refusal says it.
inline void show_track_refusal(const std::expected<void, bind::EditRefusal>& done, TrackRefusalFrom from) {
	if (!done) {
		show_track_refusal(done.error(), from);
	}
}

} // namespace deluge::ui::scenes::services
