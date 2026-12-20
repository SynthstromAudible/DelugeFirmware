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

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_root_view.h"
#include "gui/views/session_root.h"
#include "project/clip_address.h"
#include "ui/scenes/session/session_scene.h"

#include "gui/ui/shell_host/clip_frames.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/song_clip_timeline.h"
#include "gui/ui/shell_host/status_pad.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/waveform/waveform_renderer.h"
#include "hid/led/pad_leds.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/services/clip_transition.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/widgets/grid/sidebar.h"
#include "util/misc.h"

import std.compat;

import deluge.ui.gfx.grid.pad_grid;

using deluge::ui::gfx::Color;

namespace {

using deluge::gui::shell_host::clip_destination;
using deluge::gui::shell_host::clip_transition_frame;
using deluge::gui::shell_host::ClipDestination;
using deluge::gui::shell_host::ClipFrame;
using deluge::gui::shell_host::FrameUse;
using deluge::project::ClipAddress;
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

/// @brief The session's pads, as its scene draws them, into the transition store's row @p first onwards.
void sessionPadsInto(int32_t first) {
	deluge::gui::ui::padsIntoTransitionStore(session_scene().transition_pads(), first);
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

namespace services = deluge::ui::scenes::services;
using deluge::ui::gfx::grid::ClipCollapse;
using deluge::ui::gfx::grid::MarginedImage;
using services::ClipTransitionSpec;

/// @return Whether the shell plays @p destination's transitions: an instrument clip's own view and the keyboard (the
///         automation view's and the audio clip's are still the pad driver's).
[[nodiscard]] bool shellPlays(ClipDestination destination) {
	return destination == ClipDestination::INSTRUMENT_CLIP || destination == ClipDestination::KEYBOARD;
}

/// @brief The root a clip's view opens in.
[[nodiscard]] UI* destinationRoot(ClipDestination destination) {
	return destination == ClipDestination::KEYBOARD ? static_cast<UI*>(&keyboardScreen)
	                                                : static_cast<UI*>(&instrumentClipView);
}

/// @brief The playing transition's arrival: the root it goes to, whether that clip view zooms in to fit the clip as it
///        arrives, and whether a fade follows.
struct Arrival {
	UI* root = nullptr;
	bool zooms = false;
	bool fades = false;
};
Arrival g_arrival;

/// @brief The UI mode the playing transition holds: whoever clears it ends the transition, as it ended legacy's.
uint32_t g_heldMode = UI_MODE_NONE;

[[nodiscard]] bool sessionTransitionHeld() {
	return isUIModeActive(g_heldMode);
}

/// @brief The transition's moving part has ended: the view it goes to becomes the root, zoomed in to fit the clip if it
///        is the clip's view, and the UI holds the fade's mode while the fade runs, as legacy's end of the animation
///        did.
void sessionTransitionArrived() {
	const Arrival arrival = std::exchange(g_arrival, {});
	changeRootUI(arrival.root);
	if (arrival.fades) {
		currentUIMode = UI_MODE_ANIMATION_FADE;
		g_heldMode = UI_MODE_ANIMATION_FADE;
	}
	if (arrival.zooms && deluge::gui::shell_host::clip_arrival_zoom(true)) {
		uiNeedsRendering(getRootUI(), 0, 0xFFFFFFFF);
	}
}

/// @brief The transition and its fade have ended: input is taken again.
void sessionTransitionLanded() {
	currentUIMode = UI_MODE_NONE;
}

/// @return Whether the clip view's arrival zooms in (`clip_arrival_zoom`), asked of a copy of the navigation.
[[nodiscard]] bool arrivalWouldZoom() {
	deluge::ui::scenes::timeline::TimelineState timeline = deluge::gui::shell_host::song_clip_timeline();
	return timeline.zoom_to_max(getCurrentClip()->getMaxZoom(), true);
}

/// @brief The pads as the shell last drew them, from margined row @p first_row: occupied where lit, but every main pad
///        of the keyboard (@p keyboard), as the keyboard's own frame marks them.
[[nodiscard]] MarginedImage shownPads(uint8_t first_row, bool keyboard) {
	Color pads[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
	deluge::gui::ui::shellRuntime().copyGrid(0xFFFFFFFFu, pads, 0, kDisplayWidth + kSideBarWidth);
	MarginedImage m;
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			m.pads[first_row + y][x] = pads[y][x];
			m.occupancy[first_row + y][x] = (keyboard && x < kDisplayWidth) || pads[y][x] != Color{} ? 64 : 0;
		}
	}
	return m;
}

/// @brief The instrument clip view's image of @p clip for a transition, the parts @p parts asks for.
[[nodiscard]] MarginedImage instrumentClipImage(ClipAddress clip, services::SourceParts parts) {
	return services::instrument_clip_source(
	    deluge::ui::scenes::instrument_clip::instrument_clip_scene().transition_image_on(
	        deluge::gui::shell_host::host_ports(), currentSong->project, clip, parts.sidebar, parts.off_screen),
	    parts);
}

/// @brief What @p destination's view of @p clip shows for @p use, as the transition moves it.
[[nodiscard]] MarginedImage transitionSource(ClipDestination destination, ClipAddress clip, FrameUse use) {
	const bool keyboard = destination == ClipDestination::KEYBOARD;
	// The off-screen rows of a going back come from the view only while it is the UI the user sees.
	const bool seen = instrumentClipIs(getCurrentUI());
	switch (use) {
	case FrameUse::EXPLODE:
		// The keyboard's sidebar rides along for its last frame; the explode moves only the main pads.
		return keyboard ? services::keyboard_source(deluge::ui::scenes::keyboard::keyboard_scene().transition_pads(),
		                                            true, 1)
		                : instrumentClipImage(clip, {.pads = true, .sidebar = false, .off_screen = true});
	case FrameUse::EXPAND:
		// The keyboard expands only its visible rows, from margined row 0.
		return keyboard ? services::keyboard_source(deluge::ui::scenes::keyboard::keyboard_scene().transition_pads(),
		                                            true, 0)
		                : instrumentClipImage(clip, {.pads = true, .sidebar = true, .off_screen = true});
	case FrameUse::COLLAPSE:
		// The keyboard collapses the frame it shows, from margined row 0: drawing it again could change a sidebar
		// colour.
		return keyboard ? shownPads(0, true)
		                : instrumentClipImage(clip, {.pads = true, .sidebar = true, .off_screen = seen});
	case FrameUse::IMPLODE:
		break;
	}
	// An implode moves the frame shown, with the clip view's rows just off the screen while it is seen.
	MarginedImage m = shownPads(1, keyboard);
	if (!keyboard && seen) {
		const MarginedImage edges = instrumentClipImage(clip, {.pads = false, .sidebar = false, .off_screen = true});
		m.pads.front() = edges.pads.front();
		m.occupancy.front() = edges.occupancy.front();
		m.pads.back() = edges.pads.back();
		m.occupancy.back() = edges.occupancy.back();
	}
	return m;
}

/// @brief A rows-layout expand or collapse of the current clip into session row @p row.
[[nodiscard]] ClipCollapse rowsCollapse(Clip& clip, bool keyboard, int32_t row, bool expanding) {
	ClipCollapse c;
	// The keyboard moves only its visible rows, from margined row 0; the other views their off-screen rows too.
	c.rows = keyboard ? kDisplayHeight : kDisplayHeight + 2;
	for (size_t y = 0; y < c.rows; ++y) {
		c.row_to[y] = static_cast<int16_t>(row);
		c.row_from[y] = static_cast<int16_t>(keyboard ? static_cast<int32_t>(y) : static_cast<int32_t>(y) - 1);
	}
	c.expanding = expanding;
	c.mute_colour = deluge::ui::widgets::grid::status_colour(deluge::gui::shell_host::status_pad_of(clip, true),
	                                                         deluge::gui::shell_host::status_colours());
	// The keyboard's sidebar morphs to the section colour of the clip's row, unless the row is off the screen.
	if (keyboard && row >= 0 && row < kDisplayHeight) {
		c.keyboard_section_colour = session_scene().transition_pads().at(kDisplayWidth + 1, static_cast<uint8_t>(row));
	}
	const deluge::ui::scenes::timeline::TimelineState timeline = deluge::gui::shell_host::song_clip_timeline();
	c.grey_start = timeline.square_from_pos(clip.loopLength() - 1) + 1;
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		if (!timeline.square_defined(x)) {
			c.undefined_cols |= 1u << x;
		}
	}
	return c;
}

