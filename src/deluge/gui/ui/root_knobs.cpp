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

#include "gui/ui/root_knobs.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/l10n/strings.h"
#include "gui/views/session_root.h"
#include "ports/knob_focus.h"
#include "ui/scenes/root_kinds.h"

#include "ports/view.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "ui/controls/board.h"

#include "base/notify/notice_queue.h"
#include "gui/ui/root_ui.h" // IWYU pragma: keep — getRootUI() passed as a UI* needs RootUI complete
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "gui/views/performance_root.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "ports/host_ports.h"
#include "processing/engines/audio_engine.h"
#include "storage/load/song_loader.h"
#include "ui/scenes/overlay/param_popup_scene.h"
#include "ui/scenes/services/knob_presentation.h"
#include "ui/scenes/services/mod_knobs.h"
#include "ui/scenes/services/mod_target.h"
#include "ui/shell/gesture.h"
#include "ui/widgets/grid/columns.h"
#include "util/functions.h"
#include "util/notify.h"

import std.compat;

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;
import deluge.base.numeric.int_limits;

using deluge::storage::load::songLoader;
using deluge::ui::gfx::Color;

namespace deluge::gui::ui::root_knobs {
namespace {

using deluge::ui::scenes::services::KnobPresentation;
using deluge::ui::scenes::services::ModKnobs;
using deluge::ui::scenes::services::ModTurn;

/// @brief The gold knobs as the root views show them: the shell's notices, `indicator_leds` and `View`, each method
///        the `View` code it stands for.
class RootKnobPresentation final : public KnobPresentation {
public:
	/// @brief `knobs_now`'s refresh: the focus told the song and the root view now, and on nothing unless it is in the
	///        current song.
	bool begin_gesture() override {
		refreshKnobsForRoot();
		return deluge::ports::knobs_on_current_song();
	}
	/// @brief Performance view showing this param itself (which draws its display here), or a song load in flight
	///        (main's `View::modEncoderAction_existentParam`, `origin/main:src/deluge/gui/views/view.cpp`).
	bool suppress_value_popup(const ModTurn& turn) override {
		const bool performance_shows_it = turn.param.plugin == deluge::project::OwnerPlugin::GLOBAL_EFFECTABLE
		                                  && turn.param.target.space == deluge::project::ParamSpace::ENGINE
		                                  && performanceViewShowsParam(turn.param.target.id, turn.new_knob_pos);
		return performance_shows_it || songLoader.isLoadingSong();
	}
	/// @brief The popup on the shared shell's stack, over the root scene, as a menu's turn shows it.
	void show_value_popup(const ModTurn& turn, PatchSource source1, PatchSource source2,
	                      const deluge::ui::scenes::overlay::PopupContext& context, uint32_t now_ms) override {
		if (sharedModKnobs().show_value_popup_on_shell(turn, source1, source2, context, now_ms)) {
			ShellRuntime::armTickSoon();
		}
	}
	void value_written() override { deluge::ports::refresh_knob_owner(); }
	void blink_indicator(int32_t knob, bool bipolar) override { indicator_leds::blinkKnobIndicator(knob, bipolar); }
	void stop_blink_indicator(int32_t knob) override { indicator_leds::stopBlinkingKnobIndicator(knob); }
	void indicators_changed() override { refresh_indicators(); }
	void mode_changed() override { refresh_indicators(); }
	/// @brief Only the sidebar, and only while the VU meter is drawn there (`View::modButtonAction`).
	void vu_sidebar_changed() override {
		if (vu_rendered()) {
			uiNeedsRendering(getRootUI(), 0);
		}
	}
	/// @brief The main pads of a timeline view (main's `View::modEncoderAction_existentParam`,
	///        `origin/main:src/deluge/gui/views/view.cpp`).
	void note_tails_changed() override {
		if (deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kSession)) {
			sessionRequestRendering(0xFFFFFFFF, 0); // the rows draw the clips' notes too
		}
		else if (rootIsTimelineView()) {
			uiNeedsRendering(getRootUI(), 0xFFFFFFFF, 0);
		}
	}

