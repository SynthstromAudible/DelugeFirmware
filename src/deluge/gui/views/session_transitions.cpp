/*
 * Copyright © 2014-2026 Synthstrom Audible Limited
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
/// @brief The session's transitions into a clip's view and back, driving `PadLEDs` as the legacy session view did,
///        the session's own pads drawn by its scene.

#include "gui/views/session_root.h"
#include "ui/scenes/session/session_scene.h"

#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/keyboard_root.h"
#include "gui/waveform/waveform_renderer.h"
#include "hid/led/pad_leds.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/output.h"
#include "model/song/song.h"

#include <algorithm>
#include <cstring>

namespace {

using deluge::ui::scenes::session::session_scene;

/// @brief The clip's row on the rows layout's screen (`getClipPlaceOnScreen`): above or below it when off it.
[[nodiscard]] int32_t rowOnScreen(Clip* clip) {
	return currentSong->live.clips.session_clips.getIndexForClip(clip) - currentSong->persistentView.songViewYScroll;
}

/// @brief The grid column of @p output's track (`gridXFromTrack(gridTrackIndexFromTrack(...))`): tracks with a clip,
///        the last output first, less the grid's horizontal scroll; -1 off the right of the grid.
[[nodiscard]] int32_t gridColumn(Output* output) {
	int32_t count = 0;
	for (Output* o = currentSong->live.media.first_output; o != nullptr; o = o->next) {
		if (o->getActiveClip() != nullptr) {
			++count;
		}
	}
	int32_t reverse = 0;
	int32_t index = -1;
	for (Output* o = currentSong->live.media.first_output; o != nullptr; o = o->next) {
		if (o == output) {
			index = (count - 1) - reverse;
			break;
		}
		if (o->getActiveClip() != nullptr) {
			++reverse;
		}
	}
	const int32_t x = index - currentSong->persistentView.songGridScrollX;
	return x >= kDisplayWidth ? -1 : x;
}

/// @brief The grid row of @p section (`gridYFromSection`): section 0 at the top, less the grid's vertical scroll; -1
///        off the top.
[[nodiscard]] int32_t gridRow(uint32_t section) {
	const int32_t y =
	    (kDisplayHeight - 1) - static_cast<int32_t>(section) + currentSong->persistentView.songGridScrollY;
	return y >= kDisplayHeight ? -1 : y;
}

/// @brief The session's pads, as its scene draws them, into the transition store's row @p first onwards: every lit pad
///        occupied, the sidebar's occupancy as `PadLEDs` reads it.
void sessionPadsInto(int32_t first) {
	const deluge::ui::gfx::grid::PadGrid pads = session_scene().transition_pads();
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		RGB* const row = PadLEDs::imageStore[first + y];
		uint8_t* const occupancy = PadLEDs::occupancyMaskStore[first + y];
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			row[x] = pads.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
		}
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			occupancy[x] = row[x] != RGB{} ? 64 : 0;
		}
		PadLEDs::refreshSidebarOccupancy(row, occupancy);
	}
}

/// @brief The keyboard view's sidebar morphs to the section colour of the clip's row, unless the row is off the screen
///        (`setUpKeyboardSidebarMorph`).
void keyboardSidebarMorph(int32_t row) {
	if (row < 0 || row >= kDisplayHeight) {
		return;
	}
	const deluge::ui::gfx::grid::PadGrid pads = session_scene().transition_pads();
	PadLEDs::enableKeyboardSidebarMorph(pads.at(kDisplayWidth + 1, static_cast<uint8_t>(row)));
}

/// @brief The grid's explode into @p clip's view (`gridTransitionToViewForClip`).
void gridToClip(Clip* clip) {
	currentUIMode = UI_MODE_EXPLODE_ANIMATION;
	const int32_t clipX = std::clamp<int32_t>(gridColumn(clip->output), 0, kDisplayWidth);
	const int32_t clipY = std::clamp<int32_t>(gridRow(clip->section()), 0, kDisplayHeight);
	const bool onKeyboardScreen =
	    clip->type == ClipType::INSTRUMENT && static_cast<InstrumentClip*>(clip)->onKeyboardScreen;
	if (clip->onAutomationClipView && !onKeyboardScreen) {
		PadLEDs::explodeAnimationYOriginBig = clipY << 16;
		// The store is drawn before `AutomationView::opened`: the clip's context, not stale arranger automation.
		automationView.onArrangerView = false;
		automationView.navSysId = automationView.getNavSysId();
		automationView.setAutomationParamType();
		if (clip->type == ClipType::INSTRUMENT) {
			instrumentClipView.recalculateColours();
			instrumentClipView.fillOffScreenImageStores();
		}
		else {
			PadLEDs::clearTransitionStoreOffScreenRows();
		}
		automationView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1], false);
	}
	else if (clip->type == ClipType::AUDIO) {
		if (static_cast<AudioClip*>(clip)->sampleHolder.audioFile == nullptr) {
			currentUIMode = UI_MODE_NONE; // no sample: straight there
			changeRootUI(&audioClipView);
			return;
		}
		waveformRenderer.collapseAnimationToWhichRow = clipY;
		PadLEDs::setupAudioClipCollapseOrExplodeAnimation(static_cast<AudioClip*>(clip));
	}
	else {
		PadLEDs::explodeAnimationYOriginBig = clipY << 16;
		if (onKeyboardScreen) {
			keyboardTransitionPads(&PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1], false);
			std::memset(PadLEDs::occupancyMaskStore[0], 0, kDisplayWidth + kSideBarWidth);
			std::memset(PadLEDs::occupancyMaskStore[kDisplayHeight + 1], 0, kDisplayWidth + kSideBarWidth);
		}
		else {
			instrumentClipView.recalculateColours();
			instrumentClipView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1],
			                                  false);
			instrumentClipView.fillOffScreenImageStores();
		}
	}
	PadLEDs::explodeAnimationXStartBig = clipX << 16;
	PadLEDs::explodeAnimationXWidthBig = 1 << 16;
	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::explodeAnimationDirection = 1;
	if (clip->type == ClipType::AUDIO) {
		PadLEDs::renderAudioClipExplodeAnimation(0);
	}
	else {
		PadLEDs::renderExplodeAnimation(0);
	}
	PadLEDs::sendOutSidebarColours(); // the first explode frame cleared them
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_CLIP_VIEW);
}

/// @brief The grid's implode back from the current clip's view (`gridTransitionToSessionView`).
void gridBack() {
	Clip* const clip = getCurrentClip();
	const bool audio = clip->type == ClipType::AUDIO && getCurrentUI() != &automationView;
	if (audio && getCurrentAudioClip()->sampleHolder.audioFile == nullptr) {
		changeRootUI(&sessionView); // no sample: straight back
		std::memcpy(PadLEDs::imageStore, PadLEDs::image, sizeof(PadLEDs::image));
		sessionFinishedTransitioningHere();
		return;
	}
	currentUIMode = UI_MODE_IMPLODE_ANIMATION;
	std::memcpy(PadLEDs::imageStore[1], PadLEDs::image, (kDisplayWidth + kSideBarWidth) * kDisplayHeight * sizeof(RGB));
	std::memcpy(PadLEDs::occupancyMaskStore[1], PadLEDs::occupancyMask,
	            (kDisplayWidth + kSideBarWidth) * kDisplayHeight);
	if (clip->type == ClipType::INSTRUMENT
	    && (getCurrentUI() == &instrumentClipView || getCurrentUI() == &automationView)) {
		instrumentClipView.fillOffScreenImageStores();
	}
	const int32_t clipX = std::clamp<int32_t>(gridColumn(clip->output), 0, kDisplayWidth);
	const int32_t clipY = std::clamp<int32_t>(gridRow(clip->section()), 0, kDisplayHeight);
	if (audio) {
		waveformRenderer.collapseAnimationToWhichRow = clipY;
		PadLEDs::setupAudioClipCollapseOrExplodeAnimation(getCurrentAudioClip());
	}
	else {
		PadLEDs::explodeAnimationYOriginBig = clipY << 16;
	}
	PadLEDs::explodeAnimationXStartBig = clipX << 16;
	PadLEDs::explodeAnimationXWidthBig = 1 << 16;
	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::explodeAnimationDirection = -1;
	if (getCurrentUI() != &audioClipView) {
		PadLEDs::clearSideBar();
	}
	PadLEDs::explodeAnimationTargetUI = &sessionView;
	uiTimerManager.setTimer(TimerName::MATRIX_DRIVER, 35);
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
}

} // namespace

uint32_t sessionClipLocalScroll(Clip* clip, uint32_t overviewScroll, uint32_t xZoom) {
	return std::min((clip->loopLength() - 1) / (xZoom * kDisplayWidth) * xZoom * kDisplayWidth, overviewScroll);
}

void sessionTransitionToViewForClip(Clip* clip) {
	if (clip == nullptr) {
		clip = getCurrentClip(); // back into the one last in
		if (clip == nullptr || clip->section() == 255) {
			return;
		}
	}
	currentSong->setCurrentClip(clip);
	const int32_t clipPlaceOnScreen = std::clamp(rowOnScreen(clip), -1_i32, kDisplayHeight);
	auto& view = currentSong->persistentView;
	view.xScroll[NAVIGATION_CLIP] =
	    sessionClipLocalScroll(clip, view.xScroll[NAVIGATION_CLIP], view.xZoom[NAVIGATION_CLIP]);
	if (view.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		gridToClip(clip);
		return;
	}
	const bool onKeyboardScreen =
	    clip->type == ClipType::INSTRUMENT && static_cast<InstrumentClip*>(clip)->onKeyboardScreen;
	// The keyboard comes first: a clip on it opens there, over its automation view.
	if (clip->onAutomationClipView && !onKeyboardScreen) {
		currentUIMode = UI_MODE_INSTRUMENT_CLIP_EXPANDING;
		automationView.onArrangerView = false;
		automationView.navSysId = automationView.getNavSysId();
		automationView.setAutomationParamType();
		// Store rows 1..kDisplayHeight are the clip's visible rows; rows 0 and kDisplayHeight + 1 the off-screen ones.
		automationView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1], false);
		clip->renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1]);
		if (clip->type == ClipType::INSTRUMENT) {
			instrumentClipView.fillOffScreenImageStores();
		}
		else {
			PadLEDs::clearTransitionStoreOffScreenRows();
		}
		PadLEDs::numAnimatedRows = kDisplayHeight + 2;
		for (int32_t y = 0; y < PadLEDs::numAnimatedRows; y++) {
			PadLEDs::animatedRowGoingTo[y] = clipPlaceOnScreen;
			PadLEDs::animatedRowGoingFrom[y] = y - 1;
		}
		PadLEDs::setupInstrumentClipCollapseAnimation(true);
		// The clock starts once the stores are ready, so their setup does not eat into the animation.
		PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
		PadLEDs::renderClipExpandOrCollapse();
		if (clip->type == ClipType::INSTRUMENT) {
			iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
		}
		return;
	}
	if (clip->type == ClipType::INSTRUMENT) {
		currentUIMode = UI_MODE_INSTRUMENT_CLIP_EXPANDING;
		if (onKeyboardScreen) {
			// The keyboard animates only its visible rows, from store row 0.
			keyboardTransitionPads(PadLEDs::imageStore, PadLEDs::occupancyMaskStore, true);
			PadLEDs::numAnimatedRows = kDisplayHeight;
			for (int32_t y = 0; y < PadLEDs::numAnimatedRows; y++) {
				PadLEDs::animatedRowGoingTo[y] = clipPlaceOnScreen;
				PadLEDs::animatedRowGoingFrom[y] = y;
			}
		}
		else {
			instrumentClipView.recalculateColours();
			instrumentClipView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1],
			                                  false);
			instrumentClipView.renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1]);
			instrumentClipView.fillOffScreenImageStores(); // after the scroll set above
			PadLEDs::numAnimatedRows = kDisplayHeight + 2;
			for (int32_t y = 0; y < PadLEDs::numAnimatedRows; y++) {
				PadLEDs::animatedRowGoingTo[y] = clipPlaceOnScreen;
				PadLEDs::animatedRowGoingFrom[y] = y - 1;
			}
		}
		PadLEDs::setupInstrumentClipCollapseAnimation(true);
		if (onKeyboardScreen) {
			keyboardSidebarMorph(clipPlaceOnScreen);
		}
		PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
		PadLEDs::renderClipExpandOrCollapse();
		iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
		return;
	}
	AudioClip* const audio = getCurrentAudioClip();
	if (audio->sampleHolder.audioFile == nullptr) {
		currentUIMode = UI_MODE_NONE; // no sample: straight there
		changeRootUI(&audioClipView);
		return;
	}
	currentUIMode = UI_MODE_AUDIO_CLIP_EXPANDING;
	waveformRenderer.collapseAnimationToWhichRow = clipPlaceOnScreen;
	PadLEDs::setupAudioClipCollapseOrExplodeAnimation(audio);
	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::renderAudioClipExpandOrCollapse();
	PadLEDs::clearSideBar(); // sends now
}

void sessionTransitionToSessionView() {
	if (currentSong->persistentView.sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
		gridBack();
		return;
	}
	Clip* const clip = getCurrentClip();
	if (clip->type == ClipType::AUDIO && getCurrentUI() != &automationView) {
		AudioClip* const audio = getCurrentAudioClip();
		if (audio == nullptr || audio->sampleHolder.audioFile == nullptr) {
			std::memcpy(PadLEDs::imageStore, PadLEDs::image, sizeof(PadLEDs::image));
			sessionFinishedTransitioningHere();
		}
		else {
			currentUIMode = UI_MODE_AUDIO_CLIP_COLLAPSING;
			waveformRenderer.collapseAnimationToWhichRow = rowOnScreen(clip);
			PadLEDs::setupAudioClipCollapseOrExplodeAnimation(audio);
			PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
			PadLEDs::renderAudioClipExpandOrCollapse();
		}
		iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
		return;
	}
	const int32_t toRow = rowOnScreen(clip);
	bool fromKeyboard = false;
	if (getCurrentUI() == &automationView) {
		// The automation collapse uses the instrument clip view's store: off-screen row, visible rows, off-screen row.
		automationView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1], false);
		clip->renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1]);
		if (clip->type == ClipType::INSTRUMENT) {
			instrumentClipView.fillOffScreenImageStores();
		}
		else {
			PadLEDs::clearTransitionStoreOffScreenRows();
		}
		PadLEDs::numAnimatedRows = kDisplayHeight + 2;
		for (int32_t y = 0; y < PadLEDs::numAnimatedRows; y++) {
			PadLEDs::animatedRowGoingTo[y] = toRow;
			PadLEDs::animatedRowGoingFrom[y] = y - 1;
		}
	}
	else if (getCurrentInstrumentClip()->onKeyboardScreen) {
		fromKeyboard = true;
		// The keyboard's collapse starts from the frame on the LEDs: drawing it again could change a sidebar colour.
		std::memcpy(PadLEDs::imageStore, PadLEDs::image, sizeof(PadLEDs::image));
		std::memcpy(PadLEDs::occupancyMaskStore, PadLEDs::occupancyMask, sizeof(PadLEDs::occupancyMask));
		PadLEDs::numAnimatedRows = kDisplayHeight;
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			PadLEDs::animatedRowGoingTo[y] = toRow;
			PadLEDs::animatedRowGoingFrom[y] = y;
		}
	}
	else {
		instrumentClipView.renderMainPads(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1], false);
		instrumentClipView.renderSidebar(0xFFFFFFFF, &PadLEDs::imageStore[1], &PadLEDs::occupancyMaskStore[1]);
		PadLEDs::numAnimatedRows = kDisplayHeight + 2;
		for (int32_t y = 0; y < PadLEDs::numAnimatedRows; y++) {
			PadLEDs::animatedRowGoingTo[y] = toRow;
			PadLEDs::animatedRowGoingFrom[y] = y - 1;
		}
	}
	// After the renders above, which draw nothing in this mode.
	currentUIMode = UI_MODE_INSTRUMENT_CLIP_COLLAPSING;
	PadLEDs::setupInstrumentClipCollapseAnimation(true);
	if (fromKeyboard) {
		keyboardSidebarMorph(toRow);
	}
	if (getCurrentUI() == &instrumentClipView) {
		instrumentClipView.fillOffScreenImageStores();
	}
	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::renderClipExpandOrCollapse();
	iterateAndCallSpecificDeviceHook(MIDICableUSBHosted::Hook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
}

void sessionFinishedTransitioningHere() {
	currentUIMode = UI_MODE_ANIMATION_FADE;
	PadLEDs::recordTransitionBegin(kFadeSpeed);
	changeRootUI(&sessionView);
	sessionPadsInto(kDisplayHeight); // what the fade goes to
	PadLEDs::timerRoutine();
}

void sessionTransitionRow(uint8_t yDisplay, RGB row[kDisplayWidth + kSideBarWidth],
                          uint8_t occupancy[kDisplayWidth + kSideBarWidth]) {
	if (yDisplay >= kDisplayHeight) {
		return;
	}
	const deluge::ui::gfx::grid::PadGrid pads = session_scene().transition_pads();
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		row[x] = pads.at(static_cast<uint8_t>(x), yDisplay);
		occupancy[x] = row[x] != RGB{} ? 64 : 0;
	}
}
