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
/// @brief The session view, `SessionScene` hosted as the root, and the halves of its focus and graphics routine and the
///        outside callers' members the scene cannot take.

#include "gui/views/session_root.h"
#include "ui/scenes/session/session_scene.h"

#include "base/notify/dirty_set.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_runtime.h"
#include "gui/views/performance_root.h"
#include "gui/views/view.h"
#include "hid/display/oled.h"
#include "hid/display/oled_canvas/canvas.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/stem_export/stem_export.h"
#include "project/arrangement.h"
#include "util/etl_string.h"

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

PLACE_SDRAM_BSS deluge::gui::ui::ShellRootView<deluge::ui::scenes::session::SessionScene> sessionView{
    &deluge::ui::scenes::session::session_scene, deluge::ui::scenes::session::kSessionSceneKind,
    deluge::gui::ui::RootViewTraits{.type = UIType::SESSION,
                                    .knobs = UIModControllableContext::SONG,
                                    .clip_minder = false,
                                    .triplets = true,
                                    .graphics_routine = &sessionRootGraphicsRoutine},
    &sessionFocusRegained};

namespace {

using deluge::ui::scenes::session::session_scene;

[[nodiscard]] bool hostedIsRoot() {
	return getRootUI() == &sessionView;
}

/// @brief The hosted view's surfaces drawn again at the next tick, which this wakes.
void redraw(bool oled, bool main, bool side) {
	using deluge::base::notify::Dirty;
	if (oled) {
		deluge::base::notify::raise(Dirty::Oled);
	}
	if (main) {
		deluge::base::notify::raise(Dirty::GridMain);
	}
	if (side) {
		deluge::base::notify::raise(Dirty::GridSidebar);
	}
	deluge::gui::ui::ShellRuntime::armTickSoon();
}

/// @brief The session clip the held press names, if the hosted view holds one.
[[nodiscard]] Clip* heldClip() {
	if (!hostedIsRoot() || currentSong == nullptr) {
		return nullptr;
	}
	const auto& held = session_scene().held_clip();
	if (!held) {
		return nullptr;
	}
	for (Clip* clip : currentSong->live.clips.session_clips) {
		if (clip->id() == held->clip.clip_id) {
			return clip;
		}
	}
	return nullptr;
}

/// @brief The tempo the screen last showed (`SessionView::lastDisplayedTempo`).
float shownTempoForPopup = 0;
/// @brief The root note the screen last showed (`SessionView::lastDisplayedRootNote`).
int32_t shownRootNote = -1;

} // namespace

void sessionRequestRendering(UI* ui, uint32_t whichMainRows, uint32_t whichSideRows) {
	if (ui == &performanceView) {
		uiNeedsRendering(ui, 0, whichSideRows); // its main pads are its own
		return;
	}
	if (ui == &sessionView) {
		redraw(false, whichMainRows != 0, whichSideRows != 0);
	}
}

void sessionFlashPlayRoutine() {
	if (currentSong == nullptr) {
		return;
	}
	const auto& clips = currentSong->live.clips.session_clips;
	bool armed = false;
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		armed = std::ranges::any_of(clips, [](const Clip* clip) { return clip->armState != ArmState::OFF; });
		// The phase on: the pads flash off once more, so they end lit.
		if ((armed || view.clipArmFlashOn) && currentUIMode != UI_MODE_EXPLODE_ANIMATION
		    && currentUIMode != UI_MODE_IMPLODE_ANIMATION) {
			view.flashPlayEnable();
			sessionRequestRendering(getRootUI());
		}
		return;
	}
	// The rows: only an armed clip on the screen keeps the flash going.
	const int32_t scroll = currentSong->persistentView.songViewYScroll;
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		const int32_t index = y + scroll;
		if (index >= 0 && index < std::ssize(clips) && clips[index]->armState != ArmState::OFF) {
			armed = true;
		}
	}
	if (armed) {
		view.flashPlayEnable();
		sessionRequestRendering(getRootUI(), 0, 0xFFFFFFFF);
	}
}

void sessionDisplayPotentialTempoChange(UI* ui) {
	if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW || currentUIMode == UI_MODE_CLIP_PRESSED_IN_SONG_VIEW
	    || (hostedIsRoot() && session_scene().held_clip())) {
		return;
	}
	if (getCurrentUI() != ui || deluge::hid::display::OLED::isPermanentPopupPresent()) {
		return;
	}
	const float tempo = playbackHandler.calculateBPMForDisplay();
	if (std::abs(tempo - shownTempoForPopup) > 0.5f) {
		shownTempoForPopup = tempo;
		redraw(true, false, false); // the resting screen draws the tempo as it stands
	}
}

