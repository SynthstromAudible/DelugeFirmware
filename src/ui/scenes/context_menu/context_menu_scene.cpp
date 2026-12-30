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
/// @brief The `Descriptor` table and the scene. See `context_menu_scene.h`.

#include "ui/scenes/context_menu/context_menu_scene.h"
#include "base/notify/notice_queue.h"
#include "instruments/classic/sound_state.h"
#include "project/launch_style.h"
#include "project/owner_key.h"
#include "serialization/value.h"
#include "ui/scenes/context_menu/present_window.h"

#include "project/song.h"
#include "ui/scenes/bind/ports/device_actions.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/bind/ports/song_actions.h"
#include "ui/scenes/bind/ports/track_facts.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/bind/target.h"
#include "ui/scenes/browser/browser_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/nodes/context_menu_items.h"
#include "ui/scenes/pattern_load/pattern_load_scene.h"
#include "ui/scenes/preset_load/preset_load_scene.h"
#include "ui/scenes/rename/rename_scene.h"
#include "ui/scenes/save/save_scene.h"
#include "ui/scenes/services/write_notices.h"
#include "ui/scenes/song_load/song_load_scene.h"

#include "ui/shell/input_lowering.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/views/oled/context_menu.h"
#include "ui/widgets/core/frame_context.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/grid/keyboard.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/popup.h"

#include "gui/l10n/strings.h"
#include "instruments/classic/state_access.h"
#include "instruments/classic/words.h"
#include "project/audio_input.h"
#include "project/setting_group.h"

import std.compat;

import deluge.music.core;
import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.gfx.oled.geometry;

