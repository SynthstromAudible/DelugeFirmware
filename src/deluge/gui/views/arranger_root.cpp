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
#include "gui/views/arranger_scene_view.h"

#include "base/divide.h"
#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/context_menu/audio_input_selector.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_guest_follow.h"
#include "gui/ui/shell_host/clip_frames.h"
#include "gui/ui/shell_host/instance_lookup.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation_view.h"
#include "gui/views/performance_root.h"
#include "gui/views/view.h"
#include "gui/waveform/waveform_renderer.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/instrument/instrument.h"
#include "model/output.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/services/follow.h"
#include "util/pattern_load_open.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace {

using deluge::ui::scenes::arranger::arranger_scene;

/// The root view that hosts the arranger: legacy's view unless the arranger scene's root view is set.
RootUI* host_view = nullptr;

/// @return Whether the arranger scene's root view hosts the arranger.
[[nodiscard]] bool scene_hosts() {
	return host_view != nullptr && host_view != &arrangerView;
}

/// @return The arrangement column @p pos falls in, at the arrangement's scroll and zoom: rounded down, before the
///         scroll too.
[[nodiscard]] int32_t arrangement_column(int32_t pos) {
	const auto& persistent = currentSong->persistentView;
	return static_cast<int32_t>(deluge::base::floor_div(int64_t{pos} - persistent.xScroll[NAVIGATION_ARRANGEMENT],
	                                                    persistent.xZoom[NAVIGATION_ARRANGEMENT]));
}

/// @return Whether the performance view is the root over the arranger, whose sidebar the scene takes.
[[nodiscard]] bool performance_over_arranger() {
	return getRootUI() == &performanceView && currentSong != nullptr
	       && currentSong->persistentView.lastClipInstanceEnteredStartPos != -1;
}

/// @return Whether the scene holds the arranger's pads: its root view hosts the arranger, or it takes the sidebar
///         under the performance view.
[[nodiscard]] bool scene_takes_pads() {
	return scene_hosts() || performance_over_arranger();
}

/// @return Whether the scene holds an instance: not one kept only for its screen on the way into its clip.
[[nodiscard]] bool scene_holds_instance() {
	const auto& scene = arranger_scene();
	return scene.held_instance().has_value() && !scene.entering_clip();
}

/// @return The output on row @p y of the scene's rows, or null for an empty row.
[[nodiscard]] Output* scene_row_output(uint8_t y) {
	const std::optional<deluge::project::TrackId> track =
	    y < deluge::ui::scenes::arranger::kRows ? arranger_scene().rows()[y] : std::nullopt;
	return track ? deluge::gui::shell_host::output_for(*track) : nullptr;
}

/// @brief The tempo the song's screen last showed (`SessionView::lastDisplayedTempo`, which the arranger's screen
///        shares in `main`): a change past half a beat a minute redraws it.
float shown_tempo = 0;

/// @brief The scene's root view's half of its focus coming back, on the shared legacy `View` and the LEDs: the
///        automation view's arranger context over, the knobs on the song unless an instance is held (a track's
///        audition leaves them on the song too), the LEDs a clip's view lit put out, the song played from the
///        arrangement, and an implode's fade ending on the scene's pads.
void focus_regained() {
	automationView.onArrangerView = false;
	view.focusRegained();
	if (!arranger_scene().held_instance()) {
		view.setActiveModControllableTimelineCounter(currentSong);
	}
	indicator_leds::setLedState(IndicatorLED::BACK, false);
	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);
	indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);
	currentSong->persistentView.lastClipInstanceEnteredStartPos = 0;
	arrangerPadsIntoFadeStore();
}

/// @brief The scene's tick squares sent beside the frame, after the follow's step when @p follow: only while the pad
///        driver flashes the cursor, as legacy follows only then.
void send_tick_squares(bool follow) {
	if (PadLEDs::flashCursor == FLASH_CURSOR_OFF) {
		return;
	}
	const auto ticks = follow ? arranger_scene().frame_ticks() : arranger_scene().present_ticks();
	std::array<uint8_t, kDisplayHeight> squares{};
	std::array<uint8_t, kDisplayHeight> colours{};
	for (size_t y = 0; y < squares.size(); ++y) {
		squares[y] = ticks[y].col;
		colours[y] = std::to_underlying(ticks[y].colour);
	}
	PadLEDs::setTickSquares(squares.data(), colours.data());
}