Clip* sessionClipForLayout() {
	return heldClip();
}

int32_t sessionClipIndexForLayout() {
	Clip* const clip = heldClip();
	if (clip == nullptr) {
		return -1;
	}
	const auto& clips = currentSong->live.clips.session_clips;
	for (int32_t i = 0; i < std::ssize(clips); ++i) {
		if (clips[i] == clip) {
			return i;
		}
	}
	return -1;
}

void sessionKeepPressFromActing() {
	session_scene().keep_press_from_acting();
}

bool sessionEnterMidiLearnMode() {
	return session_scene().enter_midi_learn();
}

void sessionExitMidiLearnMode() {
	session_scene().exit_midi_learn();
}

void sessionEnterMacrosConfigMode() {
	session_scene().enter_macros_config();
}

void sessionExitMacrosConfigMode() {
	session_scene().exit_macros_config();
}

int32_t sessionSelectedMacro() {
	const std::optional<uint8_t> macro = session_scene().selected_macro();
	return macro ? static_cast<int32_t>(*macro) : -1;
}

void sessionSetLedStates() {
	if (hostedIsRoot()) {
		redraw(false, false, false); // the scene sets its LEDs each tick
	}
}

bool sessionShowRootNoteAndScale() {
	if (getCurrentUI() != &sessionView || currentSong == nullptr) {
		return false;
	}
	if (const int32_t root = currentSong->project.scale.key.rootNote; root != shownRootNote) {
		shownRootNote = root;
		redraw(true, false, false); // the resting screen shows the root note and scale
	}
	return true;
}

void sessionHoldClipFromArranger(Clip* clip, uint8_t x, uint8_t y, int32_t row) {
	if (clip == nullptr || currentSong->live.clips.session_clips.getIndexForClip(clip) < 0) {
		return;
	}
	session_scene().take_held_clip(deluge::project::ClipAddress{.clip_id = clip->id()}, x, y, row);
}

void sessionEditNumRepeatsTilLaunch(int32_t offset) {
	// Legacy redraws the screen only when the count stays inside its range; the clamp is the host's.
	const int32_t wanted = session.numRepeatsTilLaunch + offset;
	deluge::gui::shell_host::launch_actions().next_section_command(static_cast<int8_t>(offset));
	if (wanted >= 1 && wanted <= 9999) {
		renderUIsForOled();
	}
}

const char* sessionMacroKindName(deluge::project::SessionMacroKind kind) {
	using deluge::l10n::String;
	using deluge::project::SessionMacroKind;
	switch (kind) {
	case SessionMacroKind::CLIP_LAUNCH:
		return deluge::l10n::get(String::STRING_FOR_SONG_MACRO_KIND_CLIP);
	case SessionMacroKind::OUTPUT_CYCLE:
		return deluge::l10n::get(String::STRING_FOR_SONG_MACRO_KIND_OUTPUT);
	case SessionMacroKind::SECTION:
		return deluge::l10n::get(String::STRING_FOR_SONG_MACRO_KIND_SECTION);
	default:
		return deluge::l10n::get(String::STRING_FOR_SONG_MACRO_KIND_NONE);
	}
}

void sessionDrawTempo(deluge::hid::display::oled_canvas::Canvas& canvas, const char* text, bool clearArea) {
	const int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 3;
	constexpr int32_t kMetronomeIconSpacingX = 7 + 3;
	if (clearArea) {
		canvas.clearAreaExact(OLED_MAIN_WIDTH_PIXELS - (kTextSpacingX * 6) - kMetronomeIconSpacingX,
		                      OLED_MAIN_TOPMOST_PIXEL, OLED_MAIN_WIDTH_PIXELS - 1, yPos + kTextSpacingY);
	}
	canvas.drawStringAlignRight(text, yPos, kTextSpacingX, kTextSpacingY);
	const int32_t iconX =
	    OLED_MAIN_WIDTH_PIXELS - (kTextSpacingX * static_cast<int32_t>(std::strlen(text))) - kMetronomeIconSpacingX;
	canvas.drawGraphicMultiLine(deluge::hid::display::OLED::metronomeIcon, iconX, yPos, 7);
}

