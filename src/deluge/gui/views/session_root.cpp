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
///        outside callers' members the scene cannot take; and its transitions into a clip's view and back, which the
///        shell plays, and the automation view's, which the pad driver still plays.

#include "gui/views/session_root.h"
#include "base/notify/dirty_set.h"
#include "board_config.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_host/clip_frames.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host/launch_actions.h"
#include "gui/ui/shell_host/root_views.h"
#include "gui/ui/shell_host/song_clip_timeline.h"
#include "gui/ui/shell_host/status_pad.h"
#include "gui/ui/shell_root_view.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/performance_root.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/stem_export/stem_export.h"
#include "project/arrangement.h"
#include "project/clip_address.h"
#include "ui/scenes/bind/ports/launch_actions.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/services/clip_transition.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/widgets/grid/sidebar.h"
#include "ui/widgets/grid/waveform_collapse.h"
#include "util/misc.h"

import std.compat;
import deluge.music.core;
import deluge.ui.gfx.grid.pad_grid;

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
	if (!deluge::ui::scenes::session::session_scene().held_clip()) {
		deluge::gui::shell_host::focus_knobs_on(currentSong);
	}
	if (currentSong != nullptr) {
		currentSong->persistentView.lastClipInstanceEnteredStartPos = -1;
	}
}

/// @brief The tempo the resting screen last showed (`SessionView::lastDisplayedTempo`): a change redraws it.
float shownTempo = 0;

} // namespace

