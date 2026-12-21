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
#include "base/notify/outcome.h"
#include "board_config.h"
#include "board_layout.hpp"
#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_root_view.h"
#include "gui/views/arranger_view.h"

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_guest_follow.h"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_host/arrangement_rows.h"
#include "gui/ui/shell_host/arrangement_scroll.h"
#include "gui/ui/shell_host/guest_scenes.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/instance_lookup.h"
#include "gui/ui/shell_host/root_views.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/clip_view_transitions.h"
#include "gui/views/performance_root.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/instrument/instrument.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/instance_list.h"
#include "model/topology/render_instances.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "project/clip_address.h"
#include "project/device_settings.h"
#include "project/setting_group.h"
#include "project/topology/ids.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/arranger/arranger_state.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/services/clip_transition.h"
#include "ui/scenes/services/follow.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/widgets/grid/waveform_collapse.h"
#include "util/outcome.h"
#include "util/pattern_load_open.h"

#include "board_config.h"
#include "board_layout.hpp"
#include "project/clip_address.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/bind/ports/session_edits.h"
import std.compat;
import deluge.base.numeric.divide;

namespace {

using deluge::ui::scenes::arranger::arranger_scene;

/// @return The arrangement column @p pos falls in, at the arrangement's scroll and zoom: rounded down, before the
///         scroll too.
[[nodiscard]] int32_t arrangement_column(int32_t pos) {
	const auto& persistent = currentSong->persistentView;
	return static_cast<int32_t>(deluge::base::numeric::floor_div(
	    int64_t{pos} - persistent.xScroll[NAVIGATION_ARRANGEMENT], persistent.xZoom[NAVIGATION_ARRANGEMENT]));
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

/// @brief The root view's half of its focus coming back, on the shared `View` and the LEDs: the
///        automation view's arranger context over, the knobs on the song unless an instance is held (a track's
///        audition leaves them on the song too), the LEDs a clip's view lit put out, and the song played from the
///        arrangement.
void arranger_focus_regained() {
	automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
	if (!arranger_scene().held_instance()) {
		deluge::gui::shell_host::focus_knobs_on(currentSong);
	}
	indicator_leds::setLedState(IndicatorLED::BACK, false);
	indicator_leds::setLedState(IndicatorLED::SCALE_MODE, false);
	indicator_leds::setLedState(IndicatorLED::KEYBOARD, false);
	currentSong->persistentView.lastClipInstanceEnteredStartPos = 0;
}

/// @brief The root view's graphics routine: the compressor's LEDs, the VU meter, the follow's step and the frame's
///        tick squares, and the screen drawn again for the tempo it shows. The tempo rule is `main`'s session screen's
///        (`SessionView::displayPotentialTempoChange`): only while the view is the current UI, not under an instance
///        held alone (X held over it does not count) nor a permanent popup, and once the tempo has moved by more than
///        half a beat a minute from the one shown. A whole-screen render of the song's screen shows the tempo as it
///        stands, which the comparison starts from again.
/// @param follow Step the follow before the tick squares are chosen: both only while the pad driver flashes the
///               cursor.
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
	deluge::gui::ui::root_knobs::send_vu_meter_if_changed();
	scene.follow_vu_meter();
	if (scene.flash_cursor() != deluge::project::FlashCursor::OFF) {
		scene.frame_ticks(follow);
	}
	if (!arrangerIs(getCurrentUI()) || scene.holding_instance_alone()
	    || deluge::hid::display::OLED::isPermanentPopupPresent()) {
		return;
	}
	if (const float tempo = playbackHandler.calculateBPMForDisplay(); std::abs(tempo - shown_tempo) > 0.5f) {
		shown_tempo = tempo;
		deluge::base::notify::raise(deluge::base::notify::Dirty::Oled);
		deluge::gui::ui::ShellRuntime::armTickSoon();
	}
}

/// @brief The UI modes under which the arranger follows the play cursor under another root, none held included; 0
///        ends the list.
constexpr std::array<uint32_t, 5> kFollowUIModes{UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON,
                                                 UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION, UI_MODE_HORIZONTAL_ZOOM,
                                                 UI_MODE_STEM_EXPORT, 0};

/// @return Whether the arranger takes an audition pad's press under another root in the UI mode now.
[[nodiscard]] bool audition_press_taken() {
	return currentUIMode == UI_MODE_NONE || currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION;
}

/// @brief The audio input selector opened over the root for @p output's track, the rows of the root that do not show
///        it greyed (`AudioInputSelector`, which the arranger's learn arm opened).
/// @return Whether it opened.
bool open_audio_input_menu(::Output& output) {
	const std::optional<uint32_t> id = output.id();
	if (!id || output.type != OutputType::AUDIO) {
		return false;
	}
	namespace cm = deluge::ui::scenes::context_menu;
	deluge::ui::scenes::menu::MenuContext ctx{};
	ctx.ports = deluge::gui::shell_host::host_ports();
	ctx.model = &currentSong->project;
	ctx.is_audio_clip = true;
	ctx.addresses.track = deluge::project::TrackAddress{.output_id = *id};
	cm::context_menu_scene().open(ctx);
	cm::context_menu_scene().grey_rows(getRootUI()->getGreyedOutRowsNotRepresentingOutput(&output));
	return deluge::gui::shell_host::open_guest_scene(
	    {.kind = cm::kContextMenuSceneKind, .arg = std::to_underlying(cm::DescriptorId::AudioSource)});
}

/// @brief An audition pad of row @p y under MIDI learn: an instrument's input learns from the pad, an audio track's
///        press opens its input's choice instead.
void learn_audition_pad(int32_t y, int32_t velocity) {
	Output* const output = scene_row_output(static_cast<uint8_t>(y));
	if (output == nullptr) {
		return;
	}
	if (output->type != OutputType::AUDIO) {
		if (const std::optional<uint32_t> id = output->id()) {
			deluge::gui::ui::sharedMidiLearn().thing_pressed(
			    deluge::ui::scenes::services::LearnTarget::instrument_input(*id), velocity != 0);
		}
		return;
	}
	if (velocity != 0) {
		deluge::gui::ui::sharedMidiLearn().end();
		(void)open_audio_input_menu(*output);
	}
}

/// @return The track the scene holds by its audition pad, if any.
[[nodiscard]] std::optional<deluge::project::TrackId> held_track_now() {
	const auto& held = arranger_scene().held_track();
	return held ? std::optional{held->track} : std::nullopt;
}

/// @brief The scene's held track went from @p before to what it holds now, under another root that draws the
///        arranger's sidebar: the audition's mode is the UI's there, which the screen and MIDI follow read. A track
///        newly held shows its names on the screen while it lasts, drawn over the automation view's, which draws its
///        own again when the hold ends.
void held_track_changed(std::optional<deluge::project::TrackId> before) {
	const std::optional<deluge::project::TrackId> held = held_track_now();
	if (held && held != before) {
		currentUIMode = UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION;
		if (Output* const output = deluge::gui::shell_host::output_for(*held)) {
			deluge::outcome::raise(
			    deluge::outcome::OutcomeKind::OutputTypeBlink,
			    deluge::base::notify::BlinkOutcome{static_cast<uint8_t>(output->type), deluge::base::notify::kNoId});
			deluge::base::notify::raise(deluge::base::notify::Dirty::OutputChanged);
		}
	}
	else if (before && !held) {
		currentUIMode = UI_MODE_NONE;
		// The type LED the held track's name blinked goes out, and CROSS SCREEN shows the follow mode again.
		for (const IndicatorLED led : {IndicatorLED::SYNTH, IndicatorLED::KIT, IndicatorLED::MIDI, IndicatorLED::CV}) {
			indicator_leds::setLedState(led, false);
		}
		indicator_leds::setLedState(IndicatorLED::CROSS_SCREEN_EDIT,
		                            currentSong->persistentView.arrangerAutoScrollModeActive);
		if (automation_is(getRootUI())) {
			automation_redraw_screen(true);
		}
	}
}

/// @brief An audition pad of the arranger's taken by the scene while another root draws the sidebar: the buttons held
///        as the hardware holds them, X as that root's X hold (`UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON`), and
///        @p ui's sidebar drawn again.
ActionResult unhosted_audition_pad(int32_t y, int32_t velocity, UI* ui) {
	constexpr uint8_t x = kDisplayWidth + 1;
	if (y < 0 || y >= kDisplayHeight) {
		return ActionResult::DEALT_WITH;
	}
	if (getRootUI() == &arrangerView) {
		return arrangerView.padAction(x, y, velocity);
	}
	if (currentUIMode == UI_MODE_MIDI_LEARN) {
		learn_audition_pad(y, velocity);
		return ActionResult::DEALT_WITH;
	}
	// A press the arranger takes in none of the root's modes (an automation pad held, say) does nothing.
	if (velocity != 0 && !audition_press_taken()) {
		return ActionResult::DEALT_WITH;
	}
	auto& scene = arranger_scene();
	const std::optional<deluge::project::TrackId> held_before = held_track_now();
	scene.performance_x_button(isUIModeActive(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON));
	(void)deluge::gui::ui::shellRuntime().with_legacy_context(
	    [&](const auto& ctx) { return scene.performance_sidebar_pad(x, static_cast<uint8_t>(y), velocity != 0, ctx); });
	scene.performance_x_button(false);
	held_track_changed(held_before);
	uiNeedsRendering(ui, 0, 0xFFFFFFFF);
	return ActionResult::DEALT_WITH;
}

} // namespace