/// @brief The scene's root view's graphics routine: the compressor's LEDs, the VU meter, the tick squares, and the
///        screen drawn again for the tempo it shows. The tempo rule is `main`'s session screen's
///        (`SessionView::displayPotentialTempoChange`): only while the view is the current UI, not under an instance
///        held alone (X held over it does not count) nor a permanent popup, and once the tempo has moved by more than
///        half a beat a minute from the one shown. A whole-screen render of the song's screen shows the tempo as it
///        stands, which the comparison starts from again. The follow steps only when @p follow.
void graphics_routine_following(bool follow) {
	auto& scene = arranger_scene();
	if (scene.take_song_screen_rendered()) {
		// The scene's screen, which that render does not draw, shows the tempo so too.
		const float tempo = playbackHandler.calculateBPM(playbackHandler.getTimePerInternalTickFloat());
		if (tempo != shown_tempo) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
			deluge::gui::ui::ShellRuntime::armTickSoon();
		}
		shown_tempo = tempo;
	}
	deluge::gui::shell_host::updateCompressorLeds();
	view.potentiallyRenderAndSendVUMeter();
	send_tick_squares(follow);
	if (!arrangerIsScene(getCurrentUI()) || scene.holding_instance_alone()
	    || deluge::hid::display::OLED::isPermanentPopupPresent()) {
		return;
	}
	if (const float tempo = playbackHandler.calculateBPMForDisplay(); std::abs(tempo - shown_tempo) > 0.5f) {
		shown_tempo = tempo;
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
}

/// @brief The scene's root view's graphics routine, the follow stepping by the scene's own mode.
void graphics_routine() {
	graphics_routine_following(true);
}

/// @brief The legacy UI modes under which legacy's arranger follows the play cursor under another root
///        (`autoScrollUIModes`), none held included; 0 ends the list.
constexpr std::array<uint32_t, 5> kFollowUIModes{UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON,
                                                 UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION, UI_MODE_HORIZONTAL_ZOOM,
                                                 UI_MODE_STEM_EXPORT, 0};

/// @return Whether legacy's arranger takes a status pad's press in the UI mode now (`handleStatusPadAction`'s modes).
[[nodiscard]] bool status_press_taken() {
	switch (currentUIMode) {
	case UI_MODE_NONE:
	case UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON:
	case UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION:
	case UI_MODE_HOLDING_ARRANGEMENT_ROW:
	case UI_MODE_VIEWING_RECORD_ARMING:
		return true;
	default:
		return false;
	}
}

/// @return Whether legacy's arranger takes an audition pad's press in the UI mode now (`auditionPadAction`'s modes).
[[nodiscard]] bool audition_press_taken() {
	return currentUIMode == UI_MODE_NONE || currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION;
}

/// @brief An audition pad of row @p y under MIDI learn, as legacy's arranger learns it: an instrument's input learns
///        from the pad, an audio track's press opens its input's choice instead.
void learn_audition_pad(int32_t y, int32_t velocity) {
	Output* const output = scene_row_output(static_cast<uint8_t>(y));
	if (output == nullptr) {
		return;
	}
	if (output->type != OutputType::AUDIO) {
		view.instrumentMidiLearnPadPressed(velocity != 0, static_cast<Instrument*>(output));
		return;
	}
	if (velocity != 0) {
		view.endMIDILearn();
		deluge::gui::context_menu::audioInputSelector.audioOutput = static_cast<AudioOutput*>(output);
		deluge::gui::context_menu::audioInputSelector.setupAndCheckAvailability();
		openUI(&deluge::gui::context_menu::audioInputSelector);
	}
}