void SessionRootHooks::graphics_routine() {
	deluge::gui::shell_host::updateCompressorLeds();
	deluge::gui::ui::root_knobs::send_vu_meter_if_changed();
	// `displayPotentialTempoChange`: the screen redrawn when the tempo it shows has moved.
	if (const float tempo = playbackHandler.calculateBPM(playbackHandler.getTimePerInternalTickFloat());
	    tempo != shownTempo) {
		shownTempo = tempo;
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
}

void SessionRootHooks::focus_regained() {
	sessionFocusRegained();
}

// The root view's constraint is vacuous where the scene is only declared; the scene is complete here.
static_assert(deluge::gui::ui::RootSceneMembers<deluge::ui::scenes::session::SessionScene>);

PLACE_SDRAM_BSS deluge::gui::ui::ShellRootView<deluge::ui::scenes::session::SessionScene,
                                               deluge::gui::ui::NoLegacyMembers, SessionRootHooks>
    sessionView{
        &deluge::ui::scenes::session::session_scene, deluge::ui::scenes::session::kSessionSceneKind,
        deluge::gui::ui::RootViewTraits{
            .type = UIType::SESSION, .knobs = UIModControllableContext::SONG, .clip_minder = false, .triplets = true}};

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

using deluge::ui::gfx::Color;

namespace {

using deluge::gui::shell_host::clip_destination;
using deluge::gui::shell_host::clip_transition_frame;
using deluge::gui::shell_host::ClipDestination;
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
using deluge::ui::widgets::grid::WaveformTransition;
using services::ClipTransitionSpec;

/// @return Whether the shell plays @p destination's transitions from an image of its view: an instrument clip's own
///         view and the keyboard. The audio clip's move its waveform; the automation view's are still the pad driver's.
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
	// The mode first, as legacy set it before the root changed: the fade's, or none where the transition ends here.
	currentUIMode = arrival.fades ? UI_MODE_ANIMATION_FADE : UI_MODE_NONE;
	if (arrival.fades) {
		g_heldMode = UI_MODE_ANIMATION_FADE;
	}
	changeRootUI(arrival.root);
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
		return keyboard ? services::keyboard_source(deluge::ui::scenes::keyboard::keyboard_scene().transition_pads(),
		                                            false, 1)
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

/// @brief The audio clip @p clip's waveform for a transition collapsing onto @p row; none without a sample.
[[nodiscard]] std::optional<WaveformTransition> audioWaveform(ClipAddress clip, int32_t row) {
	return services::waveform_source(deluge::gui::shell_host::host_ports(), currentSong->project, clip, row);
}

/// @brief Straight back to the session from a clip with nothing to move: the pads shown fade into the session's, as
///        legacy's back from an audio clip with no sample did.
void fadeBackFromShown() {
	playOnShell(ClipTransitionSpec{.kind = ClipTransitionSpec::Kind::Shown,
	                               .source = shownPads(1, false),
	                               .duration_ms = 0,
	                               .then_fade_ms = kFadeSpeed},
	            UI_MODE_ANIMATION_FADE, &sessionView, false);
}

/// @brief The grid's explode into @p clip's view (`gridTransitionToViewForClip`).
void gridToClip(Clip* clip) {
	currentUIMode = UI_MODE_EXPLODE_ANIMATION;
	const int32_t clipX = std::clamp<int32_t>(gridColumn(clip->output), 0, kDisplayWidth);
	const int32_t clipY = std::clamp<int32_t>(gridRow(clip->section()), 0, kDisplayHeight);
	const ClipAddress address{clip->id()};
	if (const ClipDestination destination = clip_destination(address); shellPlays(destination)) {
		const bool keyboard = destination == ClipDestination::KEYBOARD;
		// The clip view fades its sidebar in, unless its arrival zooms; the keyboard shows it as it arrives.
		const bool fade = !keyboard && !arrivalWouldZoom();
		playOnShell(ClipTransitionSpec{.kind = ClipTransitionSpec::Kind::Explode,
		                               .source = transitionSource(destination, address, FrameUse::EXPLODE),
		                               .x_start_big = clipX << 16,
		                               .x_width_big = 1 << 16,
		                               .y_origin_big = clipY << 16,
		                               .duration_ms = kClipCollapseSpeed,
		                               .cadence_ms = 35,
		                               .then_fade_ms = fade ? 130u : 0u},
		            UI_MODE_EXPLODE_ANIMATION, destinationRoot(destination), !keyboard);
		iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_TRANSITION_TO_CLIP_VIEW);
		return;
	}
	if (clip_destination(address) == ClipDestination::AUDIO_CLIP) {
		const std::optional<WaveformTransition> waveform = audioWaveform(address, clipY);
		if (!waveform) {
			currentUIMode = UI_MODE_NONE; // no sample: straight there
			changeRootUI(&audioClipView);
			return;
		}
		// No fade after it: the audio clip view has no sidebar to fade in.
		playOnShell(ClipTransitionSpec{.kind = ClipTransitionSpec::Kind::WaveformExplode,
		                               .waveform = *waveform,
		                               .x_start_big = clipX << 16,
		                               .x_width_big = 1 << 16,
		                               .duration_ms = kClipCollapseSpeed,
		                               .cadence_ms = 35},
		            UI_MODE_EXPLODE_ANIMATION, &audioClipView, false);
		iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_TRANSITION_TO_CLIP_VIEW);
		return;
	}
	// The automation view's explode, its pads drawn into the store, is still the pad driver's.
	PadLEDs::explodeAnimationYOriginBig = clipY << 16;
	(void)clip_transition_frame(address, FrameUse::EXPLODE);
	PadLEDs::explodeAnimationXStartBig = clipX << 16;
	PadLEDs::explodeAnimationXWidthBig = 1 << 16;
	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::explodeAnimationDirection = 1;
	PadLEDs::renderExplodeAnimation(0);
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
	const int32_t clipX = std::clamp<int32_t>(gridColumn(clip->output), 0, kDisplayWidth);
	const int32_t clipY = std::clamp<int32_t>(gridRow(clip->section()), 0, kDisplayHeight);
	if (clip_destination(address) == ClipDestination::AUDIO_CLIP) {
		const std::optional<WaveformTransition> waveform = audioWaveform(address, clipY);
		if (!waveform) {
			fadeBackFromShown(); // no sample: straight back
			return;
		}
		playOnShell(ClipTransitionSpec{.kind = ClipTransitionSpec::Kind::WaveformImplode,
		                               .waveform = *waveform,
		                               .x_start_big = clipX << 16,
		                               .x_width_big = 1 << 16,
		                               .duration_ms = kClipCollapseSpeed,
		                               .cadence_ms = 35,
		                               .then_fade_ms = 130},
		            UI_MODE_IMPLODE_ANIMATION, &sessionView, false);
		iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_TRANSITION_TO_SESSION_VIEW);
		return;
	}
	// The automation view's implode is still the pad driver's.
	currentUIMode = UI_MODE_IMPLODE_ANIMATION;
	(void)clip_transition_frame(address, FrameUse::IMPLODE);
	PadLEDs::explodeAnimationYOriginBig = clipY << 16;
	PadLEDs::explodeAnimationXStartBig = clipX << 16;
	PadLEDs::explodeAnimationXWidthBig = 1 << 16;
	PadLEDs::recordTransitionBegin(kClipCollapseSpeed);
	PadLEDs::explodeAnimationDirection = -1;
	PadLEDs::clearSideBar();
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
	const std::optional<WaveformTransition> waveform = audioWaveform(address, clipPlaceOnScreen);
	if (!waveform) {
		currentUIMode = UI_MODE_NONE; // no sample: straight there
		changeRootUI(&audioClipView);
		return;
	}
	// The frames draw no sidebar, as the audio clip view has none.
	playOnShell(ClipTransitionSpec{.kind = ClipTransitionSpec::Kind::WaveformExpand,
	                               .waveform = *waveform,
	                               .duration_ms = kClipCollapseSpeed,
	                               .cadence_ms = UI_MS_PER_REFRESH},
	            UI_MODE_AUDIO_CLIP_EXPANDING, &audioClipView, false);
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
		if (const std::optional<WaveformTransition> waveform = audioWaveform(address, rowOnScreen(clip))) {
			playOnShell(ClipTransitionSpec{.kind = ClipTransitionSpec::Kind::WaveformCollapse,
			                               .waveform = *waveform,
			                               .duration_ms = kClipCollapseSpeed,
			                               .cadence_ms = UI_MS_PER_REFRESH,
			                               .then_fade_ms = kFadeSpeed},
			            UI_MODE_AUDIO_CLIP_COLLAPSING, &sessionView, false);
		}
		else {
			fadeBackFromShown(); // no sample: straight back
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
