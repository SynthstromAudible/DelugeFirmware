#pragma once

#include "base/notify/outcome.h"
import deluge.ui.shell.service;

namespace deluge::ui::scenes::services {

/// @brief Presents loads, saves, imports, claims and one-off failures: the working animation, their popups and the
///        song-will-begin readout. The wording and popup types are the presenter's; the engines say only what happened.
class LoadSavePresenter final : public shell::Service {
public:
	void on_outcome(const base::notify::Outcome& outcome) override;
};

} // namespace deluge::ui::scenes::services