void sessionDrawRootNoteAndScale(deluge::hid::display::oled_canvas::Canvas& canvas, const char* text, bool clearArea) {
	const int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 32;
	if (clearArea) {
		canvas.clearAreaExact(0, yPos, OLED_MAIN_WIDTH_PIXELS - 1, yPos + kTextSpacingY);
	}
	canvas.drawString(text, 0, yPos, kTextSpacingX, kTextSpacingY);
}

namespace {

/// @brief The tempo, the song's name and its root note and scale (`renderViewDisplay`).
void drawRestingText(deluge::hid::display::oled_canvas::Canvas& canvas) {
	deluge::hid::display::OLED::clearMainImage();
	etl::string<10> tempo;
	playbackHandler.getTempoStringForOLED(playbackHandler.calculateBPM(playbackHandler.getTimePerInternalTickFloat()),
	                                      tempo);
	sessionDrawTempo(canvas, tempo.c_str(), false);
	const int32_t yPos = OLED_MAIN_TOPMOST_PIXEL + 17;
	const char* const name =
	    currentSong->project.metadata.name.empty() ? "UNSAVED" : currentSong->project.metadata.name.c_str();
	if (canvas.getStringWidthInPixels(name, kTextTitleSizeY) <= OLED_MAIN_WIDTH_PIXELS) {
		canvas.drawStringCentred(name, yPos, kTextTitleSpacingX, kTextTitleSizeY);
	}
	else {
		canvas.drawString(name, 0, yPos, kTextTitleSpacingX, kTextTitleSizeY);
		deluge::hid::display::OLED::setupSideScroller(0, name, 0, OLED_MAIN_WIDTH_PIXELS, yPos, yPos + kTextTitleSizeY,
		                                              kTextTitleSpacingX, kTextTitleSizeY, false);
	}
	etl::string<40> rootNoteAndScale;
	currentSong->getCurrentRootNoteAndScaleName(rootNoteAndScale);
	sessionDrawRootNoteAndScale(canvas, rootNoteAndScale.c_str(), false);
	deluge::hid::display::OLED::markChanged();
}

/// @brief A session launch's countdown, as a permanent popup (`displayLoopsRemainingPopup`).
void drawLaunchCountdown() {
	const int32_t sixteenths = session.getNumSixteenthNotesRemainingTilLaunch();
	if (currentUIMode != UI_MODE_NONE || sixteenths <= 0) {
		return;
	}
	etl::string<40> text;
	if (sixteenths > 16) {
		text.append("Bars Remaining: ");
		deluge::string::appendInt(text, ((sixteenths - 1) / 16) + 1);
	}
	else {
		text.append("Beats Remaining: ");
		deluge::string::appendInt(text, ((sixteenths - 1) / 4) + 1);
	}
	deluge::hid::display::OLED::clearMainImage();
	deluge::hid::display::OLED::drawPermanentPopupLookingText(text.c_str());
}

} // namespace

void sessionDrawRestingScreen(deluge::hid::display::oled_canvas::Canvas& canvas) {
	if (stemExport.processStarted) {
		stemExport.displayStemExportProgress(StemExportType::CLIP);
		return;
	}
	if (currentUIMode == UI_MODE_CLIP_PRESSED_IN_SONG_VIEW) {
		view.displayOutputName(getCurrentClip()->output, true, getCurrentClip());
	}
	else if (getCurrentUI() != &performanceView) {
		drawRestingText(canvas);
	}
	if (!playbackHandler.isEitherClockActive()) {
		return;
	}
	if (currentPlaybackMode == &session) {
		if (session.launchEventAtSwungTickCount != 0) {
			if (isNoUIModeActive()) {
				drawLaunchCountdown();
			}
			else {
				etl::string<40> text{"Loops remaining: "};
				deluge::string::appendInt(text, session.numRepeatsTilLaunch);
				deluge::hid::display::OLED::clearMainImage();
				deluge::hid::display::OLED::drawPermanentPopupLookingText(text.c_str());
			}
		}
	}
	else if (playbackHandler.stopOutputRecordingAtLoopEnd) {
		deluge::hid::display::OLED::clearMainImage();
		deluge::hid::display::OLED::drawPermanentPopupLookingText("Resampling will end...");
	}
}