/// @brief A sidebar pad of the arranger's taken by the scene while another root draws the sidebar: the buttons held
///        as the hardware holds them, X as that root's X hold (`UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON`), and
///        @p ui's sidebar drawn again. A track's audition shows its names on the screen while it lasts, as legacy's
///        arranger draws them over the automation view's, which draws its own again when it ends.
ActionResult unhosted_sidebar_pad(uint8_t x, int32_t y, int32_t velocity, UI* ui) {
	if (y < 0 || y >= kDisplayHeight) {
		return ActionResult::DEALT_WITH;
	}
	if (scene_hosts() && getRootUI() == &arrangerRootView()) {
		return arrangerRootView().padAction(x, y, velocity);
	}
	const bool audition = x == kDisplayWidth + 1;
	if (audition && currentUIMode == UI_MODE_MIDI_LEARN) {
		learn_audition_pad(y, velocity);
		return ActionResult::DEALT_WITH;
	}
	// A press legacy's arranger would not take in the mode the root is in (an automation pad held, say) does nothing.
	if (velocity != 0 && !(audition ? audition_press_taken() : status_press_taken())) {
		return ActionResult::DEALT_WITH;
	}
	auto& scene = arranger_scene();
	const auto held_now = [&scene] {
		return scene.held_track() ? std::optional{scene.held_track()->track} : std::nullopt;
	};
	const std::optional<deluge::project::TrackId> held_before = held_now();
	scene.performance_x_button(isUIModeActive(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON));
	(void)deluge::gui::ui::shellRuntime().with_legacy_context(
	    [&](const auto& ctx) { return scene.performance_sidebar_pad(x, static_cast<uint8_t>(y), velocity != 0, ctx); });
	scene.performance_x_button(false);
	// The audition's mode is the UI's, as legacy's arranger sets it under that root: the screen and MIDI follow read
	// it.
	if (const std::optional<deluge::project::TrackId> held = held_now(); held && held != held_before) {
		currentUIMode = UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION;
		if (Output* const output = scene_row_output(scene.held_track()->y)) {
			view.displayOutputName(output);
		}
	}
	else if (held_before && !held) {
		currentUIMode = UI_MODE_NONE;
		if (getRootUI() == &automationView) {
			if (automationView.inAutomationEditor()) {
				automationView.displayAutomation(true, true);
			}
			else {
				automationView.renderDisplay();
			}
		}
	}
	uiNeedsRendering(ui, 0, 0xFFFFFFFF);
	return ActionResult::DEALT_WITH;
}

} // namespace

ActionResult ArrangerLegacyMembers::handleStatusPadAction(int32_t y, int32_t velocity, UI* ui) {
	return unhosted_sidebar_pad(kDisplayWidth, y, velocity, ui);
}

ActionResult ArrangerLegacyMembers::handleAuditionPadAction(int32_t y, int32_t velocity, UI* ui) {
	return unhosted_sidebar_pad(kDisplayWidth + 1, y, velocity, ui);
}

uint32_t ArrangerLegacyMembers::getMaxLength() {
	return arrangerMaxLength();
}

uint32_t ArrangerLegacyMembers::getMaxZoom() {
	return deluge::gui::shell_host::arrangement_rows().max_zoom();
}

bool ArrangerLegacyMembers::render_sidebar_unhosted(uint32_t which_rows, RGB image[][kDisplayWidth + kSideBarWidth],
                                                    uint8_t occupancy_mask[][kDisplayWidth + kSideBarWidth]) {
	if (image == nullptr) {
		return true;
	}
	if (view.potentiallyRenderVUMeter(image)) {
		return true;
	}
	const deluge::ui::gfx::grid::PadGrid pads = arranger_scene().sidebar_pads();
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		if ((which_rows & (1u << y)) == 0) {
			continue;
		}
		for (int32_t x = kDisplayWidth; x < kDisplayWidth + kSideBarWidth; ++x) {
			image[y][x] = pads.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
		}
		if (occupancy_mask != nullptr) {
			PadLEDs::refreshSidebarOccupancy(image[y], occupancy_mask[y]);
		}
	}
	return true;
}

void ArrangerLegacyMembers::graphics_routine_unhosted() {
	const int32_t scroll = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];
	// The follow steps only in the modes legacy's arranger follows in: an automation pad held stops it.
	graphics_routine_following(isUIModeWithinRange(kFollowUIModes.data()));
	// The follow moved the arrangement under the root drawing it, which draws its pads again.
	if (currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] != scroll
	    && !isUIModeActive(UI_MODE_HORIZONTAL_ZOOM)) {
		uiNeedsRendering(getCurrentUI(), 0xFFFFFFFF, 0);
	}
}

deluge::gui::ui::ShellRootView<deluge::ui::scenes::arranger::ArrangerScene, ArrangerLegacyMembers>&
arrangerSceneView() {
	static deluge::gui::ui::ShellRootView<deluge::ui::scenes::arranger::ArrangerScene, ArrangerLegacyMembers> root{
	    &arranger_scene, deluge::ui::scenes::arranger::kArrangerSceneKind,
	    deluge::gui::ui::RootViewTraits{.type = UIType::ARRANGER,
	                                    .knobs = UIModControllableContext::SONG,
	                                    .clip_minder = false,
	                                    .triplets = false,
	                                    .graphics_routine = &graphics_routine},
	    &focus_regained};
	return root;
}

