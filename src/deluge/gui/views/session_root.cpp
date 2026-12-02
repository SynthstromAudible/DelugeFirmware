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
/// @brief The hosted session view's instance, and the halves of its focus and graphics routine the scene cannot take.

#include "gui/views/session_root.h"
#include "ui/scenes/session/session_scene.h"

#include "base/notify/dirty_set.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_runtime.h"
#include "gui/views/view.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"

namespace {

/// @brief `SessionView::opened` and `focusRegained`'s statements on the shared legacy state: the greyout skips its
///        fade over arrangement playback, the knobs go back to the song unless a clip is held, the LEDs the view does
///        not own go out (`CROSS_SCREEN_EDIT`, `SCALE_MODE`, `BACK`) and the shared `View`'s are set, and the song is
///        no longer inside an arrangement instance.
void sessionFocusRegained() {
	if (playbackHandler.playbackState != 0 && currentPlaybackMode == &arrangement) {
		PadLEDs::skipGreyoutFade();
	}
	for (const IndicatorLED led : {IndicatorLED::CROSS_SCREEN_EDIT, IndicatorLED::SCALE_MODE, IndicatorLED::BACK}) {
		indicator_leds::setLedState(led, false);
	}
	view.focusRegained();
	if (!deluge::ui::scenes::session::session_scene().held_clip()) {
		view.setActiveModControllableTimelineCounter(currentSong);
	}
	view.setLedStates();
	if (currentSong != nullptr) {
		currentSong->persistentView.lastClipInstanceEnteredStartPos = -1;
	}
}

/// @brief The tempo the resting screen last showed (`SessionView::lastDisplayedTempo`): a change redraws it.
float shownTempo = 0;

} // namespace

void sessionRootGraphicsRoutine() {
	deluge::gui::shell_host::updateCompressorLeds();
	view.potentiallyRenderAndSendVUMeter();
	// `displayPotentialTempoChange`: the screen redrawn when the tempo it shows has moved.
	if (const float tempo = playbackHandler.calculateBPM(playbackHandler.getTimePerInternalTickFloat());
	    tempo != shownTempo) {
		shownTempo = tempo;
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
}

deluge::gui::ui::ShellRootView<deluge::ui::scenes::session::SessionScene>& sessionRootForTest() {
	static deluge::gui::ui::ShellRootView<deluge::ui::scenes::session::SessionScene> view{
	    &deluge::ui::scenes::session::session_scene, deluge::ui::scenes::session::kSessionSceneKind,
	    deluge::gui::ui::RootViewTraits{.type = UIType::SESSION,
	                                    .knobs = UIModControllableContext::SONG,
	                                    .clip_minder = false,
	                                    .triplets = true,
	                                    .graphics_routine = &sessionRootGraphicsRoutine},
	    &sessionFocusRegained};
	return view;
}