ActionResult arrangerAuditionPadUnder(int32_t y, int32_t velocity, UI* ui) {
	return unhosted_audition_pad(y, velocity, ui);
}

void arrangerRowAuditionModeFollows(bool held) {
	if (held) {
		currentUIMode = UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION;
	}
	else if (currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION) {
		currentUIMode = UI_MODE_NONE;
	}
}

bool arrangerRowAuditionModeHeld() {
	return currentUIMode == UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION;
}

std::optional<deluge::project::TrackId> arrangerHeldTrack() {
	return held_track_now();
}

void arrangerArmingModeFollows(bool arming) {
	// Only the automation view holds the mode: the arranger's root and the performance view over it read the view
	// from the arranger's scene. Its end clears the mode whatever the root, should it end as the view is left.
	if (arming && !automation_is(getRootUI())) {
		return;
	}
	if (arming && currentUIMode == UI_MODE_NONE) {
		currentUIMode = UI_MODE_VIEWING_RECORD_ARMING;
	}
	else if (!arming && currentUIMode == UI_MODE_VIEWING_RECORD_ARMING) {
		currentUIMode = UI_MODE_NONE;
	}
}

ActionResult ArrangerLegacyMembers::handleAuditionPadAction(int32_t y, int32_t velocity, UI* ui) {
	return unhosted_audition_pad(y, velocity, ui);
}