namespace deluge::ui::scenes::context_menu {

using deluge::l10n::String;
using deluge::ui::shell::Action;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::Result;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SurfaceRole;
using deluge::ui::shell::UiContext;
using deluge::ui::shell::UiEvent;
using deluge::ui::widgets::core::kFlashTime;

namespace {

// ---------------------------------------------------------------------------------------------
// The five descriptors. Each is one `ResetSettingsAction` arm of
// `ResetSettings::acceptCurrentOption` (`origin/main:src/deluge/gui/context_menu/reset_settings.cpp`), with the
// heading and the option list that class's `getTitle()` / `getOptions()` return for all five.

/// `ResetSettings::getOptions()`: a single `STRING_FOR_OK`. **Not a NO/YES pair** -- legacy's
/// "are you sure" confirmation is one option you either press select on or back out of.
constexpr std::array kConfirmOptions{String::STRING_FOR_OK};
constexpr std::array kLoadPresetOptions{String::STRING_FOR_CLONE};
/// The built-in presets in menu order, then the user scale: option i is the preset at place i, the last the user scale.
constexpr std::array kSelectScaleOptions{String::STRING_FOR_SCALE_MAJOR,
                                         String::STRING_FOR_SCALE_MINOR,
                                         String::STRING_FOR_SCALE_DORIAN,
                                         String::STRING_FOR_SCALE_PHRYGIAN,
                                         String::STRING_FOR_SCALE_LYDIAN,
                                         String::STRING_FOR_SCALE_MIXOLYDIAN,
                                         String::STRING_FOR_SCALE_LOCRIAN,
                                         String::STRING_FOR_SCALE_MELODIC_MINOR,
                                         String::STRING_FOR_SCALE_HARMONIC_MINOR,
                                         String::STRING_FOR_SCALE_HUNGARIAN_MINOR,
                                         String::STRING_FOR_SCALE_MARVA,
                                         String::STRING_FOR_SCALE_ARABIAN,
                                         String::STRING_FOR_SCALE_WHOLE_TONE,
                                         String::STRING_FOR_SCALE_BLUES,
                                         String::STRING_FOR_SCALE_PENTATONIC_MINOR,
                                         String::STRING_FOR_SCALE_HIRAJOSHI,
                                         String::STRING_FOR_USER_SCALE};
static_assert(kSelectScaleOptions.size() == deluge::music::built_in_scales().size() + 1);
/// The save options, in `save::SaveOption`'s order.
constexpr std::array kSaveOptions{String::STRING_FOR_COLLECT_MEDIA, String::STRING_FOR_CREATE_FOLDER,
                                  String::STRING_FOR_DELETE};

/// The session modes' one option, EXIT (`MidiLearnMode::getOptions`, `ConfigureSongMacros::getOptions`).
constexpr std::array kExitOptions{String::STRING_FOR_CONFIGURE_SONG_MACROS_EXIT};

/// @brief Run one of the device's resets through the context's device actions; the menu closes either way.
/// @param ctx The menu's context, whose device actions run the reset; none runs with no port.
/// @param reset The reset, a `DeviceActions` member.
/// @param said  The popup that says it is under way, raised before the reset runs; none for the full factory reset,
///              which says so itself.
/// @return `Close`: the menu closes once the reset has run.
AfterAccept accept_reset(const menu::MenuContext& ctx, void (bind::DeviceActions::*reset)(),
                         std::optional<String> said = std::nullopt) {
	if (ctx.ports.device_actions != nullptr) {
		if (said.has_value()) {
			base::notify::notice_string(std::to_underlying(*said));
		}
		(ctx.ports.device_actions->*reset)();
	}
	return AfterAccept::Close;
}

AfterAccept accept_reset_flash(const menu::MenuContext& ctx, uint8_t /*option*/) {
	return accept_reset(ctx, &bind::DeviceActions::reset_settings, String::STRING_FOR_RESET_FLASH);
}

AfterAccept accept_reset_community_features(const menu::MenuContext& ctx, uint8_t /*option*/) {
	return accept_reset(ctx, &bind::DeviceActions::reset_community_features,
	                    String::STRING_FOR_RESET_COMMUNITY_FEATURES);
}

AfterAccept accept_reset_midi_follow(const menu::MenuContext& ctx, uint8_t /*option*/) {
	return accept_reset(ctx, &bind::DeviceActions::reset_midi_follow, String::STRING_FOR_RESET_MIDI_FOLLOW);
}

AfterAccept accept_reset_midi_devices(const menu::MenuContext& ctx, uint8_t /*option*/) {
	return accept_reset(ctx, &bind::DeviceActions::reset_midi_devices, String::STRING_FOR_RESET_MIDI_DEVICES);
}

AfterAccept accept_reset_all(const menu::MenuContext& ctx, uint8_t /*option*/) {
	return accept_reset(ctx, &bind::DeviceActions::factory_reset);
}

// ---------------------------------------------------------------------------------------------
// The sixth descriptor: `AudioInputSelector` (`origin/main:src/deluge/gui/context_menu/audio_input_selector.{h,cpp}`).
//
// This is the one that made `Descriptor` grow. Legacy's class is not a confirmation dialog: it is a
// *live* picker whose every turn writes the model, whose cursor opens on the current setting, and
// which draws a line of its own under the options. All three of those are hooks below.

/// `AudioInputSelector::Value` (`origin/main:src/deluge/gui/context_menu/audio_input_selector.cpp`) -- the option
/// *order*, which is what makes the cursor a value. Declared here rather than reusing `AudioInputChannel`, because the
/// two are deliberately different orderings and legacy keeps its own enum for exactly that.
enum class AudioSourceOption : uint8_t {
	Off = 0,
	Left,
	Right,
	Stereo,
	Balanced,
	Usb,
	Master,
	Output,
	Track,
	Count,
};

/// `AudioInputSelector::getOptions()`, in its own order. Nine fixed strings: there is no `isCurrentOptionAvailable()`
/// override on this class, so nothing here is dynamic. The menu's audio-source node names its values from the same list
/// (`nodes::kAudioSourceOptions`), checked entry for entry below.
constexpr std::array kAudioSourceOptions{
    String::STRING_FOR_DISABLED,     String::STRING_FOR_LEFT_INPUT,     String::STRING_FOR_RIGHT_INPUT,
    String::STRING_FOR_STEREO_INPUT, String::STRING_FOR_BALANCED_INPUT, String::STRING_FOR_USB_INPUT,
    String::STRING_FOR_MIX_PRE_FX,   String::STRING_FOR_MIX_POST_FX,    String::STRING_FOR_TRACK,
};
static_assert(
    [] {
	    if (std::size(menu::nodes::kAudioSourceOptions) != kAudioSourceOptions.size()) {
		    return false;
	    }
	    for (std::size_t i = 0; i < kAudioSourceOptions.size(); i++) {
		    if (menu::nodes::kAudioSourceOptions[i] != std::to_underlying(kAudioSourceOptions[i])) {
			    return false;
		    }
	    }
	    return true;
    }(),
    "the menu's audio-source node and this menu name the same nine values, in the same order");
static_assert(static_cast<size_t>(AudioSourceOption::Track) == project::kInputChannelSpecificTrack
                  && project::kInputChannelWords[static_cast<size_t>(AudioSourceOption::Usb)] == "usb",
              "each option is the channel word at its own index");
static_assert(kAudioSourceOptions.size() == static_cast<size_t>(AudioSourceOption::Count),
              "the option list and the Value enum are the same list twice; a row added to one "
              "without the other silently shifts every channel mapping below");

/// @brief The audio track this menu edits -- legacy's `audioInputSelector.audioOutput`, which
///        `AudioSourceSelector::selectButtonPress` sets from `getCurrentOutput()`
///        (`origin/main:src/deluge/gui/menu_item/audio_clip/audio_source_selector.h`); nullopt off an audio clip.
std::optional<project::TrackAddress> audio_track_of(const menu::MenuContext& ctx) {
	if (!ctx.is_audio_clip || !ctx.addresses.track || ctx.model == nullptr) {
		return std::nullopt;
	}
	return ctx.addresses.track;
}

constexpr bind::Target audio_input_row(std::string_view path) {
	return {.kind = bind::Target::Kind::MODEL, .path = path, .group = project::SettingGroupId::AUDIO_INPUT};
}

/// The audio track's AUDIO_INPUT row @p path, as the record holds it.
std::optional<serialization::Value> audio_input(const menu::MenuContext& ctx, std::string_view path) {
	const std::optional<project::TrackAddress> track = audio_track_of(ctx);
	if (!track) {
		return std::nullopt;
	}
	return project::read_setting(
	    *ctx.model, project::SettingAddress{.group = project::SettingGroupId::AUDIO_INPUT, .owner = *track}, path);
}

/// The input channel the audio track records, as an index of the record's channel words (0, none, where it has none).
int32_t input_channel_of(const menu::MenuContext& ctx) {
	const std::optional<serialization::Value> word = audio_input(ctx, "inputChannel");
	return word ? project::index_of_word(project::kInputChannelWords, word->str()).value_or(0) : 0;
}

/// The track the audio track records from, by id; nullopt for none.
std::optional<uint32_t> recording_from_of(const menu::MenuContext& ctx) {
	const std::optional<serialization::Value> id = audio_input(ctx, "outputRecordingFrom");
	if (!id) {
		return std::nullopt;
	}
	const int64_t value = std::strtoll(id->str().c_str(), nullptr, 10);
	return value >= 0 ? std::optional{static_cast<uint32_t>(value)} : std::nullopt;
}

/// `getRecordableOutputInSong` (`origin/main:src/deluge/gui/context_menu/audio_input_selector.cpp`): the saved source,
/// but only if it is still both recordable and in the song.
std::optional<uint32_t> recordable_track_in_song(const menu::MenuContext& ctx, std::optional<uint32_t> selected) {
	const std::optional<project::TrackAddress> track = audio_track_of(ctx);
	if (!track || !selected || ctx.ports.tracks == nullptr) {
		return std::nullopt;
	}
	for (const bind::TrackFact& candidate : ctx.ports.tracks->tracks()) {
		if (candidate.output_id == *selected) {
			return bind::can_record_from(track->output_id, candidate) ? selected : std::nullopt;
		}
	}
	return std::nullopt;
}

/// `getFirstRecordableOutput` (`origin/main:src/deluge/gui/context_menu/audio_input_selector.cpp`).
std::optional<uint32_t> first_recordable_track(const menu::MenuContext& ctx) {
	const std::optional<project::TrackAddress> track = audio_track_of(ctx);
	if (!track || ctx.ports.tracks == nullptr) {
		return std::nullopt;
	}
	for (const bind::TrackFact& candidate : ctx.ports.tracks->tracks()) {
		if (bind::can_record_from(track->output_id, candidate)) {
			return candidate.output_id;
		}
	}
	return std::nullopt;
}

uint8_t initial_audio_source(const menu::MenuContext& ctx) {
	// `AudioInputSelector::setupAndCheckAvailability`
	// (`origin/main:src/deluge/gui/context_menu/audio_input_selector.cpp`), switch arm for switch arm. Its `default:`
	// is `Value::OFF`, which also covers no audio track here. The channel words are the options' own order, from none
	// (OFF) to the specific track (TRACK).
	if (!audio_track_of(ctx)) {
		return static_cast<uint8_t>(AudioSourceOption::Off);
	}
	return static_cast<uint8_t>(input_channel_of(ctx));
}

void on_move_audio_source(const menu::MenuContext& ctx, Selection& selection) {
	// `AudioInputSelector::selectEncoderAction`'s tail
	// (`origin/main:src/deluge/gui/context_menu/audio_input_selector.cpp`), after the base class has already moved the
	// cursor (the scene does that before calling this, exactly as legacy calls `ContextMenu::selectEncoderAction`
	// first).
	//
	// Not ported: the `if (currentUIMode != 0u) return;` (`origin/main:src/deluge/gui/ui/ui.h`) guard at the top of
	// `AudioInputSelector::selectEncoderAction`. `currentUIMode` (`origin/main:src/deluge/gui/ui/ui.h`) is a legacy UI
	// global this layer may not read, and the shell's own input routing is what stands in for it -- a scene below a
	// modal overlay is not handed the turn at all.
	if (!audio_track_of(ctx) || ctx.ports.writes == nullptr) {
		return;
	}
	const auto option = static_cast<AudioSourceOption>(selection.option);

	if (option == AudioSourceOption::Track) {
		// "Keep Track on the first visible row so the selected track name has room
		// below it", which is what stops the footer from landing on a drawn option row.
		selection.scroll = selection.option;
	}

	// The option is the channel's word: OFF is none. Leaving the specific track clears the recording-from state (the
	// input's Edit does), so the track that was being recorded is not left silently muted.
	const int32_t channel = option < AudioSourceOption::Count ? static_cast<int32_t>(option) : 0;
	(void)ctx.ports.writes->write(
	    {.target = audio_input_row("inputChannel"), .where = ctx.addresses, .menu_value = channel});

	if (option == AudioSourceOption::Track) {
		// Keep the chosen source if it is still usable, otherwise take the first one
		// that is; none is the "none available" answer.
		std::optional<uint32_t> record_from = recordable_track_in_song(ctx, recording_from_of(ctx));
		if (!record_from) {
			record_from = first_recordable_track(ctx);
		}
		(void)ctx.ports.writes->write({.target = audio_input_row("outputRecordingFrom"),
		                               .where = ctx.addresses,
		                               .menu_value = record_from ? static_cast<int32_t>(*record_from) : -1});
	}

	// The song-wide default follows whatever was last picked here.
	ctx.ports.writes->set_default_audio_input_channel(input_channel_of(ctx));
}

std::optional<std::string_view> footer_audio_source(const menu::MenuContext& ctx, std::span<char> scratch) {
	// `AudioInputSelector::renderOLED`'s tail: nothing at all unless the channel is
	// SPECIFIC_OUTPUT, then the source's name, or the literal "No track" when there is none.
	if (!audio_track_of(ctx) || input_channel_of(ctx) != project::kInputChannelSpecificTrack) {
		return std::nullopt;
	}
	const std::optional<uint32_t> record_from = recordable_track_in_song(ctx, recording_from_of(ctx));
	const std::optional<serialization::Value> name =
	    record_from ? project::read_setting(*ctx.model,
		                                    project::SettingAddress{.group = project::SettingGroupId::TRACK,
		                                                            .owner = project::TrackAddress{*record_from}},
		                                    "name")
		            : std::nullopt;
	if (!name) {
		// Legacy's own literal, not an l10n id: `AudioInputSelector::renderOLED`
		// (`origin/main:src/deluge/gui/context_menu/audio_input_selector.cpp`) hard-codes "No track", as it does the
		// two `popupTextTemporary` strings in `padAction`.
		return std::string_view{"No track"};
	}
	const size_t n = std::min(name->str().size(), scratch.size());
	std::copy_n(name->str().data(), n, scratch.data());
	return std::string_view{scratch.data(), n};
}

/// `AudioInputSelector` has no `acceptCurrentOption()` override, so it takes the base's: a select press closes the
/// menu, and the value has already been committed by `on_move`.
AfterAccept accept_audio_source(const menu::MenuContext& /*ctx*/, uint8_t /*option*/) {
	return AfterAccept::Close;
}

constexpr std::array kSampleBrowserKitOptions{String::STRING_FOR_LOAD_ALL, String::STRING_FOR_SLICE};

constexpr std::array kSampleBrowserSynthOptions{
    String::STRING_FOR_MULTISAMPLES,
    String::STRING_FOR_BASIC,
    String::STRING_FOR_SINGLE_CYCLE,
    String::STRING_FOR_WAVETABLE,
};

/// `Kit::acceptCurrentOption`: LOAD ALL imports the folder; SLICE opens the slicer on the file, over this menu. Like
/// `Synth`'s, it never closes the menu itself: the load it asks the host for closes it once it ends
/// (`BrowserScene::long_press_done`).
AfterAccept accept_sample_browser_kit(const menu::MenuContext& /*ctx*/, uint8_t option) {
	browser::browser_scene().request_operation(option == 0 ? browser::BrowserChoice::Op::ImportKit
	                                                       : browser::BrowserChoice::Op::Slice);
	return AfterAccept::StayOpen;
}

/// `Kit::isCurrentOptionAvailable`: LOAD ALL always, SLICE only on a file.
size_t sample_browser_kit_options_now(const menu::MenuContext&, std::span<uint8_t> out) {
	size_t n = 0;
	out[n++] = 0;
	if (!browser::browser_scene().current_is_folder() && n < out.size()) {
		out[n++] = 1;
	}
	return n;
}

/// `Synth::acceptCurrentOption` (`origin/main:src/deluge/gui/context_menu/sample_browser/synth.cpp`): MULTISAMPLES
/// imports the folder; the other three claim the file with their own detection choices.
AfterAccept accept_sample_browser_synth(const menu::MenuContext& /*ctx*/, uint8_t option) {
	using Op = browser::BrowserChoice::Op;
	using Args = browser::BrowserChoice::ClaimArgs;
	switch (option) {
	case 0:
		browser::browser_scene().request_operation(Op::ImportMultisamples);
		break;
	case 1:
		browser::browser_scene().request_operation(Op::Claim, Args{.pitch = 0, .single_cycle = 0, .wavetable = 0});
		break;
	case 2:
		browser::browser_scene().request_operation(Op::Claim, Args{.pitch = 2, .single_cycle = 2, .wavetable = 1});
		break;
	default:
		browser::browser_scene().request_operation(Op::Claim, Args{.pitch = 1, .single_cycle = 1, .wavetable = 2});
		break;
	}
	return AfterAccept::StayOpen;
}

size_t sample_browser_synth_options_now(const menu::MenuContext& ctx, std::span<uint8_t> out) {
	return sample_browser_synth_options(ctx, browser::browser_scene().current_is_folder(), out);
}

/// `Kit::padAction` and `Synth::padAction` return `SampleBrowser::padAction`. The mute column is the browser's exit,
/// whose close takes this menu with it; every other pad does nothing here.
Result sample_browser_pad(const menu::MenuContext& /*menu_ctx*/, const UiEvent& event, const UiContext& ctx) {
	if (event.x == deluge::ui::gfx::grid::kDelugeGrid.main_cols) {
		return browser::browser_scene().handle(event, ctx);
	}
	Result r;
	r.handled = true;
	return r;
}

/// The browser's gate (`SampleBrowser::buttonAction`, `origin/main:src/deluge/gui/ui/browser/sample_browser.cpp`): a
/// claim or a folder import the menu started is still running.
bool sample_load_busy(const menu::MenuContext& ctx) {
	return ctx.ports.card != nullptr && ctx.ports.card->sample_load_in_flight();
}

/// `DeleteFile::acceptCurrentOption`: the browser's file is deleted by the host, which removes it from the browser's
/// list once the card has. The menu closes at once.
AfterAccept accept_delete_file(const menu::MenuContext& /*ctx*/, uint8_t /*option*/) {
	// The browser beneath asked: the save, preset, pattern or song browser when one is up, the file browser otherwise.
	if (save::save_scene().is_open()) {
		save::save_scene().delete_selected();
	}
	else if (preset_load::preset_load_scene().is_open()) {
		preset_load::preset_load_scene().delete_selected();
	}
	else if (pattern_load::pattern_load_scene().is_open()) {
		pattern_load::pattern_load_scene().delete_selected();
	}
	else if (song_load::song_load_scene().is_open()) {
		song_load::song_load_scene().delete_selected();
	}
	else {
		browser::browser_scene().request_operation(browser::BrowserChoice::Op::DeleteFile);
	}
	return AfterAccept::Close;
}

/// `OverwriteFile::acceptCurrentOption`: the save browser saves again over the taken name. The menu stays up; the
/// save's end takes it down, with the browser on success. A refused save closes it now.
AfterAccept accept_overwrite(const menu::MenuContext& /*ctx*/, uint8_t /*option*/) {
	return save::save_scene().overwrite_confirmed() ? AfterAccept::StayOpen : AfterAccept::Close;
}

/// `OverwriteFile::padAction`: the keyboard's Enter (the home row's two right columns) confirms as OK does; any
/// other pad closes the menu, as the base class's does.
Result overwrite_pad(const menu::MenuContext& /*menu_ctx*/, const UiEvent& event, const UiContext& /*ctx*/) {
	Result r;
	r.handled = true;
	if (event.velocity == 0) {
		return r;
	}
	if (event.y == deluge::ui::widgets::grid::kTextKeyboardHomeRow && event.x >= 14 && event.x < 16) {
		(void)save::save_scene().overwrite_confirmed(); // a refused save still takes the press, the menu left up
		return r;
	}
	(void)r.actions.try_push_back(Action{.kind = Action::Kind::Remove, .pop_to = kContextMenuSceneKind});
	return r;
}

/// `SaveSongOrInstrument::acceptCurrentOption`, by the arm the option names.
AfterAccept accept_save_option(const menu::MenuContext& /*ctx*/, uint8_t option) {
	return save::save_scene().option_chosen(static_cast<save::SaveOption>(option)) ? AfterAccept::Close
	                                                                               : AfterAccept::StayOpen;
}

/// `LoadInstrumentPreset::acceptCurrentOption`: CLONE loads a copy. The menu stays up; the copy's landing closes it
/// with the browser, and a failed one shows its error and leaves it up.
AfterAccept accept_load_preset(const menu::MenuContext& /*ctx*/, uint8_t /*option*/) {
	preset_load::preset_load_scene().clone_chosen();
	return AfterAccept::StayOpen;
}

/// @brief The select-scale option that lists @p choice: a preset's place in menu order, the user scale's after them.
uint8_t scale_option_of(deluge::music::ScaleChoice choice) {
	const deluge::music::ScaleRegistry& scales = deluge::music::built_in_scales();
	if (const auto* preset = std::get_if<deluge::music::ScaleId>(&choice)) {
		return static_cast<uint8_t>(deluge::music::ScaleRegistry::index_of(*preset));
	}
	return static_cast<uint8_t>(scales.size());
}

/// @brief The scale select-scale option @p option lists: the inverse of scale_option_of().
deluge::music::ScaleChoice scale_choice_of(uint8_t option) {
	if (const std::optional<deluge::music::ScaleId> preset = deluge::music::built_in_scales().at(option)) {
		return *preset;
	}
	return deluge::music::UserScale{};
}

/// `SelectScale::setupAndCheckAvailability`: the song's active presets and its user scale if it has one, the current
/// scale always (so that it can be seen and kept).
std::size_t select_scale_options_now(const menu::MenuContext& ctx, std::span<uint8_t> out) {
	if (ctx.model == nullptr) {
		return 0;
	}
	const auto& scale = ctx.model->scale;
	const uint8_t current = scale_option_of(scale.key.scale_choice());
	std::size_t count = 0;
	const auto offer = [&](uint8_t option, bool active) {
		if ((active || option == current) && count < out.size()) {
			out[count++] = option;
		}
	};
	for (const deluge::music::ScaleId preset : deluge::music::built_in_scales().ids()) {
		offer(scale_option_of(preset), !ctx.model->settings.get()->disabled_scales.contains(preset));
	}
	offer(scale_option_of(deluge::music::UserScale{}), !scale.user_scale_notes.empty());
	return count;
}

/// The current scale's place among the options listed.
uint8_t select_scale_initial(const menu::MenuContext& ctx) {
	std::array<uint8_t, kMaxOptions> listed{};
	const std::size_t count = select_scale_options_now(ctx, listed);
	const int current = ctx.model != nullptr ? scale_option_of(ctx.model->scale.key.scale_choice()) : 0;
	for (std::size_t i = 0; i < count; i++) {
		if (listed[i] == current) {
			return static_cast<uint8_t>(i);
		}
	}
	return 0;
}

/// `SelectScale::acceptCurrentOption`: change to the scale, then close.
AfterAccept accept_select_scale(const menu::MenuContext& ctx, uint8_t option) {
	if (ctx.ports.song_actions != nullptr) {
		ctx.ports.song_actions->select_scale(scale_choice_of(option));
	}
	return AfterAccept::Close;
}

/// `SaveSongOrInstrument::isCurrentOptionAvailable`.
std::size_t save_options_now(const menu::MenuContext& /*ctx*/, std::span<uint8_t> out) {
	return save::save_scene().options_now(out);
}

/// `SaveSongOrInstrument::padAction`: the save browser beneath takes the pad.
Result save_options_pad(const menu::MenuContext& /*menu_ctx*/, const UiEvent& event, const UiContext& ctx) {
	return save::save_scene().handle(event, ctx);
}

/// `ClearSong::acceptCurrentOption`: the song is replaced, and the menu is not closed by the accept: the replacement
/// tears the UI down itself, this menu with it.
AfterAccept accept_clear_song(const menu::MenuContext& ctx, uint8_t /*option*/) {
	if (ctx.ports.song_actions != nullptr) {
		ctx.ports.song_actions->clear_song();
	}
	return AfterAccept::StayOpen;
}

/// `CancelStemExport::acceptCurrentOption`: the export stops, and the menu closes.
AfterAccept accept_cancel_stem_export(const menu::MenuContext& ctx, uint8_t /*option*/) {
	if (ctx.ports.song_actions != nullptr) {
		ctx.ports.song_actions->cancel_stem_export();
	}
	return AfterAccept::Close;
}

/// A menu whose OK only closes it (`DoneStemExport::acceptCurrentOption`).
AfterAccept accept_close(const menu::MenuContext& /*ctx*/, uint8_t /*option*/) {
	return AfterAccept::Close;
}

/// @brief The session clip the menu is about, as the session reads it; none when the context names no clip.
std::optional<bind::SessionClipFact> session_clip(const menu::MenuContext& ctx) {
	if (!ctx.addresses.clip || ctx.ports.session == nullptr) {
		return std::nullopt;
	}
	for (const bind::SessionClipFact& c : ctx.ports.session->clips()) {
		if (c.clip == *ctx.addresses.clip) {
			return c;
		}
	}
	return std::nullopt;
}

constexpr std::array kClipSettingsOptions{String::STRING_FOR_CONVERT_TO_AUDIO, String::STRING_FOR_CLIP_MODE,
                                          String::STRING_FOR_CLIP_NAME};
constexpr uint8_t kConvertToAudio = 0;
constexpr uint8_t kClipMode = 1;
constexpr uint8_t kClipName = 2;

/// @brief `ClipSettingsMenu::getOptions`: an audio clip has no Convert to Audio.
size_t clip_settings_options_now(const menu::MenuContext& ctx, std::span<uint8_t> out) {
	const std::optional<bind::SessionClipFact> clip = session_clip(ctx);
	if (!clip) {
		return 0;
	}
	size_t n = 0;
	for (uint8_t option = clip->audio ? kClipMode : kConvertToAudio; option <= kClipName; ++option) {
		out[n++] = option;
	}
	return n;
}

/// @brief `ClipSettingsMenu::acceptCurrentOption`'s Convert to Audio: the clip becomes an audio clip, and the menu
///        closes.
AfterAccept accept_clip_settings(const menu::MenuContext& ctx, uint8_t option) {
	if (option == kConvertToAudio && ctx.addresses.clip && ctx.ports.session_menus != nullptr) {
		ctx.ports.session_menus->convert_to_audio(*ctx.addresses.clip);
	}
	return AfterAccept::Close;
}

std::optional<DescriptorId> clip_settings_submenu(const menu::MenuContext& /*ctx*/, uint8_t option) {
	return option == kClipMode ? std::optional{DescriptorId::LaunchStyle} : std::nullopt;
}

std::optional<SceneId> clip_settings_opens(const menu::MenuContext& /*ctx*/, uint8_t option) {
	if (option != kClipName) {
		return std::nullopt;
	}
	return SceneId{rename::kRenameSceneKind, static_cast<uint16_t>(rename::TargetId::Clip)};
}

/// @brief `ClipSettingsMenu::padAction`: a press closes the menu as any context menu's does; a release (the clip's
///        own pad let go after the menu opened) goes to the view beneath.
Result clip_settings_pad(const menu::MenuContext& ctx, const UiEvent& event, const UiContext& /*ui*/) {
	if (!event.on) {
		if (ctx.ports.view_actions != nullptr) {
			ctx.ports.view_actions->release_pad_beneath(event.x, event.y);
		}
		Result r;
		r.handled = true;
		return r;
	}
	Result r;
	r.handled = true;
	(void)r.actions.try_push_back(Action{.kind = Action::Kind::Remove, .pop_to = kContextMenuSceneKind});
	return r;
}

constexpr std::array kLaunchStyleOptions{String::STRING_FOR_DEFAULT_LAUNCH, String::STRING_FOR_FILL_LAUNCH,
                                         String::STRING_FOR_ONCE_LAUNCH};

/// @brief `LaunchStyleMenu::setupAndCheckAvailability`: the clip's own style.
uint8_t launch_style_initial(const menu::MenuContext& ctx) {
	const std::optional<bind::SessionClipFact> clip = session_clip(ctx);
	return clip ? static_cast<uint8_t>(clip->launch_style) : 0;
}

/// @brief `LaunchStyleMenu`'s accept: the style already follows the cursor, so the menu just closes.
AfterAccept accept_launch_style(const menu::MenuContext& /*ctx*/, uint8_t /*option*/) {
	return AfterAccept::Close;
}

/// @brief #5425's `context_menu::ResetParamValues::acceptCurrentOption`: the set the menu edits returns to its owner's
///        baselines, through the write port, its refusal said; the menu closes either way.
AfterAccept accept_reset_param_values(const menu::MenuContext& ctx, uint8_t /*option*/) {
	if (const std::optional<project::OwnerKey> set = bind::param_set(ctx.addresses);
	    set && ctx.ports.writes != nullptr) {
		services::show_reset(ctx.ports.writes->reset_param_values(*set));
	}
	return AfterAccept::Close;
}

/// @brief `LaunchStyleMenu::selectEncoderAction`: the style follows the cursor.
void launch_style_move(const menu::MenuContext& ctx, Selection& sel) {
	if (ctx.addresses.clip && ctx.ports.launch != nullptr) {
		ctx.ports.launch->set_launch_style(*ctx.addresses.clip, static_cast<project::LaunchStyle>(sel.option));
	}
}

/// `MidiLearnMode::acceptCurrentOption` and its BACK: the song view leaves MIDI learn mode.
void exit_midi_learn(const menu::MenuContext& ctx) {
	if (ctx.ports.song_actions != nullptr) {
		ctx.ports.song_actions->exit_midi_learn();
	}
}

AfterAccept accept_midi_learn(const menu::MenuContext& ctx, uint8_t /*option*/) {
	exit_midi_learn(ctx);
	return AfterAccept::Close;
}

/// `ConfigureSongMacros::acceptCurrentOption` and its BACK: the song view leaves the macro configuration.
void exit_macros(const menu::MenuContext& ctx) {
	if (ctx.ports.song_actions != nullptr) {
		ctx.ports.song_actions->exit_macros_config();
	}
}

AfterAccept accept_macros(const menu::MenuContext& ctx, uint8_t /*option*/) {
	exit_macros(ctx);
	return AfterAccept::Close;
}

/// The two session modes' `padAction`: a press in the audition column leaves the mode and closes the menu; every other
/// pad is the song view's (`GridPadClaim::AuditionOnly`), so only the audition column's arrive here.
template <void (*Exit)(const menu::MenuContext&)>
Result session_mode_pad(const menu::MenuContext& ctx, const UiEvent& event, const UiContext& /*ui_ctx*/) {
	Result r;
	r.handled = true;
	if (event.on && event.x == deluge::ui::gfx::grid::kDelugeGrid.main_cols + 1) {
		Exit(ctx);
		(void)r.actions.try_push_back(Action{.kind = Action::Kind::Remove, .pop_to = kContextMenuSceneKind});
	}
	return r;
}

/// `ConfigureSongMacros::renderOLED`'s tail: the selected macro's kind under the option, or nothing.
std::optional<std::string_view> footer_macro_kind(const menu::MenuContext& ctx, std::span<char> scratch) {
	if (ctx.ports.song_actions == nullptr) {
		return std::nullopt;
	}
	const std::optional<std::string_view> kind = ctx.ports.song_actions->selected_macro_kind();
	if (!kind.has_value()) {
		return std::nullopt;
	}
	const std::size_t n = std::min(kind->size(), scratch.size());
	std::copy_n(kind->data(), n, scratch.data());
	return std::string_view{scratch.data(), n};
}

/// @brief An LED as the LED frame names it: its button.
constexpr deluge::ui::widgets::core::LedId led(ButtonId b) {
	return static_cast<deluge::ui::widgets::core::LedId>(b);
}

constexpr deluge::ui::widgets::core::LedState kLedOff{deluge::ui::widgets::core::LedState::Kind::Off, 0, 0};

/// `ClearSong::focusRegained`: LOAD blinks; SAVE, SYNTH, KIT, CROSS-SCREEN, CLIP, SESSION and SCALE are off.
constexpr std::array kClearSongLeds{
    LedSetting{.led = led(ButtonId::Load),
	           .state = deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Normal)},
    LedSetting{.led = led(ButtonId::Save), .state = kLedOff},
    LedSetting{.led = led(ButtonId::Synth), .state = kLedOff},
    LedSetting{.led = led(ButtonId::Kit), .state = kLedOff},
    LedSetting{.led = led(ButtonId::CrossScreen), .state = kLedOff},
    LedSetting{.led = led(ButtonId::Clip), .state = kLedOff},
    LedSetting{.led = led(ButtonId::Session), .state = kLedOff},
    LedSetting{.led = led(ButtonId::Scale), .state = kLedOff},
};

/// `ContextMenuForLoading::focusRegained`: LOAD blinks, SAVE is off.
constexpr std::array kForLoadingLeds{
    LedSetting{.led = led(ButtonId::Load),
	           .state = deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Normal)},
    LedSetting{.led = led(ButtonId::Save), .state = kLedOff},
};

