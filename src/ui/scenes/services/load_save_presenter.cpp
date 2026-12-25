#include "ui/scenes/services/load_save_presenter.h"

#include "base/notify/notice_queue.h"
#include "base/notify/outcome.h"
#include "gui/l10n/strings.h"
#include "ui/shell/notices.h"

import std.compat;

import deluge.base.text.number_format;

namespace deluge::ui::scenes::services {

namespace {

using base::notify::Document;
using base::notify::DocumentOutcome;
using base::notify::Notice;

[[nodiscard]] constexpr uint16_t id_of(l10n::String s) {
	return static_cast<uint16_t>(s);
}

/// @return The words for a refused DX7 cartridge.
[[nodiscard]] constexpr l10n::String dx_error_text(base::notify::DxCartridgeError why) {
	using base::notify::DxCartridgeError;
	switch (why) {
	case DxCartridgeError::FileTooSmall:
		return l10n::String::STRING_FOR_DX_ERROR_FILE_TOO_SMALL;
	case DxCartridgeError::NoSysexStart:
		return l10n::String::STRING_FOR_DX_ERROR_NO_SYSEX_START;
	case DxCartridgeError::NoSysexEnd:
		return l10n::String::STRING_FOR_DX_ERROR_NO_SYSEX_END;
	case DxCartridgeError::InvalidLength:
		return l10n::String::STRING_FOR_DX_ERROR_INVALID_LEN;
	case DxCartridgeError::ChecksumFail:
		return l10n::String::STRING_FOR_DX_ERROR_CHECKSUM_FAIL;
	case DxCartridgeError::SysexId:
		return l10n::String::STRING_FOR_DX_ERROR_SYSEX_ID;
	case DxCartridgeError::ReadError:
		return l10n::String::STRING_FOR_DX_ERROR_READ_ERROR;
	case DxCartridgeError::None:
		break;
	}
	return l10n::String::EMPTY_STRING;
}

/// @return The console line a good save of @p what ends with.
[[nodiscard]] constexpr uint16_t saved_string_for(Document what) {
	switch (what) {
	case Document::Pattern:
		return id_of(l10n::String::STRING_FOR_PATTERN_SAVED);
	case Document::MidiDevice:
		return id_of(l10n::String::STRING_FOR_MIDI_DEVICE_SAVED);
	default:
		return id_of(l10n::String::STRING_FOR_PRESET_SAVED);
	}
}

/// @brief A save's end: "Saving" comes down and its error, if any, shows. The song's error follows the clear; a
///        document's comes first, where the write found it.
void present_save_ended(const DocumentOutcome& ended) {
	const bool failed = ended.error_code != 0;
	if (ended.what == Document::Song) {
		base::notify::notice_kind(Notice::Kind::ClearWorking);
		if (failed) {
			base::notify::notice_error_code(ended.error_code);
		}
		return;
	}
	if (failed) {
		base::notify::notice_error_code(ended.error_code);
	}
	base::notify::notice_kind(Notice::Kind::ClearWorking);
}

/// @brief A load's end: its error, if any, then "Loading" comes down.
void present_load_ended(const DocumentOutcome& ended) {
	if (ended.error_code != 0) {
		base::notify::notice_error_code(ended.error_code);
	}
	base::notify::notice_kind(Notice::Kind::ClearWorking);
}

/// @brief The armed swap's countdown, over "Loading": the launch itself at 0, else the loops still to play.
void present_song_will_begin(int32_t loops) {
	base::notify::notice_kind(Notice::Kind::ClearWorking);
	if (loops == 0) {
		(void)base::notify::notice_popup("Song will begin...", shell::kPopupTypeLoading, true);
		return;
	}
	(void)base::notify::notice_popup("Loops remaining: " + deluge::base::text::int_text(loops),
	                                 shell::kPopupTypeLoading, true);
}

} // namespace

void LoadSavePresenter::on_outcome(const base::notify::Outcome& outcome) {
	using base::notify::OutcomeKind;
	switch (outcome.kind) {
	case OutcomeKind::LoadBegan:
		base::notify::notice_text("Loading", Notice::Kind::Working);
		return;
	case OutcomeKind::LoadEnded:
	case OutcomeKind::ImportEnded:
		if (const auto* ended = base::notify::payload_of<DocumentOutcome>(outcome)) {
			present_load_ended(*ended);
		}
		return;
	case OutcomeKind::ImportBegan:
		base::notify::notice_text("Working", Notice::Kind::Working);
		return;
	case OutcomeKind::SongHeld:
		base::notify::notice_kind(Notice::Kind::ClearWorking);
		(void)base::notify::notice_popup("Loading complete", shell::kPopupTypeLoading, true);
		return;
	case OutcomeKind::SongWillBegin:
		if (const auto* loops = base::notify::payload_of<base::notify::LoopsOutcome>(outcome)) {
			present_song_will_begin(loops->loops_remaining);
		}
		return;
	case OutcomeKind::SaveBegan:
		base::notify::notice_text("Saving", Notice::Kind::Working);
		return;
	case OutcomeKind::SaveEnded:
		if (const auto* ended = base::notify::payload_of<DocumentOutcome>(outcome)) {
			present_save_ended(*ended);
		}
		return;
	case OutcomeKind::SaveNameTaken:
		(void)base::notify::notice_popup(id_of(l10n::String::STRING_FOR_SAME_NAME), shell::kPopupTypeNone, false);
		return;
	case OutcomeKind::Saved:
		if (const auto* saved = base::notify::payload_of<DocumentOutcome>(outcome)) {
			base::notify::notice_string(saved_string_for(saved->what), Notice::Kind::Console);
		}
		return;
	case OutcomeKind::FileDeleteEnded:
		// `main`'s popups for a delete menu's end, whichever screen is up by the time the card answers.
		if (const auto* removed = base::notify::payload_of<base::notify::FlagOutcome>(outcome)) {
			base::notify::notice_string(id_of(removed->on ? l10n::String::STRING_FOR_FILE_DELETED
			                                              : l10n::String::STRING_FOR_ERROR_DELETING_FILE),
			                            Notice::Kind::Text);
		}
		return;
	case OutcomeKind::Failed: {
		const auto* failed = base::notify::payload_of<base::notify::FailureOutcome>(outcome);
		if (failed == nullptr) {
			return;
		}
		const auto& failure = *failed;
		if (failure.where == base::notify::Where::PresetSave || failure.where == base::notify::Where::DocumentSave
		    || failure.where == base::notify::Where::OutputSwap || failure.where == base::notify::Where::SessionEdit
		    || failure.where == base::notify::Where::Preview || failure.where == base::notify::Where::Randomize
		    || failure.where == base::notify::Where::SliceAudition) {
			base::notify::notice_error_code(failure.error_code);
		}
		else if (failure.where == base::notify::Where::Cartridge) {
			(void)base::notify::notice_popup(
			    id_of(dx_error_text(static_cast<base::notify::DxCartridgeError>(failure.detail))),
			    shell::kPopupTypeNone, false);
		}
		else if (failure.where == base::notify::Where::Multisample) {
			// A folder import's finish: its error, or with none the instrument it could not make.
			if (failure.error_code != 0) {
				base::notify::notice_error_code(failure.error_code);
			}
			else {
				(void)base::notify::notice_popup(id_of(l10n::String::STRING_FOR_ERROR_CREATING_MULTISAMPLED_INSTRUMENT),
				                                 shell::kPopupTypeNone, false);
			}
		}
		return;
	}
	default:
		return;
	}
}

} // namespace deluge::ui::scenes::services