uint32_t ArrangerLegacyMembers::getMaxLength() {
	return arrangerMaxLength();
}

uint32_t ArrangerLegacyMembers::getMaxZoom() {
	return deluge::gui::shell_host::arrangement_rows().max_zoom();
}

void ArrangerLegacyMembers::graphics_routine_unhosted() {
	const int32_t scroll = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];
	// The follow steps only in the modes the arranger follows in there: an automation pad held stops it.
	graphics_routine_following(isUIModeWithinRange(kFollowUIModes.data()));
	// The follow moved the arrangement under the root drawing it, which draws its pads again.
	if (currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] != scroll
	    && !isUIModeActive(UI_MODE_HORIZONTAL_ZOOM)) {
		uiNeedsRendering(getCurrentUI(), 0xFFFFFFFF, 0);
	}
}

void ArrangerRootHooks::graphics_routine() {
	graphics_routine_following(true);
}

void ArrangerRootHooks::focus_regained() {
	arranger_focus_regained();
}

// The root view's constraint is vacuous where the scene is only declared; the scene is complete here.
static_assert(deluge::gui::ui::RootSceneMembers<deluge::ui::scenes::arranger::ArrangerScene>);

PLACE_SDRAM_BSS deluge::gui::ui::ShellRootView<deluge::ui::scenes::arranger::ArrangerScene, ArrangerLegacyMembers,
                                               ArrangerRootHooks>
    arrangerView{&arranger_scene, deluge::ui::scenes::arranger::kArrangerSceneKind,
	             deluge::gui::ui::RootViewTraits{.type = UIType::ARRANGER,
	                                             .knobs = UIModControllableContext::SONG,
	                                             .clip_minder = false,
	                                             .triplets = false}};

