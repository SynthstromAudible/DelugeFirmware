#pragma once

/// @file
/// @brief How a live engine drawing paces its repaints: about 30 frames a second while its sound sounds, and a frame
/// only when the engine view's record has moved.

#include "ui/scenes/bind/ports/engine_view.h"

import std.compat;
import deluge.ui.widgets.core.repaint_gate;

namespace deluge::ui::scenes::services {

/// @brief The interval between frames of a live engine drawing, in milliseconds: about 30 a second.
inline constexpr uint32_t kEngineDrawingFrameMs = 33;

/// @brief Paces a live engine drawing: while @p live sounds, asks @p gate for a frame @ref kEngineDrawingFrameMs from
/// @p now_ms; silent, asks nothing.
/// @param last_sequence The record count the drawing last drew, kept by the caller; set to @p live's when it moved.
/// @return Whether to repaint: the record moved since @p last_sequence.
[[nodiscard]] bool pace_engine_drawing(widgets::core::RepaintGate& gate, bind::EngineLive live, uint32_t& last_sequence,
                                       uint32_t now_ms);

} // namespace deluge::ui::scenes::services