RootUI& arrangerRootView() {
	return host_view != nullptr ? *host_view : static_cast<RootUI&>(arrangerView);
}

void arrangerHostOn(RootUI* view) {
	host_view = view;
}

bool arrangerIsScene(UI* ui) {
	return ui != nullptr && ui != &arrangerView && ui->getUIType() == UIType::ARRANGER;
}

bool arrangerIs(UI* ui) {
	return ui == &arrangerView || arrangerIsScene(ui);
}

bool arrangerShowsSongScreen(UI* ui) {
	if (arrangerIsScene(ui)) {
		return !arranger_scene().holding_instance_alone() || arranger_scene().entering_clip();
	}
	return ui == &arrangerView && currentUIMode != UI_MODE_HOLDING_ARRANGEMENT_ROW;
}

bool arrangerHoldingInstance() {
	if (scene_hosts()) {
		return scene_holds_instance();
	}
	return isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW);
}

bool arrangerHoldingRow() {
	if (scene_takes_pads()) {
		return scene_holds_instance() || arranger_scene().held_track().has_value();
	}
	return isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION) || isUIModeActive(UI_MODE_HOLDING_ARRANGEMENT_ROW);
}

Clip* arrangerClipForSelection() {
	if (scene_takes_pads()) {
		if (arranger_scene().entering_clip()) {
			return nullptr;
		}
		const std::optional<deluge::project::ClipAddress> clip = arranger_scene().clip_for_selection();
		return clip ? currentSong->clipForId(clip->clip_id) : nullptr;
	}
	return arrangerView.getClipForSelection();
}

Output* arrangerHeldRowOutput() {
	if (scene_hosts()) {
		const auto& scene = arranger_scene();
		if (scene_holds_instance()) {
			return scene_row_output(scene.held_instance()->y_pressed);
		}
		return scene.held_track() ? scene_row_output(scene.held_track()->y) : nullptr;
	}
	return arrangerView.outputsOnScreen[arrangerView.yPressedEffective];
}

std::optional<int32_t> arrangerPressedPos() {
	if (scene_hosts()) {
		const std::optional<uint8_t> x = arranger_scene().pressed_x();
		if (!x || arranger_scene().entering_clip()) {
			return std::nullopt;
		}
		return arrangerColumnPos(*x);
	}
	const auto& persistent = currentSong->persistentView;
	if (currentUIMode != UI_MODE_HOLDING_ARRANGEMENT_ROW) {
		return std::nullopt;
	}
	return arrangerView.getPosFromSquare(arrangerView.xPressed, persistent.xScroll[NAVIGATION_ARRANGEMENT],
	                                     persistent.xZoom[NAVIGATION_ARRANGEMENT]);
}

int32_t arrangerLastInteractedArrangementPos() {
	if (scene_hosts()) {
		return arranger_scene().last_interaction().arrangement_pos.value_or(-1);
	}
	return arrangerView.lastInteractedArrangementPos;
}

int32_t arrangerColumnPos(int32_t column) {
	const auto& persistent = currentSong->persistentView;
	return persistent.xScroll[NAVIGATION_ARRANGEMENT]
	       + column * static_cast<int32_t>(persistent.xZoom[NAVIGATION_ARRANGEMENT]);
}

uint32_t arrangerMaxLength() {
	return static_cast<uint32_t>(deluge::gui::shell_host::arrangement_rows().length());
}

void arrangerReassessFollow(std::optional<int32_t> pos) {
	// The follow is the arrangement's own, shared by whichever view hosts the arranger.
	const bool on = currentSong->persistentView.arrangerAutoScrollModeActive;
	std::optional<int32_t> at;
	if (on && arrangement.hasPlaybackActive()) {
		at = pos.value_or(arrangement.getLivePos());
	}
	deluge::gui::shared_arrangement_follow().reassess(on, at, deluge::gui::shell_host::arrangement_rows().navigation());
}

void arrangerKeepPressFromActing() {
	if (scene_hosts()) {
		arranger_scene().keep_press_from_acting();
		return;
	}
	arrangerView.actionOnDepress = false;
}

void arrangerRedrawTickSquares() {
	// The scene sends its tick squares every frame.
	if (!scene_hosts()) {
		arrangerView.mustRedrawTickSquares = true;
	}
}

