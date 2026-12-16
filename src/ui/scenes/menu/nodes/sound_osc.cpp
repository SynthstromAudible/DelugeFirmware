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
/// @brief The oscillator subtree's `get`/`set` hooks, the `kPending` placeholder's two members, and
///        the exported root span. The `Node` literals are in `sound_osc.h`.

#include "ui/scenes/menu/nodes/sound_osc.h"
#include "gui/l10n/strings.h"
#include "instruments/classic/sound_state.h"
#include "ui/shell/profile.h"
#include "ui/views/oled/menu.h"

#include "ui/scenes/l10n_bridge.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h" // MenuState, for the placeholder `CustomItem`
#include "ui/scenes/profile.h"

#include "ui/shell/scene.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/text.h"

#include "instruments/classic/state_access.h"
#include "instruments/classic/words.h"
#include "ui/scenes/bind/ports/sound_writes.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace deluge::ui::scenes::menu::nodes {

using deluge::l10n::String;

// ---------------------------------------------------------------------------------------------
// The placeholder for the four bespoke items. See `sound_osc.h`'s note.

deluge::ui::widgets::core::Response PendingCustom::draw(deluge::ui::widgets::oled::OledFrame& f,
                                                        const MenuContext& /*ctx*/, MenuState& state) const {
	// Deliberately the same "honest placeholder" `MenuScene`'s own unimplemented-kind arm draws
	// (`MenuScene::draw_screen`'s last arm, `views::oled::menu_title`): the user sees which item they are on rather
	// than the previous screen.
	deluge::ui::shell::TextScratch scratch;
	deluge::ui::views::oled::menu_title(f, present(state, scratch));
	return state.tick.render_resp;
}

deluge::ui::shell::Result PendingCustom::handle(const deluge::ui::shell::UiEvent& /*event*/,
                                                const deluge::ui::shell::UiContext& /*ui_ctx*/,
                                                const MenuContext& /*ctx*/, MenuState& /*state*/) const {
	return {};
}

namespace {

// ---------------------------------------------------------------------------------------------
// `osc::Type` (`origin/main:src/deluge/gui/menu_item/osc/type.h`).

// ---------------------------------------------------------------------------------------------
// `sample::Transpose` (`origin/main:src/deluge/gui/menu_item/sample/transpose.h`) -- "this is actually the
// Oscillator transpose" (`origin/main:src/deluge/gui/menu_item/sample/transpose.h`).

/// @brief `computeCurrentValueForTranspose` (`util/value_scaling.cpp`).
constexpr int32_t transpose_to_menu(int32_t transpose, int32_t cents) {
	return transpose * 100 + cents;
}

/// @brief Does source @p id of a sound in @p state take its transpose in its range? A sample source with ranges does,
///        unless the sound is FM (`Transpose::readCurrentValue` in
///        `origin/main:src/deluge/gui/menu_item/sample/transpose.h`).
bool transposes_in_range(const deluge::instruments::classic::SoundState& state,
                         deluge::instruments::classic::SourceId id) {
	using namespace deluge::instruments::classic;
	return !source_ranges(state, id).empty() && synth_mode(state) != SynthMode::Fm
	       && source_type(state, id) == OscType::Sample;
}

int32_t get_osc_transpose(const MenuContext& ctx, uint8_t index) {
	const deluge::instruments::classic::SoundState* state =
	    ctx.ports.sound != nullptr && ctx.addresses.slot ? ctx.ports.sound->sound_state(*ctx.addresses.slot) : nullptr;
	if (state == nullptr) {
		return 0;
	}
	const auto id = static_cast<deluge::instruments::classic::SourceId>(index);
	if (transposes_in_range(*state, id)) {
		const std::vector<synth::SourceRange> ranges = deluge::instruments::classic::source_ranges(*state, id);
		// The selected range when the menu is on this very source, else range 0.
		const size_t r =
		    ctx.source_index == index && ctx.range_index >= 0 && static_cast<size_t>(ctx.range_index) < ranges.size()
		        ? static_cast<size_t>(ctx.range_index)
		        : 0;
		return transpose_to_menu(ranges[r].tuning.transpose, ranges[r].tuning.cents);
	}
	const deluge::instruments::classic::Tuning tuning = deluge::instruments::classic::source_tuning(*state, id);
	return transpose_to_menu(tuning.transpose, tuning.cents);
}

void set_osc_transpose(const MenuContext& ctx, int32_t value, uint8_t index) {
	// `sample::Transpose::writeCurrentValue` (`origin/main:src/deluge/gui/menu_item/sample/transpose.h`): a sample
	// source's transpose is its range's -- the selected one, or range 0 in the kit sweep -- and any other source's is
	// its own setting; the host decides per sound. Legacy's affect-entire test here is `soundEditor.editingKit()`, not
	// the `editingKitRow()` every other item uses; `bindings::writes_whole_kit` is the latter, so on a kit-global-FX
	// context this writes one target where legacy swept the kit. Unreachable in practice (the oscillator menus are not
	// reachable from the kit-global-FX root).
	if (ctx.ports.sound_writes == nullptr) {
		return;
	}
	bind::Addresses where = ctx.addresses;
	where.affect_entire = bindings::writes_whole_kit(ctx);
	const std::optional<uint16_t> range = ctx.source_index == index && ctx.range_index >= 0
	                                          ? std::optional{static_cast<uint16_t>(ctx.range_index)}
	                                          : std::nullopt;
	(void)ctx.ports.sound_writes->write_source_transpose(where, index, range, value);
}

// ---------------------------------------------------------------------------------------------
// `osc::RetriggerPhase` (`origin/main:src/deluge/gui/menu_item/osc/retrigger_phase.h`).

// ---------------------------------------------------------------------------------------------
// The FM modulator items.

constexpr const Node* kRoots[] = {&recorder, &source0, &source1, &modulator0, &modulator1, &osc_mixer};

} // namespace

// ---------------------------------------------------------------------------------------------
// The hooks `sound_osc.h`'s macros declared, each forwarding its baked-in source index.

#define DELUGE_OSC_SOURCE_HOOKS(i)                                                                                     \
	int32_t get_source##i##_transpose(const MenuContext& ctx) {                                                        \
		return get_osc_transpose(ctx, (i));                                                                            \
	}                                                                                                                  \
	void set_source##i##_transpose(const MenuContext& ctx, int32_t v) {                                                \
		set_osc_transpose(ctx, v, (i));                                                                                \
	}

DELUGE_OSC_SOURCE_HOOKS(0)
DELUGE_OSC_SOURCE_HOOKS(1)

#undef DELUGE_OSC_SOURCE_HOOKS

const std::span<const Node* const> kSoundOscChildren{kRoots};

} // namespace deluge::ui::scenes::menu::nodes