void arrangerFrameUnderAnotherRoot() {
	arrangerView.graphicsRoutine();
}

bool arrangerIs(UI* ui) {
	return ui == &arrangerView;
}

void arrangerOpenAsRoot() {
	changeRootUI(&arrangerView);
}

bool arrangerOnScreen() {
	RootUI* const root = getRootUI();
	return arrangerIs(root) || (automation_is(root) && automation_on_arranger_view())
	       || (root == &performanceView && currentSong != nullptr
	           && currentSong->persistentView.lastClipInstanceEnteredStartPos != -1);
}

bool arrangerShowsSongScreen(UI* ui) {
	return arrangerIs(ui) && (!arranger_scene().holding_instance_alone() || arranger_scene().entering_clip());
}

bool arrangerHoldingInstance() {
	return scene_holds_instance();
}

bool arrangerHoldingRow() {
	return scene_holds_instance() || arranger_scene().held_track().has_value();
}

Clip* arrangerClipForSelection() {
	if (arranger_scene().entering_clip()) {
		return nullptr;
	}
	const std::optional<deluge::project::ClipAddress> clip = arranger_scene().clip_for_selection();
	return clip ? currentSong->clipForId(clip->clip_id) : nullptr;
}

Output* arrangerHeldRowOutput() {
	const auto& scene = arranger_scene();
	if (scene_holds_instance()) {
		return scene_row_output(scene.held_instance()->y_pressed);
	}
	return scene.held_track() ? deluge::gui::shell_host::output_for(scene.held_track()->track) : nullptr;
}

std::optional<int32_t> arrangerPressedPos() {
	const std::optional<uint8_t> x = arranger_scene().pressed_x();
	if (!x || arranger_scene().entering_clip()) {
		return std::nullopt;
	}
	return arrangerColumnPos(*x);
}

int32_t arrangerLastInteractedArrangementPos() {
	return arranger_scene().last_interaction().arrangement_pos.value_or(-1);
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
	const bool on = currentSong->persistentView.arrangerAutoScrollModeActive;
	std::optional<int32_t> at;
	if (on && arrangement.hasPlaybackActive()) {
		at = pos.value_or(arrangement.getLivePos());
	}
	deluge::gui::shared_arrangement_follow().reassess(on, at, deluge::gui::shell_host::arrangement_rows().navigation());
}

void arrangerKeepPressFromActing() {
	arranger_scene().keep_press_from_acting();
}

void arrangerPlaybackStartedWithScroll(int32_t x_scroll) {
	deluge::gui::shared_arrangement_follow().playback_started(x_scroll);
}

void arrangerExitSubModeWithoutAction() {
	if (isUIModeActive(UI_MODE_STUTTERING)) {
		deluge::gui::shell_host::end_knobs_stutter();
	}
	arranger_scene().exit_sub_mode();
	if (isUIModeActive(UI_MODE_MIDI_LEARN)) {
		deluge::gui::ui::sharedMidiLearn().end();
	}
}

void arrangerRefreshRows(bool redraw) {
	arranger_scene().refresh_rows();
	if (redraw) {
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
	}
}

void arrangerScrollToTopLeft(int32_t y_scroll) {
	deluge::gui::shell_host::set_arrangement_navigation(0, currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT],
	                                                    y_scroll);
	arrangerRefreshRows(false);
}

void arrangerRefreshHeldRowModTarget() {
	arranger_scene().refresh_held_track_knobs();
}

void arrangerTracksChanged() {
	// The arranger's own root and the performance view hand the scene the change themselves.
	if (!automation_is(getRootUI()) || !automation_on_arranger_view()) {
		return;
	}
	const std::optional<deluge::project::TrackId> held_before = held_track_now();
	arranger_scene().on_model_changed({});
	held_track_changed(held_before);
	uiNeedsRendering(&automation_root_view(), 0, 0xFFFFFFFF);
}