/// `ContextMenuForSaving::focusRegained`: SAVE blinks, LOAD is off.
constexpr std::array kForSavingLeds{
    LedSetting{.led = led(ButtonId::Save),
	           .state = deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Normal)},
    LedSetting{.led = led(ButtonId::Load), .state = kLedOff},
};

/// The song menu's MIDI LEARN window: `View::startMIDILearn`'s `blinkLed(LEARN, 255, 1)`, the fast blink, over the song
/// menu beneath (which puts LEARN out outside its own learn).
constexpr std::array kMidiLearnLeds{
    LedSetting{.led = led(ButtonId::Learn),
	           .state = deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Fast)},
};

constexpr std::array<Descriptor, std::to_underlying(DescriptorId::Count)> kDescriptors{{
    // All five resets share `ResetSettings`'s own heading and option list; only the action differs, which is exactly
    // what `ResetSettingsAction` selects in legacy.
    {.title = String::STRING_FOR_ARE_YOU_SURE_QMARK, .options = kConfirmOptions, .accept = accept_reset_flash},
    {.title = String::STRING_FOR_ARE_YOU_SURE_QMARK,
	 .options = kConfirmOptions,
	 .accept = accept_reset_community_features},
    {.title = String::STRING_FOR_ARE_YOU_SURE_QMARK, .options = kConfirmOptions, .accept = accept_reset_midi_follow},
    {.title = String::STRING_FOR_ARE_YOU_SURE_QMARK, .options = kConfirmOptions, .accept = accept_reset_midi_devices},
    {.title = String::STRING_FOR_ARE_YOU_SURE_QMARK, .options = kConfirmOptions, .accept = accept_reset_all},
    {.title = String::STRING_FOR_AUDIO_SOURCE,
	 .options = kAudioSourceOptions,
	 .accept = accept_audio_source,
	 .initial_option = initial_audio_source,
	 .on_move = on_move_audio_source,
	 .footer = footer_audio_source,
	 // `AudioInputSelector` overrides the greyout hook and sets rows alone (its opener names them, `grey_rows`), the
	 // caller having zeroed both (`origin/main:src/deluge/gui/ui/ui.cpp`'s `getUIGreyoutColsAndRows`).
	 .greyout = {.cols = 0, .rows = 0}},
    {.title = String::STRING_FOR_SAMPLES,
	 .options = kSampleBrowserKitOptions,
	 .accept = accept_sample_browser_kit,
	 .options_now = sample_browser_kit_options_now,
	 .pad = sample_browser_pad,
	 .busy = sample_load_busy},
    {.title = String::STRING_FOR_LOAD_FILES,
	 .options = kSampleBrowserSynthOptions,
	 .accept = accept_sample_browser_synth,
	 .options_now = sample_browser_synth_options_now,
	 .pad = sample_browser_pad,
	 .busy = sample_load_busy},
    {.title = String::STRING_FOR_DELETE_QMARK,
	 .options = kConfirmOptions,
	 .accept = accept_delete_file,
	 .leds = kForSavingLeds,
	 .accept_button = ButtonId::Save},
    {.title = String::STRING_FOR_CLEAR_SONG_QMARK,
	 .options = kConfirmOptions,
	 .accept = accept_clear_song,
	 .leds = kClearSongLeds},
    {.title = String::STRING_FOR_STOP_EXPORT_STEMS_QMARK,
	 .options = kConfirmOptions,
	 .accept = accept_cancel_stem_export},
    {.title = String::STRING_FOR_DONE_EXPORT_STEMS, .options = kConfirmOptions, .accept = accept_close},
    {.title = String::STRING_FOR_MIDI_LEARN,
	 .options = kExitOptions,
	 .accept = accept_midi_learn,
	 .pad = session_mode_pad<exit_midi_learn>,
	 .leds = kMidiLearnLeds,
	 .on_back = exit_midi_learn,
	 .session_beneath = true,
	 .greyout = {.cols = 0x01, .rows = 0}},
    {.title = String::STRING_FOR_CONFIGURE_SONG_MACROS_SHORT,
	 .options = kExitOptions,
	 .accept = accept_macros,
	 .footer = footer_macro_kind,
	 .footer_style = deluge::ui::widgets::oled::OptionFooter::Plain,
	 .pad = session_mode_pad<exit_macros>,
	 .on_back = exit_macros,
	 .session_beneath = true,
	 .greyout = {.cols = 0x01, .rows = 0}},
    {.title = String::STRING_FOR_OVERWRITE_QMARK,
	 .options = kConfirmOptions,
	 .accept = accept_overwrite,
	 .pad = overwrite_pad,
	 .leds = kForSavingLeds,
	 .accept_button = ButtonId::Save},
    {.title = String::STRING_FOR_OPTIONS,
	 .options = kSaveOptions,
	 .accept = accept_save_option,
	 .options_now = save_options_now,
	 .pad = save_options_pad,
	 .leds = kForSavingLeds,
	 .accept_button = ButtonId::Save},
    {.title = String::STRING_FOR_LOAD_PRESET,
	 .options = kLoadPresetOptions,
	 .accept = accept_load_preset,
	 .leds = kForLoadingLeds,
	 .accept_button = ButtonId::Load},
    {.title = String::STRING_FOR_SCALE,
	 .options = kSelectScaleOptions,
	 .accept = accept_select_scale,
	 .initial_option = select_scale_initial,
	 .options_now = select_scale_options_now},
    {.title = String::STRING_FOR_CLIP_SETTINGS,
	 .options = kClipSettingsOptions,
	 .accept = accept_clip_settings,
	 .options_now = clip_settings_options_now,
	 .pad = clip_settings_pad,
	 .submenu = clip_settings_submenu,
	 .opens = clip_settings_opens},
    {.title = String::STRING_FOR_CLIP_MODE,
	 .options = kLaunchStyleOptions,
	 .accept = accept_launch_style,
	 .initial_option = launch_style_initial,
	 .on_move = launch_style_move},
    {.title = String::STRING_FOR_ARE_YOU_SURE_QMARK, .options = kConfirmOptions, .accept = accept_reset_param_values},
}};

