#pragma once

/// @file
/// @brief The performance scene's song params, read and written as `PerformanceView`'s `getParameterValue` and
///        `setParameterValue` do.

#include <cstdint>

namespace deluge::ui::scenes::bind {
class PerformanceParams;
} // namespace deluge::ui::scenes::bind

namespace deluge::gui::shell_host {

/// @brief The performance scene's song params (`shell_host/performance_params.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::PerformanceParams& performance_params();

} // namespace deluge::gui::shell_host