bool arrangerInitiateXScroll(int32_t scroll) {
	return arranger_scene().slide_scroll_to(scroll);
}

void arrangerInitiateXZoom(int32_t zoom_magnitude, int32_t scroll, uint32_t zoom_before) {
	// Not under the pattern browser, which draws over the pads.
	arranger_scene().slide_zoom_to(scroll, zoom_before, !deluge::gui::ui::patternLoadOpen());
}

void arrangerHoldFromSession(Output& output, deluge::project::InstanceId instance, int32_t length, int32_t later_by,
                             uint8_t x, uint8_t y) {
	arranger_scene().take_held_instance(deluge::gui::shell_host::track_of(output), instance, x, y,
	                                    deluge::ui::scenes::bind::ArrangementPlacement{
	                                        .length = length,
	                                        .later_by = later_by,
	                                    });
}

bool arrangerTransitionToClip(Clip* entered, uint8_t x, uint8_t y, int32_t instance_start) {
	if (entered == nullptr) {
		// Its clip went before the way in could begin: the scene's hold, kept for the way in, ends.
		arranger_scene().clip_entry_refused();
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
		        : static_cast<int32_t>(deluge::base::numeric::trunc_div(
		                                   deluge::base::numeric::divide(into_clip, loop_length).remainder, screen)
		                               * screen);
	}

	const deluge::project::ClipAddress address{clip.id()};
	const deluge::gui::ClipView view = deluge::gui::clip_view(address);
	std::optional<deluge::ui::widgets::grid::WaveformTransition> waveform;
	if (view == deluge::gui::ClipView::AUDIO_CLIP) {
		waveform = deluge::ui::scenes::services::waveform_source(deluge::gui::shell_host::host_ports(),
		                                                         currentSong->project, address, y);
		if (!waveform) {
			currentUIMode = UI_MODE_NONE; // no sample: straight there
			changeRootUI(&audioClipView);
			return true;
		}
	}

	const deluge::gui::ClipTimeWindow window = deluge::gui::clip_time_window();
	const uint32_t arrangement_zoom = persistent.xZoom[NAVIGATION_ARRANGEMENT];
	// The repeat of the clip the pressed column falls in (16.16 squares).
	int64_t x_start_big = int64_t{arrangement_column(instance_start + window.start)} << 16;
	const int64_t clip_length_big = deluge::base::numeric::trunc_div(int64_t{loop_length} << 16, arrangement_zoom);
	if (clip_length_big != 0) {
		while (((x_start_big + clip_length_big) >> 16) <= x) {
			x_start_big += clip_length_big;
		}
	}
	using deluge::ui::scenes::services::ClipTransitionSpec;
	ClipTransitionSpec spec{.x_start_big = static_cast<int32_t>(x_start_big),
	                        .x_width_big = static_cast<int32_t>(
	                            deluge::base::numeric::trunc_div(window.end - window.start, arrangement_zoom) << 16),
	                        .y_origin_big = y << 16,
	                        .duration_ms = kClipCollapseSpeed};
	if (waveform) {
		// No fade after it: the audio clip view has no sidebar to fade in.
		spec.kind = ClipTransitionSpec::Kind::WaveformExplode;
		spec.waveform = *waveform;
		deluge::gui::play_clip_transition(spec, UI_MODE_EXPLODE_ANIMATION, {.root = &audioClipView});
	}
	else {
		const bool keyboard = view == deluge::gui::ClipView::KEYBOARD;
		spec.kind = ClipTransitionSpec::Kind::Explode;
		spec.source = deluge::gui::transition_source(view, address, deluge::gui::SourceUse::EXPLODE);
		// A clip view fades its sidebar in, unless its arrival zooms; the keyboard shows it as it arrives.
		spec.then_fade_ms =
		    !keyboard && !deluge::gui::clip_arrival_would_zoom() ? deluge::ui::scenes::services::kTransitionFadeMs : 0;
		deluge::gui::play_clip_transition(spec, UI_MODE_EXPLODE_ANIMATION,
		                                  {.root = deluge::gui::clip_view_root(view), .zooms = !keyboard});
	}
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_TRANSITION_TO_CLIP_VIEW);
	return true;
}