static_assert(step({}, 1, 3) == Selection{.option = 1, .scroll = 0});
static_assert(step({.option = 2, .scroll = 1}, 1, 3) == Selection{.option = 2, .scroll = 1}, "the end does not wrap");
static_assert(step({}, -1, 3) == Selection{}, "nor does the start");
static_assert(step({.option = 1, .scroll = 0}, 1, 3) == Selection{.option = 2, .scroll = 1},
              "off the top row, the window follows the cursor down");
static_assert(step({.option = 2, .scroll = 2}, -1, 3) == Selection{.option = 1, .scroll = 1},
              "above the window, the window moves up to it");
static_assert(step({}, 1, 0) == Selection{}, "no options, no move");

// `present_window` fills at most kMaxOptions words (`WindowText`) while `step()` walks the descriptor's FULL count, so
// a descriptor with more options than that would let the cursor reach a row that is never drawn -- an invisible
// selection, and then an accept on it. The ceiling exists because this layer allocates nothing; this is the check
// that the ceiling is big enough for the table it guards.
static_assert(
    [] {
	    for (const Descriptor& d : kDescriptors) {
		    if (d.options.size() > kMaxOptions) {
			    return false;
		    }
	    }
	    return true;
    }(),
    "a descriptor carries more options than kMaxOptions: raise kMaxOptions, or present_window will "
    "silently truncate a list step() can still walk");

} // namespace

