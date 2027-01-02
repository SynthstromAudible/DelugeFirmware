#pragma once

/// @file
/// @brief The root views' scene kinds, apart from their scenes: what a caller compares the stack's root against
///        without taking in the scene itself.

import std.compat;
import deluge.ui.shell.scene;

namespace deluge::ui::scenes::root_kind {

namespace detail {
/// @brief Application kind @p n, counted from `SceneKind::FirstApp` (`registry.h` holds the table).
consteval shell::SceneKind app(uint8_t n) {
	return static_cast<shell::SceneKind>(std::to_underlying(shell::SceneKind::FirstApp) + n);
}
} // namespace detail

inline constexpr shell::SceneKind kAudioClip = detail::app(9);
inline constexpr shell::SceneKind kPerformance = detail::app(14);
inline constexpr shell::SceneKind kKeyboard = detail::app(15);
inline constexpr shell::SceneKind kSession = detail::app(16);
inline constexpr shell::SceneKind kArranger = detail::app(17);
inline constexpr shell::SceneKind kInstrumentClip = detail::app(18);
inline constexpr shell::SceneKind kAutomation = detail::app(19);

/// @brief Every root view's kind.
inline constexpr std::array<shell::SceneKind, 7> kAll{kAudioClip, kPerformance,    kKeyboard,  kSession,
                                                      kArranger,  kInstrumentClip, kAutomation};

} // namespace deluge::ui::scenes::root_kind