bool arrangerTransitionToArrangementEditor() {
	Clip* const clip = getCurrentClip();
	const deluge::project::ClipAddress address{clip->id()};
	const deluge::gui::ClipView view = deluge::gui::clip_view(address);
	const bool audio = view == deluge::gui::ClipView::AUDIO_CLIP;
	if (audio && getCurrentAudioClip()->sampleHolder.audioFile == nullptr) {
		changeRootUI(&arrangerView); // no sample: straight back
		return true;
	}

	Output& output = *clip->output;
	const deluge::model::InstanceList instances = deluge::model::instances_of(*currentSong, output);
	const std::optional<deluge::model::InstanceView> instance = deluge::gui::shell_host::instance_at(
	    output, instances.first_at_or_after(currentSong->persistentView.lastClipInstanceEnteredStartPos));
	if (!instance || instance->clip != clip) {
		return false;
	}

	// The instance's track on screen: the rows scrolled the least that shows it. The scroll is made once nothing
	// below can refuse the implode.
	auto& persistent = currentSong->persistentView;
	int32_t row = currentSong->getOutputIndex(&output) - persistent.arrangementYScroll;
	const int32_t scroll_by = row < 0 ? row : (row >= kDisplayHeight ? row - kDisplayHeight + 1 : 0);
	row -= scroll_by;

	// Of the instance's repeats, the one whose middle lies nearest the screen's middle (16.16 squares).
	const deluge::gui::ClipTimeWindow window = deluge::gui::clip_time_window();
	const int32_t loop_length = clip->loopLength();
	const uint32_t arrangement_zoom = persistent.xZoom[NAVIGATION_ARRANGEMENT];
	const int64_t clip_length_big = deluge::base::numeric::trunc_div(int64_t{loop_length} << 16, arrangement_zoom);
	constexpr int64_t kMiddleBig = int64_t{kDisplayWidth >> 1} << 16;
	int64_t x_start_big = int64_t{arrangement_column(instance->pos + window.start)} << 16;
	const int64_t extra_repeats = deluge::base::numeric::trunc_div(instance->length - 1, loop_length);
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

	using deluge::ui::scenes::services::ClipTransitionSpec;
	ClipTransitionSpec spec{.x_start_big = static_cast<int32_t>(x_start_big),
	                        .x_width_big = static_cast<int32_t>(
	                            deluge::base::numeric::trunc_div(window.end - window.start, arrangement_zoom) << 16),
	                        .y_origin_big = row << 16,
	                        .duration_ms = kClipCollapseSpeed,
	                        .then_fade_ms = deluge::ui::scenes::services::kTransitionFadeMs};
	if (audio) {
		const std::optional<deluge::ui::widgets::grid::WaveformTransition> waveform =
		    deluge::ui::scenes::services::waveform_source(deluge::gui::shell_host::host_ports(), currentSong->project,
			                                              address, row);
		if (!waveform) {
			return false;
		}
		spec.kind = ClipTransitionSpec::Kind::WaveformImplode;
		spec.waveform = *waveform;
	}
	else {
		spec.kind = ClipTransitionSpec::Kind::Implode;
		spec.source = deluge::gui::transition_source(view, address, deluge::gui::SourceUse::IMPLODE);
	}
	if (scroll_by != 0) {
		deluge::gui::shell_host::set_arrangement_navigation(persistent.xScroll[NAVIGATION_ARRANGEMENT],
		                                                    persistent.xZoom[NAVIGATION_ARRANGEMENT],
		                                                    persistent.arrangementYScroll + scroll_by);
	}
	deluge::gui::play_clip_transition(spec, UI_MODE_IMPLODE_ANIMATION,
	                                  {.root = &arrangerView, .no_fade_if_following = true});
	deluge::gui::shared_arrangement_follow().stop(); // judged again where the screen lands
	iterateAndCallSpecificDeviceHook(SpecificDeviceHook::HOOK_ON_TRANSITION_TO_ARRANGER_VIEW);
	return true;
}
