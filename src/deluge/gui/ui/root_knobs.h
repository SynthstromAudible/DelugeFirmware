/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

/// @file
/// @brief The root views' gold knobs and mod buttons, over the knobs the menu shell shares.
///
/// The decisions are `ModKnobs`' (the shell's service, `sharedModKnobs()`); what they show goes to the shell's notices,
/// `indicator_leds` and `View`. This header names no port type, so `UI`'s base hooks and the views include it.

#include "board_layout.hpp"
#include "project/param_address.h"

import std.compat;

import deluge.ui.gfx.color;

namespace deluge::ui::scenes::services {
class KnobPresentation;
} // namespace deluge::ui::scenes::services

/// @brief The root views' gold knobs and mod buttons: `UI`'s base hooks forward here.
namespace deluge::gui::ui::root_knobs {

/// @brief What the knobs show through over a root view: the shell's notices, `indicator_leds` and `View`.
[[nodiscard]] deluge::ui::scenes::services::KnobPresentation& presentation();

/// @brief A gold-knob turn over a root view (accelerated by `interpretEncoders`).
/// @param knob   0 for the lower knob, 1 for the upper.
/// @param offset The accelerated detents.
void turn(int32_t knob, int32_t offset);
/// @brief A gold-knob push over a root view.
/// @param knob 0 for the lower knob, 1 for the upper.
/// @param on   Press or release.
void push(uint8_t knob, bool on);
/// @brief A mod button over a root view.
/// @param button 0..7.
/// @param on     Press or release.
void mod_button(uint8_t button, bool on);
/// @brief Both knob indicators from the knobs' focus (main's `View::setKnobIndicatorLevels`); in the automation editor,
///        its screen redrawn instead, and nothing with no root view.
void refresh_indicators();
/// @brief The address knob @p knob turns, if any: a param its owner holds, or a cable (clip view's automation copy
///        and paste).
/// @param knob 0 for the lower knob, 1 for the upper.
/// @return The address; none with no focus, for a knob on a setting or on nothing, or for a MIDI lane not made yet.
[[nodiscard]] std::optional<deluge::project::ParamAddress> knob_address(int32_t knob);

/// @return Whether either knob's indicator is inside its centre flash (`ModKnobs::indicator_blinking`).
[[nodiscard]] bool indicator_blinking();

/// @brief The VU meter's change cache: the levels the sidebar last showed, so a meter that has not moved is not drawn
///        or sent again.
struct VuCache {
	int32_t max_y_left = 255;   ///< the left meter's top row last drawn
	int32_t max_y_right = 255;  ///< the right meter's
	bool rendered = false;      ///< the meter is in the sidebar's image
	bool image_changed = false; ///< the meter was drawn since it was last sent
};

/// @return The cache.
[[nodiscard]] VuCache& vu_cache();

/// @brief A root's focus came back: its first render draws the meter afresh.
void reset_vu_cache();

/// @brief Whether the sidebar shows the VU meter: it is on and the knobs are on level/pan, or on a clip while it is
///        already drawn.
[[nodiscard]] bool vu_meter_shows();

/// @brief Whether the meter is in the sidebar's image.
[[nodiscard]] bool vu_rendered();

/// @brief Note whether the meter shows, before a render of the whole sidebar that draws it afresh.
/// @return Whether it shows.
bool update_vu_meter_shown();

/// @brief Draw the meter into @p image's sidebar if it shows and a level moved a row since it was last drawn.
/// @param image The pad image whose sidebar columns take the meter.
/// @return Whether the meter shows, so the sidebar's own columns are not drawn.
bool render_vu_meter(deluge::ui::gfx::Color image[][kDisplayWidth + kSideBarWidth]);

/// @brief For a song view's graphics routine: draw the meter into the pads' image and send the sidebar, only when that
///        moved a row; most of the time the level has not moved a pad.
void send_vu_meter_if_changed();

} // namespace deluge::gui::ui::root_knobs
