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

#include "gui/views/arranger_root.h"

#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "model/song/song.h"
#include "ui/scenes/arranger/arranger_scene.h"

namespace {

/// @brief Whether @p ui is the arranger scene's root view: an arranger that is not legacy's.
[[nodiscard]] bool sceneIs(UI* ui) {
	return ui != nullptr && ui != &arrangerView && ui->getUIType() == UIType::ARRANGER;
}

} // namespace

bool arrangerIs(UI* ui) {
	return ui == &arrangerView || sceneIs(ui);
}

bool arrangerShowsSongScreen(UI* ui) {
	if (sceneIs(ui)) {
		return !deluge::ui::scenes::arranger::arranger_scene().held_instance().has_value();
	}
	return ui == &arrangerView && currentUIMode != UI_MODE_HOLDING_ARRANGEMENT_ROW;
}

bool arrangerHoldingInstance() {
	if (sceneIs(getRootUI())) {
		return deluge::ui::scenes::arranger::arranger_scene().held_instance().has_value();
	}
	return isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW);
}

std::optional<int32_t> arrangerPressedPos() {
	const auto& persistent = currentSong->persistentView;
	if (sceneIs(getRootUI())) {
		const std::optional<uint8_t> x = deluge::ui::scenes::arranger::arranger_scene().pressed_x();
		if (!x) {
			return std::nullopt;
		}
		return persistent.xScroll[NAVIGATION_ARRANGEMENT]
		       + static_cast<int32_t>(*x) * static_cast<int32_t>(persistent.xZoom[NAVIGATION_ARRANGEMENT]);
	}
	if (currentUIMode != UI_MODE_HOLDING_ARRANGEMENT_ROW) {
		return std::nullopt;
	}
	return arrangerView.getPosFromSquare(arrangerView.xPressed, persistent.xScroll[NAVIGATION_ARRANGEMENT],
	                                     persistent.xZoom[NAVIGATION_ARRANGEMENT]);
}

void arrangerReassessFollow(int32_t pos) {
	// The follow is the arrangement's own, shared by whichever view hosts the arranger.
	arrangerView.reassessWhetherDoingAutoScroll(pos);
}

void arrangerKeepPressFromActing() {
	arrangerView.actionOnDepress = false;
	if (sceneIs(getRootUI())) {
		deluge::ui::scenes::arranger::arranger_scene().keep_press_from_acting();
	}
}

void arrangerRedrawTickSquares() {
	// The scene sends its tick squares every frame.
	arrangerView.mustRedrawTickSquares = true;
}

int32_t arrangerLastInteractedArrangementPos() {
	if (sceneIs(getRootUI())) {
		return deluge::ui::scenes::arranger::arranger_scene().last_interaction().arrangement_pos.value_or(-1);
	}
	return arrangerView.lastInteractedArrangementPos;
}