size_t sample_browser_synth_options(const menu::MenuContext& ctx, bool is_folder, std::span<uint8_t> out) {
	const deluge::instruments::classic::SoundState* state =
	    ctx.ports.sound != nullptr && ctx.addresses.slot ? ctx.ports.sound->sound_state(*ctx.addresses.slot) : nullptr;
	const bool ringmod =
	    state != nullptr && deluge::instruments::classic::synth_mode(*state) == synth::SynthMode::Ringmod;
	const bool available[] = {!ringmod, !is_folder && !ringmod, !is_folder, !is_folder};
	size_t n = 0;
	for (uint8_t i = 0; i < std::size(available) && n < out.size(); i++) {
		if (available[i]) {
			out[n++] = i;
		}
	}
	return n;
}

const Descriptor& descriptor(DescriptorId id) {
	const std::size_t i = std::to_underlying(id);
	return kDescriptors[i < kDescriptors.size() ? i : 0];
}

// ---------------------------------------------------------------------------------------------

void ContextMenuScene::open(const menu::MenuContext& ctx) {
	ctx_ = ctx;
	grey_rows_.reset();
}

bool ContextMenuScene::on_enter(const SceneId& id) {
	if (id.arg >= static_cast<uint16_t>(DescriptorId::Count)) {
		return false;
	}
	parent_.reset();
	return switch_to(static_cast<DescriptorId>(id.arg));
}