	/// @brief A mod button's popup, or a push's with its button held (main's
	/// `ModControllableAudio::displayFilterSettings`
	///        and its siblings): up until the release cancels it.
	void popup_text(std::string_view text) override { (void)deluge::base::notify::notice_popup(text, 0, true); }
	/// @brief A push's setting change (`Sound::modEncoderButtonAction`'s `deluge::base::notify::notice`).
	void notice_text(std::string_view text) override { deluge::base::notify::notice_text(text); }
	/// @brief The song compressor's setting (main's `GlobalEffectable::modEncoderActionForNonExistentParam`).
	void notification(std::string_view title, std::string_view value) override {
		deluge::base::notify::notice_notification(title, value);
	}
	/// @brief The song compressor knob's new position (main's `GlobalEffectable::modEncoderActionForNonExistentParam`'s
	///        `indicator_leds::setKnobIndicatorLevel`).
	void setting_indicator(int32_t knob, int32_t knob_pos) override {
		// Legacy hands its `int` level to the `uint8_t` parameter as it is; 0..128 fits.
		indicator_leds::setKnobIndicatorLevel(static_cast<uint8_t>(knob),
		                                      static_cast<uint8_t>(knob_pos + kKnobPosOffset));
	}
	void popup(deluge::l10n::String string) override {
		deluge::base::notify::notice_string(static_cast<uint16_t>(string));
	}
	/// @brief The release's cancel: whatever the one slot holds.
	void cancel_popup() override { deluge::base::notify::notice_cancel_popup(); }
};

/// The one presentation the root views show through.
RootKnobPresentation root_presentation;

/// @brief The shared knobs, told the song and the root view now, or null when the focus is not in the current song
///        (`View::knobsOnCurrentSong`: such knobs point at nothing).
/// @note `refresh_indicators` runs this from inside `ModKnobs::push` and `ModKnobs::section_button`, through the
///       presentation's `indicators_changed` and `mode_changed`. Those are each gesture's last statement, and the
///       state this re-tells is what the service already holds, so nothing in the gesture reads a changed value.
ModKnobs* knobs_now() {
	refreshKnobsForRoot();
	return deluge::ports::knobs_on_current_song() ? &sharedModKnobs() : nullptr;
}

} // namespace

KnobPresentation& presentation() {
	return root_presentation;
}

void turn(int32_t knob, int32_t offset) {
	if (knob < 0 || knob > base::numeric::kMaxOf<uint8_t>) {
		return;
	}
	const std::optional<deluge::ui::controls::Logical> slot = deluge::ui::controls::map_input(
	    sharedModKnobs().board(), {deluge::ui::controls::Physical::Kind::SlotEncoder, static_cast<uint8_t>(knob)});
	if (!slot) {
		return;
	}
	if (ModKnobs* knobs = knobs_now()) {
		knobs->turn(slot->index, offset, deluge::gui::ui::shellRuntime().nowMs(), root_presentation);
	}
}

void push(uint8_t knob, bool on) {
	const std::optional<deluge::ui::controls::Logical> slot = deluge::ui::controls::map_input(
	    sharedModKnobs().board(), {deluge::ui::controls::Physical::Kind::SlotPress, knob});
	if (!slot) {
		return;
	}
	ModKnobs* knobs = knobs_now();
	if (knobs == nullptr) {
		return;
	}
	const int32_t mode = knobs->mode();
	const bool mode_held =
	    mode >= 0 && Buttons::isButtonPressed(deluge::hid::button::fromXY(modButtonX[mode], modButtonY[mode]));
	knobs->push(slot->index, on,
	            {.shift = Buttons::isShiftButtonPressed(),
	             .learn = Buttons::isButtonPressed(deluge::hid::button::LEARN),
	             .mode_held = mode_held},
	            root_presentation);
}

void mod_button(uint8_t button, bool on) {
	const std::optional<deluge::ui::controls::Logical> section = deluge::ui::controls::map_input(
	    sharedModKnobs().board(), {deluge::ui::controls::Physical::Kind::SectionButton, button});
	if (!section) {
		return;
	}
	if (ModKnobs* knobs = knobs_now()) {
		knobs->section_button(section->index, on, root_presentation);
	}
}

