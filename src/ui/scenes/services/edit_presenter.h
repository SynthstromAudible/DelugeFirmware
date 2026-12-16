#pragma once

#include "base/notify/outcome.h"
#include "ui/shell/service.h"

namespace deluge::ui::scenes::services {

/// @brief Presents instrument, output and session-edit outcomes: refusals, the channel readout, the CV switch,
///        randomized rows. Today's wording and popup types; the engines say only what happened.
class EditPresenter final : public shell::Service {
public:
	void on_outcome(const base::notify::Outcome& outcome) override;
};

} // namespace deluge::ui::scenes::services
