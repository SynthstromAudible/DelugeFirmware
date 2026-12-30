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
/// @brief `GlobalControls`. See `global_controls.h` for the interface, the chain argument, the
///        MIDI-learn boundary and the full list of what is deliberately not ported.

#include "ui/scenes/services/global_controls.h"
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "base/notify/outcome.h"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "project/clip_address.h"
#include "project/device_settings.h"
#include "project/features.h"
#include "project/setting_group.h"
#include "project/song.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/card_facts.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/device_actions.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/bind/ports/transport.h"
#include "ui/scenes/bind/ports/transport_actions.h"
#include "ui/scenes/bind/ports/ui_facts.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/bind/target.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/overlay/stem_export_scene.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/pad_timing_notices.h"
#include "ui/scenes/services/view_state.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/notices.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"

import std.compat;

namespace deluge::ui::scenes::services {

using deluge::l10n::String;
using deluge::ui::shell::Action;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::Result;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneKind;
using deluge::ui::shell::SurfaceRole;
using deluge::ui::shell::UiContext;
using deluge::ui::shell::UiEvent;

namespace {

/// @brief Make clip @p clip_id the song's sync-scaling clip (-1 for none): a SONG request to @p writes.
/// @param writes  The installed write sink, or null: nothing is written.
/// @param clip_id The clip's id, or -1 for none.
void write_sync_scaling(bind::WriteSink* writes, int32_t clip_id) {
	if (writes == nullptr) {
		return;
	}
	(void)writes->write({.target = {.kind = bind::Target::Kind::MODEL,
	                                .path = "syncScalingClip",
	                                .group = deluge::project::SettingGroupId::SONG},
	                     .menu_value = clip_id});
}

/// @brief One `l10n::String` as the `uint16_t` `Action::popup_string` carries, exactly as every
///        other scene in `src/ui/scenes` spells it.
/// @param s The string.
/// @return Its id.
constexpr uint16_t sid(String s) {
	return static_cast<uint16_t>(s);
}

/// The song's threshold-recording modes at the ends of their range, as `bind::AudioFacts::song_threshold_recording`
/// indexes them: off, then low, medium and high.
constexpr int32_t kThresholdOff = 0;
constexpr int32_t kThresholdHigh = 3;
constexpr deluge::ui::widgets::core::LedState kOff{deluge::ui::widgets::core::LedState::Kind::Off, 0, 0};
constexpr deluge::ui::widgets::core::LedState kOn{deluge::ui::widgets::core::LedState::Kind::On, 0, 0};

/// @brief `IndicatorLED`'s value for @p b, as the toolkit's opaque `LedId`.
///
/// `LedId` values are `ButtonId` values by the board profile's own contract
/// (`ui/shell/profiles/deluge.h`'s `kDelugeLedByButton`), so this is the whole of the mapping.
/// @param b The button whose LED to name.
/// @return The LED id.
constexpr deluge::ui::widgets::core::LedId led(ButtonId b) {
	return static_cast<deluge::ui::widgets::core::LedId>(b);
}

/// @brief The low battery's blink, toggling every this many ms: faster the lower @p mv is
///        (`origin/main:src/deluge/deluge.cpp`, `batteryLEDBlink`).
/// @param mv The battery's voltage in millivolts.
/// @return The toggle period, 60 to 500 ms.
constexpr uint16_t battery_blink_ms(int32_t mv) {
	return static_cast<uint16_t>(std::clamp<int32_t>((mv - 2630) * 3, 60, 500));
}

/// @brief Append a `displayPopup` to @p r -- the port of `display->displayPopup(...)`, which
///        `scenes-no-display` forbids spelling directly.
/// @param r The result to append to.
/// @param s The string to show.
void popup(Result& r, String s) {
	(void)r.actions.try_push_back(
	    Action{.kind = Action::Kind::Popup, .surface = SurfaceRole::Main, .popup_string = sid(s)});
}

} // namespace

// -- The single UI mode -------------------------------------------------------------------------

void GlobalControls::open_song_ui(SongOpen which) {
	const size_t i = static_cast<size_t>(which);
	if (i < static_cast<size_t>(SongOpen::Count)) {
		song_opens_[i]++;
	}
	bind::RootViews* const views = bind::port_of(ports_, &bind::Ports::root_views);
	if (views == nullptr) {
		return;
	}
	switch (which) {
	case SongOpen::SaveSong:
		views->open_song_saver();
		break;
	case SongOpen::LoadSong:
		views->open_song_loader();
		break;
	case SongOpen::ClearSong:
		views->open_clear_song();
		break;
	case SongOpen::Count:
		break;
	}
}

uint32_t GlobalControls::song_opens_total() const {
	uint32_t total = 0;
	for (const uint32_t n : song_opens_) {
		total += n;
	}
	return total;
}

GlobalControls::UiMode GlobalControls::effective_ui_mode() const {
	// Legacy has one `currentUIMode` (`origin/main:src/deluge/gui/ui/ui.h`); this reassembles it from its three owners.
	// `MidiLearn` first because that is the value `View::buttonAction`'s own arms test first, and
	// because `View::startMIDILearn` only enters the mode from `UI_MODE_NONE` or from
	// itself -- so a learn-active mode can never be one of the others.
	if (learn_.active()) {
		return UiMode::MidiLearn;
	}
	if (holding_save_) {
		return UiMode::HoldingSave;
	}
	if (holding_load_) {
		return UiMode::HoldingLoad;
	}
	if (const bind::Transport* t = bind::port_of(ports_, &bind::Ports::transport);
	    t != nullptr && t->count_in_active()) {
		return UiMode::RecordCountIn;
	}
	if (const bind::AudioFacts* audio = bind::port_of(ports_, &bind::Ports::audio);
	    audio != nullptr && audio->stem_export().value_or(bind::StemExportProgress{.running = false}).running) {
		return UiMode::StemExport;
	}
	switch (root_facts_of(stack_).mode) {
	case RootMode::None:
		return UiMode::None;
	case RootMode::Auditioning:
		return UiMode::Auditioning;
	case RootMode::Other:
		return UiMode::Other;
	}
	return UiMode::Other;
}

bool GlobalControls::clip_minder_current() const {
	return root_takes_input(stack_) && root_facts_of(stack_).clip_minder;
}

bool GlobalControls::song_loading() const {
	const bind::CardFacts* const card = bind::port_of(ports_, &bind::Ports::card);
	return card != nullptr && card->song_loading();
}

// -- `View::buttonAction` ----------------------------------------------------------------------------

bool GlobalControls::load_save_allowed(const UiContext& ctx) const {
	// `View::buttonAction`'s SAVE-arm guard and its identical twin in the LOAD arm. Note the guard wraps the WHOLE arm
	// body: when it fails, legacy does nothing at all and still falls through to `View::buttonAction`'s
	// closing `return ActionResult::DEALT_WITH`, so the caller reports handled either way.
	if (ctx.held.has(ButtonId::Synth) || ctx.held.has(ButtonId::Kit) || ctx.held.has(ButtonId::Midi)
	    || ctx.held.has(ButtonId::Cv)) {
		return false;
	}
	// KEYBOARD blocks it only in performance view.
	return !(root_facts_of(stack_).performance && ctx.held.has(ButtonId::Keyboard));
}

void GlobalControls::handle_save(bool on, const UiContext& ctx, Result& result) {
	if (!load_save_allowed(ctx)) {
		return;
	}
	if (on) {
		// Press down: only from a clean mode, and never with shift (which is the
		// SAVE-as-a-modifier gesture other UIs read).
		if (effective_ui_mode() == UiMode::None && !ctx.shift) {
			holding_save_ =
			    true; // `currentUIMode = UI_MODE_HOLDING_SAVE_BUTTON` (`origin/main:src/deluge/gui/ui/ui.h`)
			save_pressed_ms_ = ctx.now_ms;
			// `setLedState(IndicatorLED::SAVE, true)` (`origin/main:src/deluge/hid/led/indicator_leds.h`) -- `leds()`
			// recomputes it from `holding_save_`.
		}
		return;
	}

	// Press release.
	if (effective_ui_mode() != UiMode::HoldingSave) {
		// From `UI_MODE_NONE` the SAVE LED is turned off, which `leds()` already does
		// every tick. Nothing else happens.
		return;
	}
	holding_save_ = false; // `currentUIMode = UI_MODE_NONE` (`origin/main:src/deluge/gui/ui/ui.h`)
	if (static_cast<uint32_t>(ctx.now_ms - save_pressed_ms_) >= kShortPressMs) {
		// A long press just drops the LED, which `leds()` now does.
		return;
	}
	if (const bind::Transport* t = bind::port_of(ports_, &bind::Ports::transport);
	    t != nullptr && t->overdubs_pending()) {
		popup(result, String::STRING_FOR_CANT_SAVE_WHILE_OVERDUBS_PENDING);
		return;
	}
	// The save browser, which the host opens over the root (`openSongBrowser`).
	open_song_ui(SongOpen::SaveSong);
}

void GlobalControls::handle_load(bool on, const UiContext& ctx) {
	if (!load_save_allowed(ctx)) {
		return;
	}
	if (on) {
		// Press down.
		if (effective_ui_mode() != UiMode::None) {
			return;
		}
		if (ctx.shift) {
			// Main's `context_menu::clearSong`, which the host opens as the context menu scene's clear-song menu.
			open_song_ui(SongOpen::ClearSong);
			return;
		}
		holding_load_ = true; // `currentUIMode = UI_MODE_HOLDING_LOAD_BUTTON` (`origin/main:src/deluge/gui/ui/ui.h`)
		save_pressed_ms_ = ctx.now_ms; // Legacy really does reuse `timeSaveButtonPressed`
		// Sets the LOAD LED; `leds()` recomputes it from `holding_load_`.
		return;
	}

	// Press release.
	if (effective_ui_mode() != UiMode::HoldingLoad) {
		// From `UI_MODE_NONE` or `UI_MODE_AUDITIONING` the LOAD LED goes off, which
		// `leds()` already does. Note the asymmetry with SAVE, which lists only `UI_MODE_NONE`
		// -- legacy's, not a transcription slip.
		return;
	}
	holding_load_ = false;
	if (static_cast<uint32_t>(ctx.now_ms - save_pressed_ms_) >= kShortPressMs) {
		return; // LED off
	}
	// The song browser, which the host opens over the root (`openSongBrowser`).
	open_song_ui(SongOpen::LoadSong);
}

void GlobalControls::handle_sync_scaling(bool on, const UiContext& ctx, Result& result) {
	if (model_ == nullptr) {
		return;
	}
	if (bind::read_device<project::SyncScalingAction>(
	        bind::port_of(ports_, &bind::Ports::device),
	        project::device_path::feature(project::Feature::SYNC_SCALING_ACTION))
	    == project::SyncScalingAction::FILL) {
		// `main`'s arm first steps a held note's or an auditioned row's fill, which name the clip view: the
		// instrument clip scene takes those presses (`InstrumentClipScene::sync_scaling_fill`), so what reaches here
		// is the fill mode's, the menu's note editors included.
		if (bind::TransportActions* a = actions(); a != nullptr) {
			a->fill(on);
		}
		return;
	}

	if (!on || effective_ui_mode() != UiMode::None) {
		return;
	}

	// Legacy's `cant:` label, reached from here and from the arrangement-only and linear-recording refusals below.
	const auto refuse = [&result]() { popup(result, String::STRING_FOR_RECORDING_TO_ARRANGEMENT); };
	if (recording() == bind::TransportRecording::ARRANGEMENT) {
		refuse();
		return;
	}

	bind::WriteSink* const writes = bind::port_of(ports_, &bind::Ports::writes);
	if (!model_->settings.get()->sync_scaling.clip_id) {
		if (!clip_minder_current()) {
			// `indicateAlertOnLed(IndicatorLED::CLIP_VIEW)` (`origin/main:src/deluge/hid/led/indicator_leds.h`), which
			// is `blinkLed(led, 3, 1)`
			// (`origin/main:src/deluge/hid/led/indicator_leds.cpp`). Here that is a deadline `leds()` declares a fast
			// blink until; see `kAlertMs`.
			clip_view_alert_until_ms_ = ctx.now_ms + kAlertMs;
			return;
		}
		// The clip the view has open: legacy dereferences `getCurrentClip()` unguarded (a clip minder always
		// has one); with none, or no clip facts installed, nothing is done.
		const std::optional<project::ClipAddress> clip = services::view_state().current_view().clip;
		const bind::ClipFacts* const clips = bind::port_of(ports_, &bind::Ports::clips);
		if (!clip || clips == nullptr) {
			return;
		}
		if (clips->clip_arrangement_only(*clip)) {
			refuse();
			return;
		}
		if (clips->clip_recording_linearly(*clip)) {
			refuse();
			return;
		}
		// The setting's Edit re-derives the tick magnitude and re-syncs the internal ticks.
		write_sync_scaling(writes, static_cast<int32_t>(clip->clip_id));
	}
	else {
		write_sync_scaling(writes, -1);
	}

	// The write is an undo step. `setTimeBaseScaleLedState()` has no port: `leds()` recomputes it every tick.
}

void GlobalControls::handle_settings_menu(Result& result) {
	// Press only, and only from a clean mode.
	if (effective_ui_mode() != UiMode::None) {
		return;
	}
	if (recording() == bind::TransportRecording::ARRANGEMENT) {
		popup(result, String::STRING_FOR_RECORDING_TO_ARRANGEMENT);
		return;
	}
	if (model_ == nullptr) {
		return;
	}
	// `soundEditor.setup(); openUI(&soundEditor);`.
	//
	// `SoundEditor::setup`'s default `clip` argument is `nullptr` (`origin/main:src/deluge/gui/ui/sound_editor.h`), so
	// this call always takes the `else` in `SoundEditor::setup`, and both of that branch's
	// view tests are `&& !Buttons::isShiftButtonPressed()` (`origin/main:src/deluge/hid/buttons.h`) (the
	// performance-view and song-view ones) -- which is false here by construction, because this arm's own condition is
	// `b == SELECT_ENC && Buttons::isShiftButtonPressed()` (`origin/main:src/deluge/hid/buttons.h`)
	// (`View::buttonAction`). So the root is `settingsRootMenu` (its final `else`) whatever view is on screen, and
	// `context_for`'s two matching arguments are passed false for exactly that reason rather than because the view is
	// unknown here. The menu binds through the installed set, whose device port the settings root reads; with none
	// installed it reads every row's default.
	menu::MenuContext menu_ctx = menu::context_for(*model_, ports_, services::MenuView{}, /*source_index=*/0,
	                                               /*performance_view=*/false,
	                                               /*session_or_arranger_root=*/false,
	                                               /*session_view_root=*/false, /*kit_global_fx=*/false);
	// The greyout still follows the root view under the menu (`getGreyoutColsAndRows`).
	menu_ctx.root_greyout = root_facts_of(stack_).greyout;
	const std::span<const menu::Node* const> roots = menu::MenuScene::roots();
	const size_t i = static_cast<size_t>(menu::MenuContext::Root::Settings);
	if (i >= roots.size() || roots[i] == nullptr) {
		return;
	}
	menu_scene().open(*roots[i], menu_ctx);
	// `SoundEditor::setup` cancels whatever popup the display holds once it has found its item.
	deluge::base::notify::notice_kind(deluge::base::notify::Notice::Kind::CancelPopup);
	(void)result.actions.try_push_back(Action{.kind = Action::Kind::Push, .id = SceneId{.kind = SceneKind::FirstApp}});
}

GlobalControls::ViewArm GlobalControls::view_button_action(ButtonId button, bool on, const UiContext& ctx, Result& r) {
	const UiMode mode = effective_ui_mode();

	switch (button) {
	case ButtonId::TapTempo: { // the TAP_TEMPO arm of `View::buttonAction`
	                           // (`origin/main:src/deluge/gui/views/view.cpp`)
		if (mode == UiMode::MidiLearn) {
			// The learn branch is learn work end to end -- `deleteMidiCommandOnRelease`,
			// `endMidiLearnPressSession`, `learnedThing`. `MidiLearn`'s; see the class doc's
			// boundary note and `LearnMode`. Left unhandled deliberately -- but NOT passed to the
			// tail, because legacy's arm reaches the closing `DEALT_WITH` return and so suppresses it.
			return ViewArm::LearnOwns;
		}
		if ((mode == UiMode::None || mode == UiMode::RecordCountIn) && on) {
			bind::TransportActions* const a = actions();
			if (ctx.shift) {
				if (a != nullptr) {
					a->toggle_metronome();
				}
			}
			else if (mode == UiMode::None) {
				// Tap tempo, but not during a record count-in.
				const bool use_normal_tap_tempo_behaviour = !bind::read_device_flag(
				    bind::port_of(ports_, &bind::Ports::device),
				    project::device_path::feature(project::Feature::ALTERNATIVE_TAP_TEMPO_BEHAVIOUR));
				if (a != nullptr) {
					a->tap_tempo(use_normal_tap_tempo_behaviour);
				}
			}
		}
		return ViewArm::Handled;
	}

	case ButtonId::Learn:
		// `startMIDILearn`/`endMIDILearn` -- the mode itself, so all of it is `MidiLearn`'s. Legacy claims
		// LEARN unconditionally, so the tail is suppressed here too.
		return ViewArm::LearnOwns;

	case ButtonId::Play:
	case ButtonId::Record:
		if (mode == UiMode::MidiLearn) {
			// The PLAY and RECORD arms: under learn these two buttons ARE learn targets and
			// nothing else. `MidiLearn`'s. Unhandled -- and note that legacy's arms are guarded by
			// `&& currentUIMode == UI_MODE_MIDI_LEARN` (`origin/main:src/deluge/gui/ui/ui.h`), so outside learn the
			// chain falls to the final `NOT_DEALT_WITH` return and
			// `Buttons::buttonAction` (`origin/main:src/deluge/hid/buttons.h`)'s tail runs. That is the `break` below.
			return ViewArm::LearnOwns;
		}
		break; // not a `View::buttonAction` arm outside learn -- the tail has them

	case ButtonId::Save:
		handle_save(on, ctx, r);
		return ViewArm::Handled; // Reached whether or not the four-button guard ran the body

	case ButtonId::Load:
		handle_load(on, ctx);
		return ViewArm::Handled;

	case ButtonId::SyncScaling:
		handle_sync_scaling(on, ctx, r);
		return ViewArm::Handled;

	case ButtonId::Back:
		if (on) {
			// The BACK arm's undo, or redo with shift. The reversion runs inside this call, so nothing is read after
			// it.
			if (const bind::Transport* t = bind::port_of(ports_, &bind::Ports::transport);
			    t != nullptr && t->undo_allowed()) {
				if (bind::TransportActions* const a = actions(); a != nullptr) {
					a->undo(ctx.shift);
				}
			}
		}
		return ViewArm::Handled; // BACK is dealt with by `View` on press AND on release

	case ButtonId::SelectEnc:
		if (!ctx.shift) {
			// The SELECT_ENC arm's shift conjunct fails, so the whole chain falls to the final
			// `NOT_DEALT_WITH`. The tail has no SELECT_ENC arm, so nothing happens there either.
			return ViewArm::NotAnArm;
		}
		if (on) {
			handle_settings_menu(r);
		}
		return ViewArm::Handled;

	default:
		break;
	}
	return ViewArm::NotAnArm; // `return ActionResult::NOT_DEALT_WITH`
}

// -- `Buttons::buttonAction`'s tail (`origin/main:src/deluge/hid/buttons.cpp`) ----------------------------------

Result GlobalControls::tail_button_action(ButtonId button, bool on, const UiContext& ctx) {
	Result r;

	switch (button) {
	case ButtonId::Play: { // `Buttons::buttonAction` (`origin/main:src/deluge/hid/buttons.cpp`)
		if (!on) {
			r.handled = true; // the arm is `if (on)`-only, and the tail always ends `dealtWith`
			return r;
		}
		const bool record_held = ctx.held.has(ButtonId::Record);
		// Legacy's PLAY arm asks whether the foreground recorder has a source, the same storage the recorder reads (see
		// `ui/scenes/recorder/recorder_scene.h`).
		const bind::ForegroundRecording source = foreground();
		const bool output_recording =
		    source == bind::ForegroundRecording::EXTERNAL || source == bind::ForegroundRecording::INTERNAL;
		bind::TransportActions* const a = actions();
		if (output_recording && record_held) {
			// Stop output-recording at end of loop.
			const bind::Transport* const t = bind::port_of(ports_, &bind::Ports::transport);
			if (!lowering_.press_used_up(ButtonId::Record) && t != nullptr && t->clocks_active() && a != nullptr) {
				a->stop_output_recording_at_loop_end();
			}
		}
		else {
			if (a != nullptr) {
				a->play();
			}
			// Read after the press: it reads whether the press started playback.
			if (record_held && playing() && !lowering_.press_used_up(ButtonId::Record)) {
				// Begin output-recording simultaneously with playback.
				if (a != nullptr) {
					a->begin_output_recording();
				}
			}
		}
		// `recordButtonPressUsedUp = true` sits INSIDE `if (on)` and OUTSIDE the if/else above (by the braces of
		// `Buttons::buttonAction`'s PLAY arm in `origin/main:src/deluge/hid/buttons.cpp`). The bit belongs to the
		// button whose *release* it suppresses, which is RECORD, not PLAY -- exactly as
		// `InputLowering::mark_press_used_up`'s own note says.
		lowering_.mark_press_used_up(ButtonId::Record);
		r.handled = true;
		return r;
	}

	case ButtonId::Shift:
		// `commandToggleShift(on)` is already `InputLowering::toggle_shift`
		// (`ui/shell/input_lowering.cpp`), which `on_button` calls *before* this event was
		// ever emitted. Reported handled because legacy's tail deals with it; nothing to do.
		r.handled = true;
		return r;

	case ButtonId::Record: // `Buttons::buttonAction` (`origin/main:src/deluge/hid/buttons.h`)'s RECORD arm
		if (on) {
			// The press is the tail's: its release may toggle recording. A press a scene takes never reaches here.
			record_press_ms_ = lowering_.last_press_ms(ButtonId::Record);
			// `timeRecordButtonPressed = AudioEngine::audioSampleTimer` and `recordButtonPressUsedUp = false` are both
			// already done by `InputLowering::on_button`, which stamps the press clock and clears the used-up bit for
			// every button on its own press.
			if (foreground() == bind::ForegroundRecording::NONE) {
				if (ctx.shift) {
					if (bind::TransportActions* const a = actions(); a != nullptr) {
						a->begin_output_recording();
					}
					lowering_.mark_press_used_up(ButtonId::Record);
				}
			}
		}
		else {
			// The threshold readout up: the release takes it down and does nothing else.
			if (base::notify::popup_up(threshold_readout_)) {
				base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
				r.handled = true;
				return r;
			}
			// Only the release of a press the tail took toggles: the sample browser's RECORD and the recorder's stop
			// take their press, and their release must not arm or disarm recording.
			const bool own_press =
			    record_press_ms_.has_value() && record_press_ms_ == lowering_.last_press_ms(ButtonId::Record);
			if (own_press && !lowering_.press_used_up(ButtonId::Record)
			    && lowering_.was_short_press(ButtonId::Record, ctx.now_ms)) {
				const bind::AudioFacts* const audio = bind::port_of(ports_, &bind::Ports::audio);
				bind::TransportActions* const a = actions();
				if (audio != nullptr && audio->resampling()) {
					if (a != nullptr) {
						a->end_recording_soon();
					}
				}
				else if (const bind::Transport* t = bind::port_of(ports_, &bind::Ports::transport);
				         a != nullptr && (t == nullptr || t->record_allowed())) {
					a->record();
				}
			}
		}
		r.handled = true;
		return r;

	case ButtonId::TempoEnc:
		if (on) {
			bind::TransportActions* const a = actions();
			if (ctx.shift) {
				if (a != nullptr) {
					a->clear_tempo_automation();
					base::notify::notice_string(std::to_underlying(l10n::String::STRING_FOR_AUTOMATION_CLEARED));
				}
			}
			else if (ctx.held.has(ButtonId::TapTempo)) {
				if (a != nullptr) {
					a->show_swing_interval();
				}
			}
			else if (a != nullptr && !song_loading()
			         && !(root_takes_input(stack_) && root_facts_of(stack_).song_or_arranger)) {
				// No tempo popup over the session or the arranger, which show the tempo themselves, nor while a song
				// loads.
				a->show_tempo();
			}
		}
		r.handled = true;
		return r;

	case ButtonId::ModEnc0:
	case ButtonId::ModEnc1:
		// `getCurrentUI()->modEncoderButtonAction(n, on)` (`origin/main:src/deluge/gui/ui/ui.h`). These never reach
		// this service: `Router::route`'s `is_mod_or_gold` sends them to `services.mod_knobs` one step earlier
		// (`ui/shell/router.cpp`), which is where `View::modEncoderButtonAction`
		// (`origin/main:src/deluge/gui/views/view.cpp`) is ported. Listed so the tail's arm census is complete.
		return r;

	default:
		break;
	}
	// `dealtWith:` -- every button reaches it, but only the arms above do anything, and a
	// button nothing claimed is more useful reported unhandled here (`Router::dropped_events`).
	return r;
}

Result GlobalControls::handed_down_button(const UiEvent& event, const UiContext& ctx) {
	if (event.kind != UiEvent::Kind::Button) {
		return {};
	}
	Result r;
	if (view_button_action(event.button, event.on, ctx, r) == ViewArm::Handled) {
		r.handled = true;
	}
	return r;
}

Result GlobalControls::tempo_turn(const UiEvent& event, const UiContext& ctx) {
	Result r;
	r.handled = true;
	bind::TransportActions* const a = actions();
	if (a == nullptr) {
		return r;
	}
	if (ctx.held.has(ButtonId::TapTempo)) {
		a->turn_swing_interval(event.delta);
		return r;
	}
	const auto one = static_cast<int8_t>(std::clamp<int8_t>(event.delta, -1, 1));
	if (ctx.held.has(ButtonId::XEnc)) {
		a->nudge_clock(one);
	}
	else if (ctx.shift) {
		a->turn_swing_amount(one);
	}
	else if (ctx.held.has(ButtonId::Learn)) {
		a->edit_clock_out_scale(one);
	}
	else {
		// Fine Tempo Knob on: the encoder's push turns coarse; off: the push turns fine.
		const bool feature = bind::read_device_flag(bind::port_of(ports_, &bind::Ports::device),
		                                            project::device_path::feature(project::Feature::FINE_TEMPO_KNOB));
		const bool pushed = ctx.held.has(ButtonId::TempoEnc);
		a->turn_tempo(one, feature == pushed ? bind::TempoStep::Coarse : bind::TempoStep::Fine,
		              root_takes_input(stack_) && root_facts_of(stack_).song_screen);
	}
	return r;
}

void GlobalControls::threshold_turn(int32_t delta) {
	const bind::AudioFacts* const audio = bind::port_of(ports_, &bind::Ports::audio);
	if (audio == nullptr) {
		return;
	}
	int32_t mode = audio->song_threshold_recording();
	// A turn edits the mode only while it is on show.
	if (base::notify::popup_up(threshold_readout_)) {
		mode = std::clamp(mode + delta, kThresholdOff, kThresholdHigh);
		if (bind::WriteSink* const writes = bind::port_of(ports_, &bind::Ports::writes); writes != nullptr) {
			writes->set_song_threshold_recording(mode);
		}
	}
	static constexpr std::array kModeNames{String::STRING_FOR_DISABLED, String::STRING_FOR_LOW,
	                                       String::STRING_FOR_MEDIUM, String::STRING_FOR_HIGH};
	std::array<char, 40> text{};
	std::string_view shown = "Threshold: ";
	auto out = std::ranges::copy(shown, text.begin()).out;
	if (mode >= kThresholdOff && mode <= kThresholdHigh) {
		const std::string_view name = deluge::l10n::get(kModeNames[static_cast<size_t>(mode)]);
		out = std::ranges::copy(name.substr(0, static_cast<size_t>(text.end() - out)), out).out;
	}
	threshold_readout_ =
	    base::notify::notice_popup(std::string_view{text.begin(), out}, shell::kPopupTypeThresholdRecordingMode, true);
}

GlobalControls::PreArm GlobalControls::pre_arm(const UiEvent& event, [[maybe_unused]] const UiContext& ctx) {
	return {.cancel_popup = event.kind == UiEvent::Kind::Button && event.button == ButtonId::AffectEntire && event.on};
}

void GlobalControls::on_outcome(const base::notify::Outcome& outcome) {
	if (outcome.kind != base::notify::OutcomeKind::UsbHostChanged) {
		return;
	}
	const auto* const usb = base::notify::payload_of<base::notify::UsbHostOutcome>(outcome);
	if (usb == nullptr) {
		return;
	}
	// Main's USB host lines (`origin/main:src/deluge/io/midi/midi_device_manager.cpp`), on the console.
	String text = String::STRING_FOR_USB_HUB_ATTACHED;
	switch (usb->event) {
	case base::notify::UsbHostEvent::HubAttached:
		text = String::STRING_FOR_USB_HUB_ATTACHED;
		break;
	case base::notify::UsbHostEvent::DeviceDetached:
		text = String::STRING_FOR_USB_DEVICE_DETACHED;
		break;
	case base::notify::UsbHostEvent::DeviceNotRecognized:
		text = String::STRING_FOR_USB_DEVICE_NOT_RECOGNIZED;
		break;
	case base::notify::UsbHostEvent::DevicesMax:
		text = String::STRING_FOR_USB_DEVICES_MAX;
		break;
	}
	base::notify::notice_string(static_cast<uint16_t>(std::to_underlying(text)), base::notify::Notice::Kind::Console);
}

Result GlobalControls::handle(const UiEvent& event, const UiContext& ctx) {
	if (event.kind == UiEvent::Kind::Encoder && event.encoder == widgets::core::EncoderRole::Tempo) {
		return tempo_turn(event, ctx);
	}
	// Turns main's encoder task takes ahead of the current UI (`origin/main:src/deluge/hid/encoder_input.cpp`): select
	// with CLIP held steps the pads' refresh time, with RECORD held the threshold readout; vertical with SHIFT and
	// LEARN held steps the pads' dimmer.
	if (event.kind == UiEvent::Kind::Encoder) {
		bind::DeviceActions* const device = bind::port_of(ports_, &bind::Ports::device_actions);
		const bool select = event.encoder == widgets::core::EncoderRole::Select;
		Result r;
		r.handled = true;
		if (select && ctx.held.has(ButtonId::Clip)) {
			if (device != nullptr) {
				if (const std::optional<int32_t> ms = device->step_pad_refresh_time(event.delta)) {
					show_pad_refresh_time(*ms);
				}
			}
			return r;
		}
		if (select && ctx.held.has(ButtonId::Record)) {
			threshold_turn(event.delta);
			return r;
		}
		if (event.encoder == widgets::core::EncoderRole::Vertical && ctx.shift && ctx.held.has(ButtonId::Learn)) {
			if (device != nullptr) {
				show_pad_brightness(device->step_pad_dimmer(event.delta));
			}
			return r;
		}
	}
	if (event.kind != UiEvent::Kind::Button && event.kind != UiEvent::Kind::EncoderButton) {
		return {};
	}

	// `View::buttonAction` first, because `Buttons::buttonAction` (`origin/main:src/deluge/hid/buttons.h`) calls it
	// first (at `origin/main:src/deluge/hid/buttons.cpp`) and skips the tail when it dealt with the event.
	//
	// **Gated on the input-taking scene being a ROOT scene**, because `View::buttonAction` is the
	// root view's fallback and only the root view's -- see `Scene::is_root`'s doc for the two-line
	// proof (in `main`, `grep "public RootUI"` finds exactly `TimelineView` and `KeyboardScreen`, and both
	// forward). A non-root current UI returns `NOT_DEALT_WITH` from its own `buttonAction` and
	// legacy goes straight to the tail, which is what `ViewArm::NotAnArm` means here. The tail
	// itself is deliberately **not** gated: `Buttons::buttonAction` (`origin/main:src/deluge/hid/buttons.cpp`) runs it
	// for any current UI
	// that declined, root or not.
	Result r;
	const ViewArm arm =
	    stack_.input_top().is_root() ? view_button_action(event.button, event.on, ctx, r) : ViewArm::NotAnArm;
	switch (arm) {
	case ViewArm::Handled:
		r.handled = true;
		return r;
	case ViewArm::LearnOwns:
		// Legacy's arm returned `DEALT_WITH`, so the tail is skipped -- but the work is
		// `MidiLearn`'s and this service did none of it, so the event is reported **unhandled**
		// and continues down the chain. `services::MidiLearn` is routed one step further on
		// (`ui/shell/router.cpp`'s `run_chain`, which ends
		// `global_controls` -> `midi_learn` -> drop) and claims exactly these four buttons, so
		// what this returns is a hand-off, not a drop. See the class doc's @warning.
		return Result::unhandled();
	case ViewArm::NotAnArm:
		break;
	}
	return tail_button_action(event.button, event.on, ctx);
}

// -- The installed ports ---------------------------------------------------------------------------

bool GlobalControls::playing() const {
	const bind::Transport* const t = bind::port_of(ports_, &bind::Ports::transport);
	return t != nullptr && t->playing();
}

bind::TransportRecording GlobalControls::recording() const {
	const bind::Transport* const t = bind::port_of(ports_, &bind::Ports::transport);
	return t != nullptr ? t->recording() : bind::TransportRecording::OFF;
}

bind::ForegroundRecording GlobalControls::foreground() const {
	const bind::AudioFacts* const audio = bind::port_of(ports_, &bind::Ports::audio);
	return audio != nullptr ? audio->foreground_recording() : bind::ForegroundRecording::NONE;
}

bind::TransportActions* GlobalControls::actions() const {
	return bind::port_of(ports_, &bind::Ports::transport_actions);
}

// -- Global commands by MIDI -------------------------------------------------------------------------

void GlobalControls::midi_command(project::GlobalCommand command, bool on, int32_t note, uint32_t now_ms) {
	using project::GlobalCommand;
	// SHIFT is the shell's own too: what the scenes read as held is this lowering's, not legacy's.
	if (command == GlobalCommand::SHIFT) {
		lowering_.toggle_shift(on, now_ms);
		return;
	}
	bind::TransportActions* const a = actions();
	if (a == nullptr) {
		return;
	}
	// The momentary commands act on both edges, whatever the screen shows.
	if (command == GlobalCommand::TRANSPOSE) {
		a->transpose(on, note);
		return;
	}
	if (command == GlobalCommand::FILL) {
		a->fill(on);
		return;
	}
	if (!on) {
		return;
	}
	const bind::Transport* const t = bind::port_of(ports_, &bind::Ports::transport);
	switch (command) {
	case GlobalCommand::PLAYBACK_RESTART:
		a->restart_playback();
		break;
	case GlobalCommand::PLAY:
		a->play_by_midi();
		break;
	case GlobalCommand::NEXT_SONG:
		a->next_song();
		break;
	case GlobalCommand::RECORD:
		if (t == nullptr || t->record_allowed()) {
			a->record();
		}
		break;
	case GlobalCommand::LOOP:
	case GlobalCommand::LOOP_CONTINUOUS_LAYERING:
		if (t == nullptr || t->loop_allowed()) {
			a->loop(command == GlobalCommand::LOOP_CONTINUOUS_LAYERING);
		}
		break;
	case GlobalCommand::UNDO:
	case GlobalCommand::REDO:
		if (t == nullptr || t->undo_allowed()) {
			a->request_reversion(command == GlobalCommand::REDO);
		}
		break;
	case GlobalCommand::TAP:
		// Always the normal tap, as the SHIFT-held metronome and the alternative setting are the button's.
		if (t != nullptr && t->midi_tap_allowed()) {
			a->tap_tempo(true);
		}
		break;
	default:
		break;
	}
}

// -- LEDs ----------------------------------------------------------------------------------------

void GlobalControls::leds(deluge::ui::widgets::core::LedFrame& frame) {
	// `PlaybackHandler::setLedStates` (`playback/playback_handler.cpp`).
	(void)frame.set(led(ButtonId::Play), playing() ? kOn : kOff);

	// SHIFT lights while it is held, where the Light Shift feature asks for it (`main`'s button handler lit it).
	if (bind::read_device_flag(bind::port_of(ports_, &bind::Ports::device),
	                           project::device_path::feature(project::Feature::LIGHT_SHIFT_LED))) {
		(void)frame.set(led(ButtonId::Shift), lowering_.shift() ? kOn : kOff);
	}

	// RECORD blinks fast while the device's own output is recorded (`origin/main:src/deluge/gui/ui/audio_recorder.cpp`:
	// `beginOutputRecording` blinks it) and while the arrangement records (`blinkLed(RECORD, 255, 1)` as it arms),
	// starting lit as each `blinkLed` does; otherwise it shows the record mode (`PlaybackHandler::setLedStates`).
	// Main's recorder, settling under an arrangement recording, set the LED to the record mode and so put it out while
	// the arrangement still recorded; here it blinks until the arrangement recording ends.
	const bind::TransportRecording mode = recording();
	const bool fast_record =
	    foreground() == bind::ForegroundRecording::INTERNAL || mode == bind::TransportRecording::ARRANGEMENT;
	if (fast_record) {
		if (!last_fast_record_) {
			frame.restart(deluge::ui::widgets::core::BlinkRate::Fast);
		}
		(void)frame.set(led(ButtonId::Record),
		                deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Fast));
	}
	else {
		(void)frame.set(led(ButtonId::Record), mode == bind::TransportRecording::NORMAL ? kOn : kOff);
	}
	last_fast_record_ = fast_record;
	// The battery LED: blinking while low, lit on battery, out when charged.
	if (const bind::UiFacts* const ui = bind::port_of(ports_, &bind::Ports::ui); ui != nullptr) {
		const auto battery = static_cast<deluge::ui::widgets::core::LedId>(deluge::ui::shell::SignalLed::Battery);
		switch (ui->battery_level()) {
		case bind::BatteryLevel::Low:
			(void)frame.set(battery, deluge::ui::widgets::core::LedState{
			                             .kind = deluge::ui::widgets::core::LedState::Kind::Blink,
			                             .period_ms = battery_blink_ms(ui->battery_millivolts()),
			                             .until_ms = 0,
			                         });
			break;
		case bind::BatteryLevel::Ok:
			(void)frame.set(battery, kOn);
			break;
		case bind::BatteryLevel::Charged:
			(void)frame.set(battery, kOff);
			break;
		}
	}
	// The tail's `deluge_signal_write(DELUGE_SIGNAL_SYNC_LED, ...)` has no `LedId`; see the
	// class doc.
	const bind::Transport* const t = bind::port_of(ports_, &bind::Ports::transport);
	// A tap blinks the LED fast until its run of taps ends, then the metronome's state shows again
	// (`origin/main:src/deluge/playback/playback_handler.cpp`, `tapTempoButtonPress` and its switch-off).
	const uint16_t tap_presses = t != nullptr ? t->tap_presses() : uint16_t{0};
	if (tap_presses != 0) {
		if (tap_presses != last_tap_presses_) {
			frame.restart(deluge::ui::widgets::core::BlinkRate::Fast);
		}
		(void)frame.set(led(ButtonId::TapTempo),
		                deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Fast));
	}
	else {
		(void)frame.set(led(ButtonId::TapTempo), t != nullptr && t->metronome_on() ? kOn : kOff);
	}
	last_tap_presses_ = tap_presses;

	// `View::setTimeBaseScaleLedState`, which is the whole of
	// `View::setLedStates`.
	const auto alerting = [this](const std::optional<uint32_t>& until) {
		return until.has_value() && static_cast<int32_t>(now_ms_ - *until) < 0;
	};
	if (alerting(sync_scaling_alert_until_ms_)) {
		// `indicateAlertOnLed(IndicatorLED::SYNC_SCALING)` when the sync-scaling clip refuses an edit, over the state
		// the LED shows otherwise; see the CLIP alert below.
		(void)frame.set(led(ButtonId::SyncScaling),
		                deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Fast));
	}
	else if (fill_held_on_button()) {
		// `Song::changeFillMode` in `origin/main:src/deluge/model/song/song.cpp` sets the LED to the fill state when
		// the button's action is fill, over whatever the view showed.
		(void)frame.set(led(ButtonId::SyncScaling), kOn);
	}
	else if (blinking_sync_scaling()) {
		// `indicator_leds::blinkLed(IndicatorLED::SYNC_SCALING)` (`origin/main:src/deluge/hid/led/indicator_leds.h`) --
		// the defaults are `numBlinks` 255 (forever) on the normal blink every `blinkingType` 0 LED shares.
		//
		// A sync-scaling clip must exist: legacy's `getCurrentClip() == getSyncScalingClip()` is also true when both
		// are null, which the device never reaches (a clip minder always has a clip).
		(void)frame.set(led(ButtonId::SyncScaling),
		                deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Normal));
	}
	else {
		(void)frame.set(led(ButtonId::SyncScaling),
		                model_ != nullptr && model_->settings.get()->sync_scaling.clip_id ? kOn : kOff);
	}

	// `View::buttonAction`'s own two LEDs: SAVE on while held, off otherwise
	// (set when the hold starts, cleared on release); LOAD the same.
	(void)frame.set(led(ButtonId::Save), holding_save_ ? kOn : kOff);
	(void)frame.set(led(ButtonId::Load), holding_load_ ? kOn : kOff);

	// A running stem export blinks BACK, the way out of it, until it ends
	// (`origin/main:src/deluge/processing/stem_export/stem_export.cpp` blinks it from the start to the cancel or
	// finish).
	if (const bind::AudioFacts* const audio = bind::port_of(ports_, &bind::Ports::audio);
	    audio != nullptr && audio->stem_export().value_or(bind::StemExportProgress{.running = false}).running) {
		(void)frame.set(led(ButtonId::Back),
		                deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Normal));
	}

	// `indicator_leds::indicateAlertOnLed(IndicatorLED::CLIP_VIEW)` (`origin/main:src/deluge/hid/led/indicator_leds.h`)
	// (`View::buttonAction`) = `blinkLed(led, 3, 1)` (`origin/main:src/deluge/hid/led/indicator_leds.cpp`): FIVE
	// half-periods of `kFastFlashTime` -- see `kAlertMs`, and the spec pins it against legacy's own countdown --
	// then `setLedState(led, returnToState)`, the state the LED had when the alert began.
	// Declared only while alerting: then the LED shows whatever the scenes beneath declare (lit over a clip view).
	if (alerting(clip_view_alert_until_ms_)) {
		(void)frame.set(led(ButtonId::Clip),
		                deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Fast));
	}
	if (alerting(play_alert_until_ms_)) {
		(void)frame.set(led(ButtonId::Play),
		                deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Fast));
	}
	if (alerting(session_alert_until_ms_)) {
		(void)frame.set(led(ButtonId::Session),
		                deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Fast));
	}
}

