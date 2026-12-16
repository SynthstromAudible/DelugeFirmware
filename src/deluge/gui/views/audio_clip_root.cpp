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

/// @file
/// @brief The audio clip view's one instance, and the half of its focus the scene cannot take.

#include "gui/views/audio_clip_root.h"
#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_root_view.h"
#include "gui/views/instrument_clip_root.h"
#include "ui/scenes/audio_clip/audio_clip_scene.h"

#include "base/notify/notice_queue.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "hid/led/indicator_leds.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include <cstdint>

namespace {

/// @brief `main`'s `AudioClipView::opened` and `focusRegained` statements on the shared legacy state: the clip is off
///        the automation view, the shared `View` takes its focus and puts the knobs on the clip, and the TRIPLETS LED
///        is off, which `main`'s `View::focusRegained` sets only for a timeline view (an audio clip is never in
///        triplets view).
void audioClipFocusRegained() {
	::Clip* clip = getCurrentClip();
	if (clip != nullptr) {
		clip->onAutomationClipView = false;
	}
	indicator_leds::setLedState(IndicatorLED::TRIPLETS, false);
	deluge::gui::shell_host::focus_knobs_on(clip);
}

} // namespace

void AudioClipRootHooks::focus_regained() {
	audioClipFocusRegained();
}

// The root view's constraint is vacuous where the scene is only declared; the scene is complete here.
static_assert(deluge::gui::ui::RootSceneMembers<deluge::ui::scenes::audio_clip::AudioClipScene>);

PLACE_SDRAM_BSS deluge::gui::ui::ShellRootView<deluge::ui::scenes::audio_clip::AudioClipScene,
                                               deluge::gui::ui::NoLegacyMembers, AudioClipRootHooks>
    audioClipView{&deluge::ui::scenes::audio_clip::audio_clip_scene,
                  deluge::ui::scenes::audio_clip::kAudioClipSceneKind,
                  deluge::gui::ui::RootViewTraits{.type = UIType::AUDIO_CLIP,
                                                  .knobs = UIModControllableContext::CLIP,
                                                  .clip_minder = true,
                                                  .triplets = false}};

void undoClipScroll(int32_t scroll) {
	if (getCurrentUI() == &audioClipView) {
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = scroll;
		audioClipView.navigationRestored();
	}
	else if (automation_is(getCurrentUI())) {
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = scroll;
		automation_navigation_restored();
	}
	else if (instrumentClipIs(getCurrentUI())) {
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = scroll;
		instrumentClipNavigationRestored();
	}
	deluge::base::notify::raise(deluge::base::notify::Dirty::ClipNavigation);
}

void undoClipZoom(int32_t zoomMagnitude, int32_t scroll, uint32_t zoomBefore) {
	if (getCurrentUI() == &audioClipView) {
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = scroll;
		audioClipView.navigationRestored();
	}
	else if (automation_is(getCurrentUI())) {
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = scroll;
		automation_navigation_restored();
	}
	else if (instrumentClipIs(getCurrentUI())) {
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = scroll;
		instrumentClipNavigationRestored();
	}
	deluge::base::notify::raise(deluge::base::notify::Dirty::ClipNavigation);
}