void arrangerPlaybackStartedWithScroll(int32_t x_scroll) {
	deluge::gui::shared_arrangement_follow().playback_started(x_scroll);
}

void arrangerExitSubModeWithoutAction() {
	if (!scene_hosts()) {
		arrangerView.exitSubModeWithoutAction();
		return;
	}
	if (isUIModeActive(UI_MODE_STUTTERING)) {
		view.endKnobsStutter();
	}
	arranger_scene().exit_sub_mode();
	if (isUIModeActive(UI_MODE_MIDI_LEARN)) {
		view.endMIDILearn();
	}
}

void arrangerRefreshRows(bool redraw) {
	if (!scene_hosts()) {
		arrangerView.repopulateOutputsOnScreen(redraw);
		return;
	}
	arranger_scene().refresh_rows();
	if (redraw) {
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
	}
}

void arrangerRowsScrolled() {
	if (!scene_hosts()) {
		arrangerView.repopulateOutputsOnScreen(false); // its caller repaints
	}
}

void arrangerScrollToTopLeft(int32_t y_scroll) {
	deluge::gui::shell_host::set_arrangement_navigation(0, currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT],
	                                                    y_scroll);
	arrangerRefreshRows(false);
}

void arrangerRefreshHeldRowModTarget() {
	if (!scene_hosts()) {
		arrangerView.refresh_held_row_mod_target();
		return;
	}
	arranger_scene().refresh_held_track_knobs();
}

void arrangerTrackTypeChanged(const Output* old, Output& now) {
	if (!arrangerIsScene(getRootUI()) && !performance_over_arranger()) {
		arrangerView.track_type_changed(old, now);
	}
}

void arrangerTrackPresetStepped(const Output* old, Output& now) {
	if (!arrangerIsScene(getRootUI()) && !performance_over_arranger()) {
		arrangerView.track_preset_stepped(old, now);
	}
}

void arrangerNewTrackLanded(Output& output, int32_t place, bool between, int32_t row, int32_t pad_row, UI* ui) {
	if (!arrangerIsScene(getRootUI()) && !performance_over_arranger()) {
		arrangerView.new_track_landed(output, place, between, row, pad_row, ui);
	}
}

void arrangerRowOutputReplaced(const Output* old, Output& now) {
	if (!arrangerIsScene(getRootUI()) && !performance_over_arranger()) {
		arrangerView.replace_row_output(old, now);
	}
}

void arrangerTrackDeleted() {
	if (!arrangerIsScene(getRootUI()) && !performance_over_arranger()) {
		arrangerView.auditionEnded();
		arrangerView.repopulateOutputsOnScreen(true);
	}
}

bool arrangerInitiateXScroll(int32_t scroll) {
	if (!scene_hosts()) {
		return arrangerView.initiateXScroll(scroll);
	}
	return arranger_scene().slide_scroll_to(scroll);
}

void arrangerInitiateXZoom(int32_t zoom_magnitude, int32_t scroll, uint32_t zoom_before) {
	if (!scene_hosts()) {
		arrangerView.initiateXZoom(zoom_magnitude, scroll, zoom_before);
		return;
	}
	// Not under the pattern browser, which draws over the pads.
	arranger_scene().slide_zoom_to(scroll, zoom_before, !deluge::gui::ui::patternLoadOpen());
}

void arrangerHoldFromSession(Output& output, deluge::project::InstanceId instance, int32_t length, int32_t later_by,
                             uint8_t x, uint8_t y) {
	if (scene_hosts()) {
		arranger_scene().take_held_instance(deluge::gui::shell_host::track_of(output), instance, x, y,
		                                    deluge::ui::scenes::bind::ArrangementPlacement{
		                                        .length = length,
		                                        .later_by = later_by,
		                                    });
		return;
	}
	arrangerView.xPressed = x;
	arrangerView.yPressedEffective = y;
	arrangerView.yPressedActual = y;
	arrangerView.actionOnDepress = false;
	arrangerView.desiredLength = length;
	arrangerView.originallyPressedClipActualLength = length;
	arrangerView.press_instance(output, instance);
	arrangerView.pressedClipInstanceXScrollWhenLastInValidPosition =
	    currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] + later_by;
	arrangerView.pressedClipInstanceOutput = &output;
	arrangerView.pressedClipInstanceIsInValidPosition = true;
	currentUIMode = UI_MODE_HOLDING_ARRANGEMENT_ROW;
	arrangerView.repopulateOutputsOnScreen(false);
	arrangerView.putDraggedClipInstanceInNewPosition(&output);
}

