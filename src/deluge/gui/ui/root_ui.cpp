/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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

#include "gui/ui/root_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "model/song/song.h"
#include "ports/view.h"

bool RootUI::getAffectEntire() {
	return currentSong->persistentView.affectEntire;
}

RootUI* root_view_for(deluge::ports::view::RootKind kind) {
	namespace kinds = deluge::ui::scenes::root_kind;
	if (kind == kinds::kSession) {
		return &sessionView;
	}
	if (kind == kinds::kArranger) {
		return &arrangerView;
	}
	if (kind == kinds::kKeyboard) {
		return &keyboardScreen;
	}
	if (kind == kinds::kPerformance) {
		return &performanceView;
	}
	if (kind == kinds::kAudioClip) {
		return &audioClipView;
	}
	if (kind == kinds::kInstrumentClip) {
		return &instrumentClipRootView();
	}
	if (kind == kinds::kAutomation) {
		return &automation_root_view();
	}
	return nullptr;
}

bool change_root(deluge::ports::view::RootKind kind) {
	RootUI* const view = root_view_for(kind);
	if (view == nullptr) {
		return false;
	}
	changeRootUI(view);
	return true;
}