bool ContextMenuScene::switch_to(DescriptorId id) {
	id_ = id;
	// `ContextMenu::setupAndCheckAvailability`: walk to the first available option, seed
	// `scrollPos` from it, and refuse to open when there is none. With availability expressed by
	// compaction (see `Descriptor::options`) the walk is "option 0, if there is one" -- unless the
	// descriptor replaces it outright, which is what `initial_option` is
	// (`AudioInputSelector::setupAndCheckAvailability`,
	// `origin/main:src/deluge/gui/context_menu/audio_input_selector.cpp`, sets `currentOption` *and* `scrollPos` from
	// the current channel).
	const Descriptor& d = descriptor(id_);
	sel_ = Selection{};
	refresh_available();
	if (available_count_ == 0) {
		return false;
	}
	if (d.initial_option != nullptr) {
		const uint8_t count = available_count_;
		const uint8_t wanted = d.initial_option(ctx_);
		// Clamped, not trusted: a hook that answers past the end would put the cursor on a row
		// `option_window` never draws and `accept` would then act on it.
		sel_.option = wanted < count ? wanted : static_cast<uint8_t>(count - 1);
		sel_.scroll = sel_.option;
	}
	scroll_ = deluge::ui::widgets::core::ScrollText{};
	footer_scroll_ = deluge::ui::widgets::core::ScrollText{};
	last_render_ms_ = 0;
	blink_restart_ = true;
	return true;
}