bool arrangerTransitionToClip(Clip* entered, uint8_t x, uint8_t y, int32_t instance_start) {
	namespace host = deluge::gui::shell_host;
	if (entered == nullptr) {
		// Its clip went before the way in could begin: the scene's hold, kept for the way in, ends.
		if (scene_hosts()) {
			arranger_scene().clip_entry_refused();
		}
		return false;
	}
	Clip& clip = *entered;
	auto& persistent = currentSong->persistentView;
	currentSong->setCurrentClip(&clip);
	persistent.lastClipInstanceEnteredStartPos = instance_start;

	// The clip's zoom: the arrangement's, halved while the whole clip still fits the screen at half of it.
	const int32_t loop_length = clip.loopLength();
	uint32_t x_zoom = persistent.xZoom[NAVIGATION_ARRANGEMENT];
	while (int64_t{x_zoom >> 1} * kDisplayWidth >= loop_length) {
		x_zoom >>= 1;
	}
	persistent.xZoom[NAVIGATION_CLIP] = x_zoom;
	// Its scroll: the start while the whole clip fits; otherwise the screen, within one loop, that the arrangement's
	// scroll falls in.
	const int64_t screen = int64_t{x_zoom} * kDisplayWidth;
	if (screen >= loop_length) {
		persistent.xScroll[NAVIGATION_CLIP] = 0;
	}
	else {
		const int32_t into_clip = persistent.xScroll[NAVIGATION_ARRANGEMENT] - instance_start;
		persistent.xScroll[NAVIGATION_CLIP] =
		    into_clip < 0
		        ? 0
		        : static_cast<int32_t>(
		              deluge::base::trunc_div(deluge::base::divide(into_clip, loop_length).remainder, screen) * screen);
	}

	currentUIMode = UI_MODE_EXPLODE_ANIMATION;
	const deluge::project::ClipAddress address{clip.id()};
	if (host::clip_destination(address) == host::ClipDestination::AUDIO_CLIP) {
		auto& audio = static_cast<AudioClip&>(clip);
		if (audio.sampleHolder.audioFile == nullptr) {
			currentUIMode = UI_MODE_NONE; // no sample: straight there
			changeRootUI(&audioClipView);
			return true;
		}
		waveformRenderer.collapseAnimationToWhichRow = y;
		PadLEDs::setupAudioClipCollapseOrExplodeAnimation(&audio);
	}
	else {
		PadLEDs::explodeAnimationYOriginBig = y << 16;
	}

	// Always a frame: the clip is the instance's, so the song has it, and it is current, which is all
	// `clip_transition_frame` asks.
	const host::ClipFrame frame = *host::clip_transition_frame(address, host::FrameUse::EXPLODE);
	const uint32_t arrangement_zoom = persistent.xZoom[NAVIGATION_ARRANGEMENT];
	// The repeat of the clip the pressed column falls in (16.16 squares).
	int64_t x_start_big = int64_t{arrangement_column(instance_start + frame.window.start)} << 16;
	const int64_t clip_length_big = deluge::base::trunc_div(int64_t{loop_length} << 16, arrangement_zoom);
	if (clip_length_big != 0) {
		while (((x_start_big + clip_length_big) >> 16) <= x) {
			x_start_big += clip_length_big;
		}
	}
	PadLEDs::explodeAnimationXStartBig = static_cast<int32_t>(x_start_big);
	PadLEDs::explodeAnimationXWidthBig =
	    static_cast<int32_t>(deluge::base::trunc_div(frame.window.end - frame.window.start, arrangement_zoom) << 16);

	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::explodeAnimationDirection = 1;
	if (frame.pads_drawn) {
		PadLEDs::renderExplodeAnimation(0);
	}
	else {
		PadLEDs::renderAudioClipExplodeAnimation(0);
	}
	PadLEDs::sendOutSidebarColours(); // the first explode frame cleared them
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_CLIP_VIEW);
	return true;
}

