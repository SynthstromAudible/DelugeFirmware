#pragma once

/// @file
/// @brief The performance scene's song params, read and written as `PerformanceView`'s `getParameterValue` and
///        `setParameterValue` do.

namespace deluge::ui::scenes::bind {
class PerformanceParams;
} // namespace deluge::ui::scenes::bind

namespace deluge::ports {

/// @brief The performance scene's song params (`deluge/ports/performance_params.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::PerformanceParams& performance_params();

} // namespace deluge::ports
