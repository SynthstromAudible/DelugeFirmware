#pragma once

/// @file
/// @brief The performance view's layout file, read and written as `PerformanceView` did: the byte channel when it
///        runs, the boot-time inline path otherwise; the file's tags, its row values offset by 64, its hold status.

#include "ui/scenes/bind/ports/performance_layouts.h"
#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace deluge::gui::shell_host {

/// @brief The performance view's layout file (`shell_host/performance_layouts.cpp`).
[[nodiscard]] deluge::ui::scenes::bind::PerformanceLayouts& performance_layouts();

/// @brief Forget the layout file's read, as a boot has not made it: the next request reads the card again (the
///        settings channel's scenario reads it a second time through its real entry point).
void forgetPerformanceLayoutRead();

/// @brief The layout file's bytes read into columns; none when they are not a layout file.
[[nodiscard]] std::optional<deluge::ui::scenes::bind::PerformanceLayout>
performance_layout_from_xml(std::span<uint8_t> bytes);

/// @brief The layout file's bytes for @p layout, its document head included.
[[nodiscard]] std::string performance_layout_to_xml(const deluge::ui::scenes::bind::PerformanceLayout& layout);

} // namespace deluge::gui::shell_host