/// @brief @p spec played on the shell, the UI held in @p mode until it arrives at @p root: input waits for the
///        transition, as legacy's mode made it. @p zooms: the clip's view zooms in to fit the clip as it arrives.
void playOnShell(const ClipTransitionSpec& spec, uint32_t mode, UI* root, bool zooms) {
	currentUIMode = mode;
	g_heldMode = mode;
	g_arrival = {.root = root, .zooms = zooms, .fades = spec.then_fade_ms != 0};
	deluge::gui::ui::ShellRuntime& runtime = deluge::gui::ui::shellRuntime();
	services::clip_transition().start(
	    runtime.shell(), spec, runtime.nowMs(),
	    {.arrived = &sessionTransitionArrived, .landed = &sessionTransitionLanded, .held = &sessionTransitionHeld});
	deluge::gui::ui::ShellRuntime::armTickSoon();
}

/// @brief The grid's explode into @p clip's view (`gridTransitionToViewForClip`).
void gridToClip(Clip* clip) {
	currentUIMode = UI_MODE_EXPLODE_ANIMATION;
	const int32_t clipX = std::clamp<int32_t>(gridColumn(clip->output), 0, kDisplayWidth);
	const int32_t clipY = std::clamp<int32_t>(gridRow(clip->section()), 0, kDisplayHeight);
	const ClipAddress address{clip->id()};
	if (const ClipDestination destination = clip_destination(address); shellPlays(destination)) {
		const bool keyboard = destination == ClipDestination::KEYBOARD;
		// The clip view fades its sidebar in, unless its arrival zooms; the keyboard shows its sidebar on the last
		// frame.
		const bool fade = !keyboard && !arrivalWouldZoom();
		playOnShell(ClipTransitionSpec{.kind = ClipTransitionSpec::Kind::Explode,
		                               .source = transitionSource(destination, address, FrameUse::EXPLODE),
		                               .x_start_big = clipX << 16,
		                               .x_width_big = 1 << 16,
		                               .y_origin_big = clipY << 16,
		                               .duration_ms = kClipCollapseSpeed,
		                               .cadence_ms = 35,
		                               .then_fade_ms = fade ? 130u : 0u,
		                               .lands_with_sidebar = keyboard},
		            UI_MODE_EXPLODE_ANIMATION, destinationRoot(destination), !keyboard);
		iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_TRANSITION_TO_CLIP_VIEW);
		return;
	}
	if (clip_destination(address) == ClipDestination::AUDIO_CLIP) {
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
	}
	// The destination's frame picks the explode: an audio clip shown on the automation view explodes its pads.
	const bool waveform = !clip_transition_frame(address, FrameUse::EXPLODE).value_or(ClipFrame{}).pads_drawn;
	PadLEDs::explodeAnimationXStartBig = clipX << 16;
	PadLEDs::explodeAnimationXWidthBig = 1 << 16;
	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::explodeAnimationDirection = 1;
	if (waveform) {
		PadLEDs::renderAudioClipExplodeAnimation(0);
	}
	else {
		PadLEDs::renderExplodeAnimation(0);
	}
	PadLEDs::sendOutSidebarColours(); // the first explode frame cleared them
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_TRANSITION_TO_CLIP_VIEW);
}