void ContextMenuScene::on_exit() {
	parent_.reset();
	// Same fail-closed reasoning as `RenameScene::on_exit`: `open()` is the only writer of `ctx_`
	// and this scene is a singleton that outlives every visit, so a re-entry that forgot its
	// `open()` must not hand the accept hooks the previous song's pointers: the sample browser's menus read it.
	ctx_ = menu::MenuContext{};
	grey_rows_.reset();
}

void ContextMenuScene::render_oled(SurfaceRole role, deluge::ui::widgets::oled::OledFrame& f) {
	// Legacy's one panel: the window is the main panel's alone.
	if (role != SurfaceRole::Main) {
		return;
	}
	last_render_ms_ = f.now_ms();
	const Descriptor& d = descriptor(id_);
	refresh_available();

	// `ContextMenu::selectEncoderAction`, applied before the window is filled so this frame shows it.
	if (const int8_t turn = f.turn(); turn != 0) {
		sel_ = step(sel_, turn, available_count_);
		if (d.on_move != nullptr) {
			// Unconditionally, even when `step` refused to move: `AudioInputSelector::selectEncoderAction` runs its
			// whole commit block whatever the base did, so a turn off the end re-commits the option already
			// selected.
			d.on_move(ctx_, sel_);
		}
	}

	WindowText text{};
	const deluge::ui::views::oled::ContextMenuWindow window =
	    present_window(d, ctx_, std::span<const uint8_t>{available_.data(), available_count_}, sel_, text);
	// The window takes the select press and BACK only while the descriptor accepts them, as `owns` says.
	deluge::ui::widgets::core::InputMask granted = deluge::ui::widgets::core::InputMask::all();
	if (presses_refused()) {
		granted.select = false;
		granted.back = false;
	}
	input_ = {};
	f.region(f.bounds(), granted, [&](deluge::ui::widgets::oled::OledFrame& window_frame) {
		input_ = deluge::ui::views::oled::context_menu(window_frame, window, scroll_, footer_scroll_);
	});
}

void ContextMenuScene::leds(deluge::ui::widgets::core::LedFrame& f) {
	// `ContextMenu::focusRegained`:
	// `indicator_leds::blinkLed(IndicatorLED::BACK)` (`origin/main:src/deluge/hid/led/indicator_leds.h`), then the
	// descriptor's own LEDs (`ContextMenuForSaving::focusRegained` blinks SAVE and turns LOAD off).
	//
	// The period is `ui::kFlashTime` (`ui/widgets/core/metrics.h`), imported rather than re-spelled as a literal 110:
	// `indicator_leds::blinkLed` (`origin/main:src/deluge/hid/led/indicator_leds.h`) runs at exactly that constant
	// (`ledBlinkTimeout` in `origin/main:src/deluge/hid/led/indicator_leds.cpp`, `kFlashTime` in
	// `definitions_cxx.hpp`), and `rename_scene.cpp` imports it the same way. `blinkLed`'s default blink on the phase
	// every normal blink shares, restarted at the open (`ContextMenu::focusRegained` in
	// `origin/main:src/deluge/gui/context_menu/context_menu.cpp`).
	if (blink_restart_) {
		blink_restart_ = false;
		f.restart(deluge::ui::widgets::core::BlinkRate::Normal);
	}
	(void)f.set(led(ButtonId::Back),
	            deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Normal));
	for (const LedSetting& setting : descriptor(id_).leds) {
		(void)f.set(setting.led, setting.state);
	}
}

bool ContextMenuScene::presses_refused() const {
	// `ContextMenu::buttonAction` refuses BACK and SELECT, and `padAction` every pad, outside
	// `buttonAndPadActionUIModes`; an audition held under a sample-browser menu (its audition column is the clip
	// view's) is not one of them. A load the menu started refuses them too, until it ends.
	const Descriptor& desc = descriptor(id_);
	return (desc.pad != nullptr && ctx_.ports.ui != nullptr && ctx_.ports.ui->auditioning())
	       || (desc.busy != nullptr && desc.busy(ctx_));
}

bool ContextMenuScene::owns(const UiEvent& event) const {
	const bool presses = !presses_refused();
	return deluge::ui::shell::claim_covers(
	    deluge::ui::widgets::core::InputClaims{.turn = true, .select = presses, .back = presses}, event);
}