// -- Time ------------------------------------------------------------------------------------------

void GlobalControls::flash_play_enable(uint32_t now_ms) {
	// Scrolling and redrawing must not postpone a step already scheduled.
	if (!clip_arm_flash_deadline_ms_.has_value()) {
		clip_arm_flash_deadline_ms_ = now_ms + kClipArmFlashMs;
	}
}

void GlobalControls::flash_play_disable() {
	clip_arm_flash_on_ = false;
	clip_arm_flash_deadline_ms_.reset();
}

bool GlobalControls::any_clip_armed() const {
	return ports_ != nullptr && ports_->session != nullptr && ports_->session->any_armed();
}

void GlobalControls::on_model_changed(const deluge::base::notify::DirtySet& dirty) {
	if (dirty.has(deluge::base::notify::Dirty::ClipArming)) {
		arming_changed_ = true;
	}
	if (dirty.has(deluge::base::notify::Dirty::CountIn)) {
		count_in_changed_ = true;
	}
	if (dirty.has(deluge::base::notify::Dirty::StemExportFinished)) {
		done_stem_export_ = true;
	}
}

void GlobalControls::show_count_in() {
	if (ports_ == nullptr || ports_->transport == nullptr) {
		return;
	}
	const int32_t count_in = ports_->transport->count_in_visual();
	if (count_in == shown_count_in_) {
		return;
	}
	// The count-in's beats left as a persistent popup over whatever screen is up, as main's `PlaybackHandler` showed
	// them (`origin/main:src/deluge/playback/playback_handler.cpp`); none left cancels it.
	if (count_in > 0) {
		std::array<char, 12> digits{};
		const auto [end, ec] = std::to_chars(digits.data(), digits.data() + digits.size(), count_in);
		(void)ec;
		(void)deluge::base::notify::notice_popup(std::string_view{digits.data(), end}, 0, true);
	}
	else {
		deluge::base::notify::notice_kind(deluge::base::notify::Notice::Kind::CancelPopup);
	}
	shown_count_in_ = count_in;
}

