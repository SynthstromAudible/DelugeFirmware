#include "ui/scenes/services/edit_presenter.h"

#include "base/notify/notice_queue.h"
#include "ui/shell/notices.h"

#include <variant>

namespace deluge::ui::scenes::services {

void EditPresenter::on_outcome(const base::notify::Outcome& outcome) {
	if (outcome.kind != base::notify::OutcomeKind::InstrumentReplaced) {
		return;
	}
	// A view that will not show the new instrument at once gets a word of confirmation.
	const auto& replaced = std::get<base::notify::InstrumentOutcome>(outcome.payload);
	if (replaced.how == base::notify::Replacement::SwitchedToCv && !replaced.clip_screen) {
		(void)base::notify::notice_popup("Instrument switched to CV channel", shell::kPopupTypeNone, false);
	}
}

} // namespace deluge::ui::scenes::services