bool arrangerTransitionToArrangementEditor() {
	namespace host = deluge::gui::shell_host;
	Clip* const clip = getCurrentClip();
	const deluge::project::ClipAddress address{clip->id()};
	const bool audio = host::clip_destination(address) == host::ClipDestination::AUDIO_CLIP;
	if (audio && getCurrentAudioClip()->sampleHolder.audioFile == nullptr) {
		changeRootUI(&arrangerRootView()); // no sample: straight back
		return true;
	}

	Output& output = *clip->output;
	const deluge::model::InstanceList instances = deluge::model::instances_of(*currentSong, output);
	const std::optional<deluge::model::InstanceView> instance = host::instance_at(
	    output, instances.first_at_or_after(currentSong->persistentView.lastClipInstanceEnteredStartPos));
	if (!instance || instance->clip != clip) {
		return false;
	}
	const std::optional<host::ClipFrame> frame = host::clip_transition_frame(address, host::FrameUse::IMPLODE);
	if (!frame) {
		return false;
	}
	currentUIMode = UI_MODE_IMPLODE_ANIMATION;

	// The instance's track on screen: the rows scrolled the least that shows it.
	auto& persistent = currentSong->persistentView;
	int32_t row = currentSong->getOutputIndex(&output) - persistent.arrangementYScroll;
	if (row < 0 || row >= kDisplayHeight) {
		const int32_t by = row < 0 ? row : row - kDisplayHeight + 1;
		host::set_arrangement_navigation(persistent.xScroll[NAVIGATION_ARRANGEMENT],
		                                 persistent.xZoom[NAVIGATION_ARRANGEMENT], persistent.arrangementYScroll + by);
		row -= by;
	}
	if (audio) {
		waveformRenderer.collapseAnimationToWhichRow = row;
		PadLEDs::setupAudioClipCollapseOrExplodeAnimation(getCurrentAudioClip());
	}
	else {
		PadLEDs::explodeAnimationYOriginBig = row << 16;
	}

	// Of the instance's repeats, the one whose middle lies nearest the screen's middle (16.16 squares).
	const int32_t loop_length = clip->loopLength();
	const uint32_t arrangement_zoom = persistent.xZoom[NAVIGATION_ARRANGEMENT];
	const int64_t clip_length_big = deluge::base::trunc_div(int64_t{loop_length} << 16, arrangement_zoom);
	constexpr int64_t kMiddleBig = int64_t{kDisplayWidth >> 1} << 16;
	int64_t x_start_big = int64_t{arrangement_column(instance->pos + frame->window.start)} << 16;
	const int64_t extra_repeats = deluge::base::trunc_div(instance->length - 1, loop_length);
	int64_t distance = 0;
	for (int64_t i = 0; i < extra_repeats; ++i) {
		if (i == 0) {
			const int64_t middle = x_start_big + (clip_length_big >> 1);
			distance = middle < kMiddleBig ? kMiddleBig - middle : middle - kMiddleBig;
		}
		const int64_t next = x_start_big + clip_length_big;
		const int64_t next_middle = next + (clip_length_big >> 1);
		const int64_t next_distance = next_middle < kMiddleBig ? kMiddleBig - next_middle : next_middle - kMiddleBig;
		if (next_distance >= distance) {
			break;
		}
		x_start_big = next;
		distance = next_distance;
	}
	PadLEDs::explodeAnimationXStartBig = static_cast<int32_t>(x_start_big);
	PadLEDs::explodeAnimationXWidthBig =
	    static_cast<int32_t>(deluge::base::trunc_div(frame->window.end - frame->window.start, arrangement_zoom) << 16);

	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::explodeAnimationDirection = -1;
	// The clip views but the audio clip's take their sidebar away first.
	if (getCurrentUI() != &audioClipView) {
		PadLEDs::clearSideBar();
	}
	PadLEDs::explodeAnimationTargetUI = &arrangerRootView();
	uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, 35);
	deluge::gui::shared_arrangement_follow().stop(); // judged again where the screen lands
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_ARRANGER_VIEW);
	return true;
}

void arrangerPadsIntoFadeStore() {
	if (currentUIMode != UI_MODE_ANIMATION_FADE) {
		return;
	}
	const deluge::ui::gfx::grid::PadGrid pads = arranger_scene().transition_pads();
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		RGB* const row = PadLEDs::imageStore[kDisplayHeight + y];
		uint8_t* const occupancy = PadLEDs::occupancyMaskStore[kDisplayHeight + y];
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			row[x] = pads.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
		}
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			occupancy[x] = row[x] != RGB{} ? 64 : 0;
		}
		PadLEDs::refreshSidebarOccupancy(row, occupancy);
	}
}
