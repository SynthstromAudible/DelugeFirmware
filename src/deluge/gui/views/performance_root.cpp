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
/// @brief The performance view's one instance, and the half of its focus the scene cannot take.

#include "gui/views/performance_root.h"
#include "ui/scenes/performance/performance_scene.h"

#include "base/notify/dirty_set.h"
#include "board_config.h" // PLACE_SDRAM_BSS
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/view.h"
#include "hid/led/indicator_leds.h"
#include "model/song/song.h"

namespace {

/// @brief `PerformanceView::focusRegained`'s statements on the shared legacy state: the song's params affect the
///        whole song, the shared `View` takes its focus with the knobs on the song, and the LEDs the view does not own
///        (`setCentralLEDStates`' first six, `View::setLedStates`, `View::setModLedStates`). The layout's first read
///        and its undo-log clear are the scene's.
void performanceFocusRegained() {
	if (currentSong != nullptr) {
		currentSong->persistentView.affectEntire = true;
	}
	view.focusRegained();
	view.setActiveModControllableTimelineCounter(currentSong);
	for (const IndicatorLED led : {IndicatorLED::SYNTH, IndicatorLED::KIT, IndicatorLED::MIDI, IndicatorLED::CV,
	                               IndicatorLED::SCALE_MODE, IndicatorLED::CROSS_SCREEN_EDIT}) {
		indicator_leds::setLedState(led, false);
	}
	view.setLedStates();
	view.setModLedStates();
}

/// @brief `PerformanceView::getUIContextType`: the arranger when the view was entered from it, else the session.
UIType performanceContext() {
	return currentSong != nullptr && currentSong->persistentView.lastClipInstanceEnteredStartPos != -1
	           ? UIType::ARRANGER
	           : UIType::SESSION;
}

/// @brief `PerformanceView::modEncoderAction`'s tail, on the scene; its display drawn now.
void performanceKnobTurned() {
	auto& scene = deluge::ui::scenes::performance::performance_scene();
	if (scene.mod_knob_turned()) {
		scene.expect_own_render(); // the redraw is the FX display's own, as `renderFXDisplay` drew it
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
}

/// @brief `PerformanceView::modEncoderButtonAction`: the stutter knob is mod 6's upper knob.
bool performanceKnobPushed(uint8_t whichModEncoder, bool on) {
	auto& scene = deluge::ui::scenes::performance::performance_scene();
	const bool stutter_knob = view.knobMode() == 6 && whichModEncoder == 1;
	const bool taken = scene.mod_knob_pushed(on, stutter_knob);
	if (on && stutter_knob) {
		// The stutter let go: the view's pads and display again.
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
	return taken;
}

} // namespace

PLACE_SDRAM_BSS deluge::gui::ui::ShellRootView<deluge::ui::scenes::performance::PerformanceScene> performanceView{
    &deluge::ui::scenes::performance::performance_scene, deluge::ui::scenes::performance::kPerformanceSceneKind,
    deluge::gui::ui::RootViewTraits{.type = UIType::PERFORMANCE,
                                    .knobs = UIModControllableContext::SONG,
                                    .clip_minder = false,
                                    .triplets = true,
                                    .context_type = &performanceContext,
                                    .mod_encoder_turned = &performanceKnobTurned,
                                    .mod_encoder_pushed = &performanceKnobPushed,
                                    .graphics_routine = &deluge::gui::shell_host::performanceRootGraphicsRoutine,
                                    .legacy_timer = &deluge::gui::shell_host::performanceRootTimer,
                                    .legacy_timer_ms = &deluge::gui::shell_host::performanceRootTimerMs},
    &performanceFocusRegained};

bool performanceViewShowsParam(deluge::plugin::ParamId param, int32_t knob_pos) {
	if (getRootUI() != &performanceView) {
		return false;
	}
	auto& scene = deluge::ui::scenes::performance::performance_scene();
	const bool had = scene.state().fx_display.has_value();
	const bool shown = scene.showing_param(param, knob_pos);
	if (shown || had != scene.state().fx_display.has_value()) {
		// The redraw is the FX display's own when it shows the write: the notice drain's whole-screen render it causes
		// must not take it down.
		if (shown) {
			scene.expect_own_render();
		}
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
	return shown;
}

void performanceViewOpenedByKeyboard() {
	deluge::ui::scenes::performance::performance_scene().keyboard_peek_from(deluge::gui::ui::shellRuntime().nowMs());
}