void GlobalControls::tick(uint32_t now_ms, uint32_t /*dt_ms*/) {
	now_ms_ = now_ms;

	if (arming_changed_) {
		arming_changed_ = false;
		if (any_clip_armed()) {
			flash_play_enable(now_ms);
		}
		else {
			flash_play_disable();
		}
	}
	if (clip_arm_flash_deadline_ms_.has_value() && static_cast<int32_t>(now_ms - *clip_arm_flash_deadline_ms_) >= 0) {
		clip_arm_flash_on_ = !clip_arm_flash_on_;
		clip_arm_flash_deadline_ms_.reset();
		// While a clip is armed the flash goes on; after the last one, one more step brings the phase back off.
		if (clip_arm_flash_on_ || any_clip_armed()) {
			flash_play_enable(now_ms);
		}
	}

	// A named drum's MIDI or CV flash, which the clip screens declare.
	if (ports_ != nullptr && ports_->note_session != nullptr) {
		ports_->note_session->drum_alert().tick(now_ms);
	}

	for (std::optional<uint32_t>* until :
	     {&clip_view_alert_until_ms_, &play_alert_until_ms_, &session_alert_until_ms_, &sync_scaling_alert_until_ms_}) {
		if (until->has_value() && static_cast<int32_t>(now_ms - **until) >= 0) {
			until->reset();
		}
	}
	if (std::exchange(play_alert_requested_, false) && !play_alert_until_ms_.has_value()) {
		alert_play(now_ms);
	}
	if (std::exchange(sync_scaling_alert_requested_, false)) {
		sync_scaling_alert_until_ms_ = now_ms + kAlertMs;
	}
	if (std::exchange(count_in_changed_, false)) {
		show_count_in();
	}
	show_stem_export();
}

