#include "gui/ui/shell_host/engine_host.h"

namespace deluge::gui::shell_host {

void handleOutcome(const base::notify::Outcome& outcome) {
	using base::notify::OutcomeKind;
	switch (outcome.kind) {
	default:
		return;
	}
}

void installEngineHost() {
	base::notify::set_outcome_host(&handleOutcome);
}

} // namespace deluge::gui::shell_host