/// @brief The grid's implode back from the current clip's view (`gridTransitionToSessionView`).
void gridBack() {
	Clip* const clip = getCurrentClip();
	const ClipAddress address{clip->id()};
	if (const ClipDestination destination = clip_destination(address); shellPlays(destination)) {
		const int32_t clipX = std::clamp<int32_t>(gridColumn(clip->output), 0, kDisplayWidth);
		const int32_t clipY = std::clamp<int32_t>(gridRow(clip->section()), 0, kDisplayHeight);
		playOnShell(ClipTransitionSpec{.kind = ClipTransitionSpec::Kind::Implode,
		                               .source = transitionSource(destination, address, FrameUse::IMPLODE),
		                               .x_start_big = clipX << 16,
		                               .x_width_big = 1 << 16,
		                               .y_origin_big = clipY << 16,
		                               .duration_ms = kClipCollapseSpeed,
		                               .cadence_ms = 35,
		                               .then_fade_ms = 130},
		            UI_MODE_IMPLODE_ANIMATION, &sessionView, false);
		iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
		return;
	}
	const bool audio = clip_destination(address) == ClipDestination::AUDIO_CLIP;
	if (audio && getCurrentAudioClip()->sampleHolder.audioFile == nullptr) {
		changeRootUI(&sessionView); // no sample: straight back
		std::memcpy(PadLEDs::imageStore, PadLEDs::image, sizeof(PadLEDs::image));
		sessionFinishedTransitioningHere();
		return;
	}
	currentUIMode = UI_MODE_IMPLODE_ANIMATION;
	(void)clip_transition_frame(address, FrameUse::IMPLODE);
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
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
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
	const ClipAddress address{clip->id()};
	const ClipDestination destination = clip_destination(address);
	if (shellPlays(destination)) {
		const bool keyboard = destination == ClipDestination::KEYBOARD;
		playOnShell(ClipTransitionSpec{.kind = ClipTransitionSpec::Kind::Expand,
		                               .source = transitionSource(destination, address, FrameUse::EXPAND),
		                               .collapse = rowsCollapse(*clip, keyboard, clipPlaceOnScreen, true),
		                               .duration_ms = kClipCollapseSpeed,
		                               .cadence_ms = kClipExpandCollapseRefreshMs},
		            UI_MODE_INSTRUMENT_CLIP_EXPANDING, destinationRoot(destination), !keyboard);
		if (clip->type == ClipType::INSTRUMENT) {
			iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
		}
		return;
	}
	if (destination != ClipDestination::AUDIO_CLIP) {
		currentUIMode = UI_MODE_INSTRUMENT_CLIP_EXPANDING;
		(void)clip_transition_frame(address, FrameUse::EXPAND);
		// The keyboard animates only its visible rows, from store row 0; the other views their off-screen rows too.
		const bool keyboard = destination == ClipDestination::KEYBOARD;
		PadLEDs::numAnimatedRows = keyboard ? kDisplayHeight : kDisplayHeight + 2;
		for (int32_t y = 0; y < PadLEDs::numAnimatedRows; y++) {
			PadLEDs::animatedRowGoingTo[y] = clipPlaceOnScreen;
			PadLEDs::animatedRowGoingFrom[y] = keyboard ? y : y - 1;
		}
		PadLEDs::setupInstrumentClipCollapseAnimation(true);
		if (keyboard) {
			keyboardSidebarMorph(clipPlaceOnScreen);
		}
		// The clock starts once the stores are ready, so their setup does not eat into the animation.
		PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
		PadLEDs::renderClipExpandOrCollapse();
		if (clip->type == ClipType::INSTRUMENT) {
			iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
		}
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
	const ClipAddress address{clip->id()};
	const ClipDestination destination = clip_destination(address);
	if (destination == ClipDestination::AUDIO_CLIP) {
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
		iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
		return;
	}
	const int32_t toRow = rowOnScreen(clip);
	if (shellPlays(destination)) {
		const bool keyboard = destination == ClipDestination::KEYBOARD;
		// The source is drawn before the collapse's mode is set: the views draw nothing in it.
		ClipTransitionSpec spec{.kind = ClipTransitionSpec::Kind::Collapse,
		                        .source = transitionSource(destination, address, FrameUse::COLLAPSE),
		                        .duration_ms = kClipCollapseSpeed,
		                        .cadence_ms = kClipExpandCollapseRefreshMs,
		                        .then_fade_ms = kFadeSpeed};
		spec.collapse = rowsCollapse(*clip, keyboard, toRow, false);
		playOnShell(spec, UI_MODE_INSTRUMENT_CLIP_COLLAPSING, &sessionView, false);
		iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
		return;
	}
	// Drawn before the collapse's mode is set: the views draw nothing in it.
	(void)clip_transition_frame(address, FrameUse::COLLAPSE);
	const bool keyboard = destination == ClipDestination::KEYBOARD;
	PadLEDs::numAnimatedRows = keyboard ? kDisplayHeight : kDisplayHeight + 2;
	for (int32_t y = 0; y < PadLEDs::numAnimatedRows; y++) {
		PadLEDs::animatedRowGoingTo[y] = toRow;
		PadLEDs::animatedRowGoingFrom[y] = keyboard ? y : y - 1;
	}
	currentUIMode = UI_MODE_INSTRUMENT_CLIP_COLLAPSING;
	PadLEDs::setupInstrumentClipCollapseAnimation(true);
	if (keyboard) {
		keyboardSidebarMorph(toRow);
	}
	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::renderClipExpandOrCollapse();
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
}

void sessionFinishedTransitioningHere() {
	currentUIMode = UI_MODE_ANIMATION_FADE;
	PadLEDs::recordTransitionBegin(kFadeSpeed);
	changeRootUI(&sessionView);
	sessionPadsInto(kDisplayHeight); // what the fade goes to
	PadLEDs::timerRoutine();
}

void sessionTransitionRow(uint8_t yDisplay, Color row[kDisplayWidth + kSideBarWidth],
                          uint8_t occupancy[kDisplayWidth + kSideBarWidth]) {
	if (yDisplay >= kDisplayHeight) {
		return;
	}
	const deluge::ui::gfx::grid::PadGrid pads = session_scene().transition_pads();
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		row[x] = pads.at(static_cast<uint8_t>(x), yDisplay);
		occupancy[x] = row[x] != Color{} ? 64 : 0;
	}
}
