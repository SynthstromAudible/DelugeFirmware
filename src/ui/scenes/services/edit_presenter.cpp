#include "ui/scenes/services/edit_presenter.h"

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "project/midi_channels.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/shell/notices.h"

#include <cstdint>
#include <string>
#include <variant>

namespace deluge::ui::scenes::services {
namespace {

/// @brief A swap's refusal, as the popup that says why.
void present_refusal(base::notify::Refusal why) {
	using base::notify::Refusal;
	l10n::String text{};
	switch (why) {
	case Refusal::NoUnusedChannels:
		text = l10n::String::STRING_FOR_NO_UNUSED_CHANNELS;
		break;
	case Refusal::ClipInArranger:
		text = l10n::String::STRING_FOR_CLIP_HAS_INSTANCES_IN_ARRANGER;
		break;
	case Refusal::ClipRecording:
		text = l10n::String::STRING_FOR_CLIP_IS_RECORDING;
		break;
	default:
		return;
	}
	(void)base::notify::notice_popup(static_cast<uint16_t>(text), shell::kPopupTypeGeneral, false);
}

/// @return The popup a session edit's refusal for @p why shows; 0 for a refusal shown no other way than by what did not
///         change.
uint16_t session_refusal_text(bind::EditRefusal why) {
	using bind::EditRefusal;
	using l10n::String;
	switch (why) {
	case EditRefusal::RecordingInProgress:
		return static_cast<uint16_t>(String::STRING_FOR_RECORDING_IN_PROGRESS);
	case EditRefusal::FinalClip:
		return static_cast<uint16_t>(String::STRING_FOR_CANT_REMOVE_FINAL_CLIP);
	case EditRefusal::InstrumentHasClips:
		return static_cast<uint16_t>(String::STRING_FOR_INSTRUMENTS_WITH_CLIPS_CANT_BE_TURNED_INTO_AUDIO_TRACKS);
	case EditRefusal::RecordingToArrangement:
		return static_cast<uint16_t>(String::STRING_FOR_RECORDING_TO_ARRANGEMENT);
	case EditRefusal::OverdubWhileSoloing:
		return static_cast<uint16_t>(String::STRING_FOR_CANT_CREATE_OVERDUB_WHILE_CLIPS_SOLOING);
	case EditRefusal::BreachesMaxLength:
		return static_cast<uint16_t>(String::STRING_FOR_CLIP_WOULD_BREACH_MAX_ARRANGEMENT_LENGTH);
	case EditRefusal::CantConvertType:
		return static_cast<uint16_t>(String::STRING_FOR_CANT_CONVERT_TYPE);
	default:
		return 0;
	}
}

/// @brief What a session edit that went on despite @p what shows.
void present_session_note(base::notify::Refusal what) {
	using base::notify::Refusal;
	if (what == Refusal::SwitchingToTrackFailed) {
		(void)base::notify::notice_popup(static_cast<uint16_t>(l10n::String::STRING_FOR_SWITCHING_TO_TRACK_FAILED),
		                                 shell::kPopupTypeNone, false);
	}
	else if (what == Refusal::Copied) {
		(void)base::notify::notice_popup("COPIED", shell::kPopupTypeNone, false);
	}
}

/// @brief What the drum randomizer says it did: the one row's new sample, or which rows it took.
void present_randomized(const base::notify::RandomizedOutcome& randomized) {
	using base::notify::RandomScope;
	if (randomized.scope == RandomScope::OneRow) {
		(void)base::notify::notice_popup(std::string_view{randomized.name.data()}, shell::kPopupTypeNone, false);
	}
	else {
		(void)base::notify::notice_popup(randomized.scope == RandomScope::ActiveRows ? "Randomized active rows"
		                                                                             : "Randomized selected rows",
		                                 shell::kPopupTypeNone, false);
	}
}

/// @return A MIDI track's channel as its readout shows it: the channel and its sub-slot letter, an MPE zone, or the
///         transpose channel.
std::string channel_readout(const base::notify::ChannelOutcome& changed) {
	if (changed.channel < 16) {
		std::string text = std::to_string(changed.channel + 1);
		if (changed.suffix != '\0') {
			text += changed.suffix;
		}
		return text;
	}
	if (changed.channel == deluge::project::kMidiChannelLowerZone) {
		return "Lower";
	}
	if (changed.channel == deluge::project::kMidiChannelUpperZone) {
		return "Upper";
	}
	return "Transpose";
}

} // namespace

void EditPresenter::on_outcome(const base::notify::Outcome& outcome) {
	using base::notify::OutcomeKind;
	switch (outcome.kind) {
	case OutcomeKind::InstrumentReplaced: {
		// A view that will not show the new instrument at once gets a word of confirmation.
		const auto& replaced = std::get<base::notify::InstrumentOutcome>(outcome.payload);
		if (replaced.how == base::notify::Replacement::SwitchedToCv && !replaced.clip_screen) {
			(void)base::notify::notice_popup("Instrument switched to CV channel", shell::kPopupTypeNone, false);
		}
		return;
	}
	case OutcomeKind::OutputRefused:
		present_refusal(
		    static_cast<base::notify::Refusal>(std::get<base::notify::RefusalOutcome>(outcome.payload).why));
		return;
	case OutcomeKind::SessionEditRefused:
		if (const uint16_t text = session_refusal_text(
		        static_cast<bind::EditRefusal>(std::get<base::notify::RefusalOutcome>(outcome.payload).why));
		    text != 0) {
			(void)base::notify::notice_popup(text, shell::kPopupTypeNone, false);
		}
		return;
	case OutcomeKind::RowsRandomized:
		present_randomized(std::get<base::notify::RandomizedOutcome>(outcome.payload));
		return;
	case OutcomeKind::ClaimRefused:
		// The one refusal a claim raises: its audio clip is recording.
		(void)base::notify::notice_popup(static_cast<uint16_t>(l10n::String::STRING_FOR_CLIP_IS_RECORDING),
		                                 shell::kPopupTypeNone, false);
		return;
	case OutcomeKind::SessionEditNoted:
		present_session_note(
		    static_cast<base::notify::Refusal>(std::get<base::notify::RefusalOutcome>(outcome.payload).why));
		return;
	case OutcomeKind::OutputChannelChanged:
		(void)base::notify::notice_popup(channel_readout(std::get<base::notify::ChannelOutcome>(outcome.payload)),
		                                 shell::kPopupTypeGeneral, false);
		return;
	default:
		return;
	}
}

} // namespace deluge::ui::scenes::services
