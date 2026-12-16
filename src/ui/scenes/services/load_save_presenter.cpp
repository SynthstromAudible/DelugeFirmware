#include "ui/scenes/services/load_save_presenter.h"

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "ui/shell/notices.h"

#include <cstdint>
#include <variant>

namespace deluge::ui::scenes::services {

namespace {

using base::notify::Document;
using base::notify::DocumentOutcome;
using base::notify::Notice;

[[nodiscard]] constexpr uint16_t id_of(l10n::String s) {
	return static_cast<uint16_t>(s);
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

} // namespace

void LoadSavePresenter::on_outcome(const base::notify::Outcome& outcome) {
	using base::notify::OutcomeKind;
	switch (outcome.kind) {
	case OutcomeKind::SaveBegan:
		base::notify::notice_text("Saving", Notice::Kind::Working);
		return;
	case OutcomeKind::SaveEnded:
		present_save_ended(std::get<DocumentOutcome>(outcome.payload));
		return;
	case OutcomeKind::SaveNameTaken:
		(void)base::notify::notice_popup(id_of(l10n::String::STRING_FOR_SAME_NAME), shell::kPopupTypeNone, false);
		return;
	case OutcomeKind::Saved:
		base::notify::notice_string(saved_string_for(std::get<DocumentOutcome>(outcome.payload).what),
		                            Notice::Kind::Console);
		return;
	case OutcomeKind::Failed: {
		const auto& failure = std::get<base::notify::FailureOutcome>(outcome.payload);
		if (failure.where == base::notify::Where::PresetSave || failure.where == base::notify::Where::DocumentSave) {
			base::notify::notice_error_code(failure.error_code);
		}
		return;
	}
	default:
		return;
	}
}

} // namespace deluge::ui::scenes::services