void GlobalControls::show_stem_export() {
	const bind::AudioFacts* const audio = bind::port_of(ports_, &bind::Ports::audio);
	const bool exporting = audio != nullptr && audio->stem_export().has_value();
	const bool stacked = std::ranges::any_of(stack_.scenes(), [](const deluge::ui::shell::Scene* scene) {
		return scene->kind() == overlay::kStemExportSceneKind;
	});
	if (exporting && !stacked && stack_.input_top().is_root()) {
		(void)stack_.push(SceneId{.kind = overlay::kStemExportSceneKind});
	}
	else if (!exporting && stacked) {
		(void)stack_.remove(overlay::kStemExportSceneKind);
	}
}

std::optional<uint32_t> GlobalControls::next_timer() const {
	std::optional<uint32_t> next;
	const auto consider = [&next](uint32_t in) {
		if (!next.has_value() || in < *next) {
			next = in;
		}
	};
	const auto consider_deadline = [&](const std::optional<uint32_t>& deadline) {
		if (!deadline.has_value()) {
			return;
		}
		const int32_t remaining = static_cast<int32_t>(*deadline - now_ms_);
		consider(remaining > 0 ? static_cast<uint32_t>(remaining) : 0);
	};
	consider_deadline(clip_arm_flash_deadline_ms_);
	consider_deadline(clip_view_alert_until_ms_);
	consider_deadline(play_alert_until_ms_);
	consider_deadline(session_alert_until_ms_);
	if (ports_ != nullptr && ports_->note_session != nullptr) {
		if (const std::optional<uint32_t> in = ports_->note_session->drum_alert().due_in(now_ms_)) {
			consider(*in);
		}
	}
	// The two blinks it declares need no wake of their own: a declared blink is one of the shell's.
	return next;
}

bool GlobalControls::fill_held_on_button() const {
	const bind::Transport* const t = bind::port_of(ports_, &bind::Ports::transport);
	return t != nullptr && t->fill_held()
	       && bind::read_device<project::SyncScalingAction>(
	              bind::port_of(ports_, &bind::Ports::device),
	              project::device_path::feature(project::Feature::SYNC_SCALING_ACTION))
	              == project::SyncScalingAction::FILL;
}

bool GlobalControls::blinking_sync_scaling() const {
	// The sync-scaling clip is the one the view has open (`View::setTimeBaseScaleLedState`).
	if (!clip_minder_current() || model_ == nullptr) {
		return false;
	}
	const std::optional<uint32_t> sync_clip = model_->settings.get()->sync_scaling.clip_id;
	const std::optional<project::ClipAddress> current = services::view_state().current_view().clip;
	return sync_clip && current && current->clip_id == *sync_clip;
}

} // namespace deluge::ui::scenes::services
