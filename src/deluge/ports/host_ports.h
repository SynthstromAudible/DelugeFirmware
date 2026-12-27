#pragma once

/// @file
/// @brief The app's ports: every port's host implementation, gathered for the scenes' contexts and services.

#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/services/record_arming.h"

namespace deluge::ports {

/// @brief The app's ports, which every scene's context takes; valid for the program's life.
[[nodiscard]] const deluge::ui::scenes::bind::Ports& host_ports();

/// @brief The shell's one record-arming view (`Ports::record_arming`), shared by the arranger and the automation
///        view's arranger context.
[[nodiscard]] deluge::ui::scenes::services::RecordArming& shared_record_arming();

} // namespace deluge::ports