void refresh_indicators() {
	if (getRootUI() == nullptr) {
		return;
	}
	// The automation editor's rings are its own: it redraws them with its screen.
	if (deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kAutomation) && automation_in_automation_editor()) {
		automation_redraw_screen();
		return;
	}
	// Re-published only while kept: publishing a focus a song swap forgot would keep it alive again.
	if (deluge::ports::knobs_on_current_song()) {
		deluge::ports::refresh_knob_owner();
	}
	ModKnobs* knobs = knobs_now();
	if (knobs == nullptr || std::holds_alternative<std::monostate>(knobs->focus().owner)) {
		indicator_leds::clearKnobIndicatorLevels();
		return;
	}
	const bool stuttering = deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering);
	for (int32_t k = 0; k < knobs->board().slots; k++) {
		if (indicator_leds::isKnobIndicatorBlinking(k)) {
			continue;
		}
		const ModKnobs::IndicatorLevel level = ModKnobs::indicator_level(knobs->indicator_info(k), stuttering);
		if (level.declared) {
			indicator_leds::setKnobIndicatorLevel(static_cast<uint8_t>(k), level.level, level.bipolar);
		}
	}
}

std::optional<deluge::project::ParamAddress> knob_address(int32_t knob) {
	const ModKnobs* knobs = knobs_now();
	if (knobs == nullptr) {
		return std::nullopt;
	}
	const std::optional<deluge::project::ParamAddress> address = knobs->knob_address(knob);
	// An engine param its owner always holds, or a cable a paste makes; a MIDI lane only once it is made
	// (the `autoParam` test of main's `View::modEncoderAction`, `origin/main:src/deluge/gui/views/view.cpp`).
	if (address && address->space != deluge::project::ParamSpace::ENGINE
	    && !deluge::ports::host_ports().controls->param_value(*address)) {
		return std::nullopt;
	}
	return address;
}

VuCache& vu_cache() {
	static VuCache cache;
	return cache;
}

void reset_vu_cache() {
	VuCache& cache = vu_cache();
	cache.rendered = false;
	cache.max_y_left = 255;
	cache.max_y_right = 255;
}

bool vu_meter_shows() {
	return deluge::ports::knob_focus().vu_meter
	       && (deluge::ports::knob_mode() == 0 || (deluge::ports::knobs_on_clip_context() && vu_cache().rendered));
}

bool vu_rendered() {
	return vu_cache().rendered;
}

bool update_vu_meter_shown() {
	VuCache& cache = vu_cache();
	cache.rendered = vu_meter_shows();
	if (cache.rendered) {
		// Not drawn into the image a legacy render sends: that render draws it afresh.
		cache.max_y_left = -1;
		cache.max_y_right = -1;
	}
	return cache.rendered;
}

bool render_vu_meter(Color image[][kDisplayWidth + kSideBarWidth]) {
	VuCache& cache = vu_cache();
	if (!vu_meter_shows()) {
		cache.rendered = false;
		return false;
	}
	PadLEDs::renderingLock = true;
	const int32_t left = deluge::ui::widgets::grid::vu_max_row(AudioEngine::approxRMSLevel.l);
	const int32_t right = deluge::ui::widgets::grid::vu_max_row(AudioEngine::approxRMSLevel.r);
	if (!cache.rendered || left != cache.max_y_left || right != cache.max_y_right) {
		cache.max_y_left = left;
		cache.max_y_right = right;
		for (int32_t y = 0; y < kDisplayHeight; y++) {
			Color* const row = &image[y][kDisplayWidth];
			std::fill(row, row + kSideBarWidth, deluge::ui::gfx::colors::black);
			// The left meter in the first sidebar column, the right in the second; a silent one lights nothing.
			if (left != deluge::ui::widgets::grid::kVuSilent && y <= left) {
				row[0] = deluge::ui::widgets::grid::vu_row_colour(y);
			}
			if (right != deluge::ui::widgets::grid::kVuSilent && y <= right) {
				row[1] = deluge::ui::widgets::grid::vu_row_colour(y);
			}
		}
		cache.rendered = true;
		cache.image_changed = true;
	}
	PadLEDs::renderingLock = false;
	return true;
}

void send_vu_meter_if_changed() {
	if (render_vu_meter(PadLEDs::image) && vu_cache().image_changed) {
		vu_cache().image_changed = false;
		PadLEDs::sendOutSidebarColours();
	}
}

} // namespace deluge::gui::ui::root_knobs