Result ContextMenuScene::after_render() {
	const deluge::ui::views::oled::ContextMenuInput in = std::exchange(input_, {});
	if (in.back) {
		if (const BackFn on_back = descriptor(id_).on_back; on_back != nullptr) {
			on_back(ctx_);
		}
		// A submenu's BACK returns to the menu it was opened from, the cursor where it was.
		if (parent_) {
			const auto [parent, where] = *std::exchange(parent_, std::nullopt);
			(void)switch_to(parent);
			sel_ = where;
			refresh_available();
			Result r;
			r.handled = true;
			(void)r.actions.try_push_back(Action{.kind = Action::Kind::RepaintAll});
			return r;
		}
		return close();
	}
	if (in.accept) {
		refresh_available();
		return accept_current_option();
	}
	return {};
}

Result ContextMenuScene::handle(const UiEvent& event, const UiContext& ctx) {
	const Descriptor& desc = descriptor(id_);
	const bool press = event.kind == UiEvent::Kind::Button || event.kind == UiEvent::Kind::EncoderButton
	                   || event.kind == UiEvent::Kind::Pad;
	if (press && presses_refused()) {
		// BACK and SELECT among them: `owns` leaves a refused press here, to be swallowed. Every other button is
		// swallowed too while the menu has work running, as in main.
		const bool back_or_select = (event.kind == UiEvent::Kind::Button || event.kind == UiEvent::Kind::EncoderButton)
		                            && (event.button == ButtonId::Back || event.button == ButtonId::SelectEnc);
		const bool auditioning = desc.pad != nullptr && ctx_.ports.ui != nullptr && ctx_.ports.ui->auditioning();
		if (!auditioning || back_or_select || event.kind == UiEvent::Kind::Pad) {
			Result r;
			r.handled = true;
			return r;
		}
	}
	refresh_available();
	if (event.kind == UiEvent::Kind::Button && desc.accept_button != ButtonId::None
	    && event.button == desc.accept_button) {
		// `ContextMenu::buttonAction`'s accept button: the option is accepted on the press, and the release is the
		// menu's too.
		if (event.on) {
			return accept_current_option();
		}
		Result r;
		r.handled = true;
		return r;
	}
	switch (event.kind) {
	case UiEvent::Kind::Button:
	case UiEvent::Kind::EncoderButton:
	case UiEvent::Kind::Encoder:
		// BACK, the select press and the select turn are the render's (`owns`); every other button and encoder falls
		// through, as in main.
		break;

	case UiEvent::Kind::Pad:
		if (desc.pad != nullptr) {
			return desc.pad(ctx_, event, ctx);
		}
		// `ContextMenu::padAction`: a press closes, and every pad event is `DEALT_WITH` -- so a
		// release is swallowed rather than falling through to the view underneath.
		if (event.on) {
			return close();
		}
		{
			Result r;
			r.handled = true;
			return r;
		}

	// The MIDI kinds (the transport in `ui/shell/scene.h`) are declined here for the reason
	// every scene declines them: claiming one means answering `learnable_at(pad)`,
	// which is the timeline scenes' work. Declining lets `Router::run_chain` carry the
	// message on to `services::MidiLearn`, which is where legacy's `view.` fallback puts it.
	case UiEvent::Kind::MidiNoteOn:
	case UiEvent::Kind::MidiCc:
	case UiEvent::Kind::MidiProgramChange:
	case UiEvent::Kind::MidiPitchBend:
	case UiEvent::Kind::AllReleased:
		break;
	}
	return Result::unhandled();
}

Result ContextMenuScene::accept_current_option() {
	Result r;
	r.handled = true;
	if (available_count_ == 0) {
		return r;
	}
	const Descriptor& d = descriptor(id_);
	const uint8_t option = available_[sel_.option];
	if (d.submenu != nullptr) {
		if (const std::optional<DescriptorId> sub = d.submenu(ctx_, option)) {
			const std::pair<DescriptorId, Selection> from{id_, sel_};
			if (switch_to(*sub)) {
				parent_ = from;
			}
			else {
				(void)switch_to(from.first);
				sel_ = from.second;
			}
			(void)r.actions.try_push_back(Action{.kind = Action::Kind::RepaintAll});
			return r;
		}
	}
	if (d.opens != nullptr) {
		if (const std::optional<SceneId> scene = d.opens(ctx_, option)) {
			if (scene->kind == rename::kRenameSceneKind) {
				rename::rename_scene().open(ctx_);
			}
			(void)r.actions.try_push_back(Action{.kind = Action::Kind::Push, .id = *scene});
			return r;
		}
	}
	switch (d.accept(ctx_, option)) {
	case AfterAccept::StayOpen:
		(void)r.actions.try_push_back(Action{.kind = Action::Kind::RepaintAll});
		return r;
	case AfterAccept::Close:
		break;
	}
	return close();
}

void ContextMenuScene::refresh_available() {
	const Descriptor& d = descriptor(id_);
	if (d.options_now != nullptr) {
		available_count_ = static_cast<uint8_t>(std::min(d.options_now(ctx_, available_), d.options.size()));
	}
	else {
		available_count_ = static_cast<uint8_t>(std::min(d.options.size(), kMaxOptions));
		for (uint8_t i = 0; i < available_count_; i++) {
			available_[i] = i;
		}
	}
	if (available_count_ != 0 && sel_.option >= available_count_) {
		sel_.option = static_cast<uint8_t>(available_count_ - 1);
	}
	sel_.scroll = std::min(sel_.scroll, sel_.option);
}

Result ContextMenuScene::close() {
	// `ContextMenu::close()`. `Remove` naming this scene's own kind, not `Pop`: the accept hooks
	// raise notices (`FlashStorage::factoryReset` and friends all `notify::notice(...)`), so an
	// overlay can legitimately be pushed above this scene between the decision and the router
	// applying it -- and `Pop` would take that down too (`ui/shell/scene.h`'s note on
	// `Action::Kind::Pop`).
	Result r;
	r.handled = true;
	(void)r.actions.try_push_back(Action{.kind = Action::Kind::Remove, .pop_to = kContextMenuSceneKind});
	return r;
}

std::optional<deluge::ui::gfx::oled::Rect> ContextMenuScene::oled_footprint(SurfaceRole /*role*/,
                                                                            deluge::ui::gfx::oled::Size panel) const {
	return deluge::ui::widgets::oled::option_window_rect(panel);
}

std::optional<uint32_t> ContextMenuScene::next_timer() const {
	// The one thing on screen that moves without input is the focused row's side scroller, and it
	// moves only while its label is too wide for the box (`scroll_text`, which freezes and resets
	// otherwise). `ScrollText` records both widths, so "is it scrolling" is answerable here without
	// re-measuring anything.
	//
	// No shipped descriptor reaches it: "OK" is 18px in a 78px box. Kept anyway, because the
	// alternative is a scene whose first wide-labelled descriptor silently stops animating.
	if (scroll_.text_w_last <= scroll_.rect_w_last) {
		return std::nullopt;
	}
	const int32_t due = static_cast<int32_t>(scroll_.next_step_ms - last_render_ms_);
	return static_cast<uint32_t>(due > 0 ? due : 0);
}

ContextMenuScene& context_menu_scene() {
	static ContextMenuScene scene;
	return scene;
}

} // namespace deluge::ui::scenes::context_menu
