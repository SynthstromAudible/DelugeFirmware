#pragma once

#include "base/notify/outcome.h"
import deluge.ui.shell.service;

namespace deluge::ui::scenes::services {

/// @brief Presents instrument, output and session-edit outcomes: refusals, the channel readout, the CV switch,
///        randomized rows. The wording and popup types are the presenter's; the engines say only what happened.
class EditPresenter final : public shell::Service {
public:
	void on_outcome(const base::notify::Outcome& outcome) override;
};

} // namespace deluge::ui::scenes::services
