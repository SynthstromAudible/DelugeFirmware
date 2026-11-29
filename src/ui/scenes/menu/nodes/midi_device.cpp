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
/// @brief The per-device MIDI page's hooks and its three MPE items. See `nodes/midi_device.h` for the
///        node table, the legacy mapping and where `whichDirection`/`whichZone` went.

#include "ui/scenes/menu/nodes/midi_device.h"

#include "ui/scenes/l10n_bridge.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h" // MenuState, kMenuDepth
#include "ui/scenes/profile.h"

#include "plugin/types/display_mapping.h"
#include "ui/shell/scene.h" // UiEvent/UiContext/Result -- CustomItem::handle's signature
#include "ui/views/oled/menu.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/list.h"
#include "ui/widgets/oled/text.h"
#include "ui/widgets/oled/values.h"

#include "ui/scenes/bind/ports/midi_devices.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace deluge::ui::scenes::menu::nodes {

namespace {

using bind::MidiDeviceSettings;
using bind::MidiDirection;
using bind::MpeZones;
using deluge::l10n::String;

/// @brief The zone `MenuWalkState::mpe_zone` holds: legacy's `MPE_ZONE_LOWER_NUMBERED_FROM_0` and
///        `MPE_ZONE_UPPER_NUMBERED_FROM_0` (`origin/main:src/deluge/io/midi/midi_device.h`), the zone selector's
///        option order.
enum class MpeZone : uint8_t {
	LOWER = 0, ///< the lower zone, numbered from channel 0
	UPPER = 1, ///< the upper zone, its master on channel 15
};

/// @brief Whether the walk's zone is the lower one.
bool lower_zone(const MenuState& state) {
	return state.walk.mpe_zone == std::to_underlying(MpeZone::LOWER);
}

/// @brief The settings of the device the context names.
/// @return None when it names none, or one the host does not know, or there is no MIDI devices port.
std::optional<MidiDeviceSettings> device_settings(const MenuContext& ctx) {
	if (ctx.ports.midi == nullptr || !ctx.midi_device) {
		return std::nullopt;
	}
	return ctx.ports.midi->settings(ctx.midi_device);
}

/// @brief Read the named device's settings, apply @p change to them, and write them back.
/// @return Whether the host took the write; false, and nothing written, when there is no device to write.
// TODO(c++26): take std::function_ref<void(MidiDeviceSettings&)> once the device's libstdc++ provides it
// (arm-none-eabi GCC 16; 15.2.1 does not).
template <typename Change>
bool edit_device(const MenuContext& ctx, Change change) {
	std::optional<MidiDeviceSettings> settings = device_settings(ctx);
	if (!settings) {
		return false;
	}
	change(*settings);
	return ctx.ports.midi->write(ctx.midi_device, *settings);
}

size_t depth_of(const MenuState& state) {
	return state.depth < kMenuDepth ? state.depth : 0;
}

/// @brief The node on screen, so an item -- which is handed no `Node` of its own -- can draw its
///        own title and name itself as the node a value change belongs to. The same helper
///        `dynamic.cpp`, `nodes/settings.cpp` and `nodes/patch_cables.cpp` keep.
const Node* focused_of(const MenuState& state) {
	return state.depth < kMenuDepth ? state.path[state.depth] : nullptr;
}

/// @brief The select turn on a two-option `Selection`, applied to the cursor in `MenuState::list[depth]` before the
///        page is presented.
///
/// `Enumeration::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/enumeration.cpp`), which `Selection`
/// inherits. The cursor lives in `list[depth]` rather than in `enum_index` for the reason `dynamic.cpp`'s
/// `draw_output_selection` gives: it has to survive the descent into the page the select press opens and the walk back
/// up, which is what legacy's `Selection` value member does.
/// @return Whether the cursor moved.
bool turn_selection(deluge::ui::widgets::oled::OledFrame& f, MenuState& state, int32_t count) {
	const size_t d = depth_of(state);
	int32_t index = state.list[d].cursor;
	const bool changed = step_option(f, index, count);
	state.list[d].cursor = static_cast<int16_t>(index);
	return changed;
}

/// @brief Draw a selector's page through `menu_enum` and report this tick's turn on its `Response`.
deluge::ui::widgets::core::Response draw_selection(deluge::ui::widgets::oled::OledFrame& f, MenuState& state,
                                                   const deluge::ui::views::oled::MenuEnum& page, bool changed) {
	const size_t d = depth_of(state);
	state.tick.render_resp = deluge::ui::views::oled::menu_enum(f, page, state.list[d], state.scroll[d]);
	state.tick.render_resp.changed = changed;
	return state.tick.render_resp;
}

/// @brief The node's title.
std::string_view node_title(const MenuState& state, deluge::ui::shell::TextScratch& scratch) {
	const Node* node = focused_of(state);
	return node != nullptr ? deluge_profile().text_or_digits(node->title, scratch) : std::string_view{};
}

/// @brief The cursor, clamped into @p count options.
uint8_t chosen(const MenuState& state, int32_t count) {
	const size_t d = depth_of(state);
	return static_cast<uint8_t>(std::clamp<int32_t>(state.list[d].cursor, 0, count - 1));
}

/// @brief `beginSession`'s forward arm for both MPE selectors: reset the cursor to option 0.
///
/// `DirectionSelector::beginSession` (`origin/main:src/deluge/gui/menu_item/mpe/direction_selector.cpp`) and
/// `ZoneSelector::beginSession` (`origin/main:src/deluge/gui/menu_item/mpe/zone_selector.cpp`) assign their member only
/// when `navigatedBackwardFrom == nullptr`, and `MenuScene::ascend()` never runs `on_focus` at all
/// (`src/ui/scenes/README.md`, "`on_focus` is the forward arm only"). That is the same condition one hop earlier for
/// the path that matters here -- the walk back up from the page this item chained to keeps the cursor rather than
/// resetting it.
///
/// **Not "only on a descent", though:** `enter_leaf` also runs `on_focus`
/// for `FocusCause::NoRowPress` -- `open()`, a `SceneId` deep link, the shortcut-pad jump,
/// `restore_state` rebuilding a saved path -- for any item whose `on_focus_is_press()` is false, as
/// these two are. Only the *ascend* path is excluded. That is right here and needs no
/// `on_focus_is_press`: legacy runs `beginSession` on all of those too
/// (`SoundEditor::focusRegained` -> `beginScreen`), and this hook writes no model state, only a
/// cursor and a `MenuState` selection.
///
/// Both legacy zero values are 0 -- `MIDI_DIRECTION_INPUT_TO_DELUGE` (`io/midi/midi_device.h`)
/// and `MPE_ZONE_LOWER_NUMBERED_FROM_0`.
void focus_selection(MenuState& state) {
	const size_t d = depth_of(state);
	state.list[d] = deluge::ui::widgets::core::ListState{};
	state.scroll[d] = deluge::ui::widgets::core::ScrollText{};
}

/// @brief `ZoneNumMemberChannels::getPort()` (`origin/main:src/deluge/gui/menu_item/mpe/zone_num_member_channels.cpp`):
///        the current cable's `ports[directionSelectorMenu.whichDirection]`, as that port's zones.
/// @return The direction's index into `MidiDeviceSettings::zones`.
size_t direction_of(const MenuState& state) {
	return std::to_underlying(state.walk.mpe_direction != 0 ? MidiDirection::OUT : MidiDirection::IN);
}

/// @brief The zones of the port the two MPE selectors name.
/// @return None when no device is selected (see `nodes/midi_device.h`'s note on the guard).
std::optional<MpeZones> mpe_zones(const MenuContext& ctx, const MenuState& state) {
	const std::optional<MidiDeviceSettings> settings = device_settings(ctx);
	if (!settings) {
		return std::nullopt;
	}
	return settings->zones[direction_of(state)];
}

} // namespace

IntRange mpe_zone_channels_range(const MenuContext& ctx, const MenuState& state) {
	// `ZoneNumMemberChannels::getMaxValue()` (`origin/main:src/deluge/gui/menu_item/mpe/zone_num_member_channels.cpp`),
	// transcribed statement for statement. The minimum is `Number::getMinValue`'s 0.
	const std::optional<MpeZones> port = mpe_zones(ctx, state);
	if (!port) {
		return IntRange{0, 0, 1};
	}
	// "This limits it so we don't eat into the other zone" (`ZoneNumMemberChannels::getMaxValue`
	// (`origin/main:src/deluge/gui/menu_item/mpe/zone_num_member_channels.cpp`)).
	int32_t num_channels_available = lower_zone(state) ? port->upper_last_member : 15 - port->lower_last_member;

	int32_t num_member_channels_available = num_channels_available - 1;
	if (num_member_channels_available < 0) {
		num_member_channels_available = 0;
	}
	if (num_member_channels_available == 14) {
		num_member_channels_available = 15;
	}
	return IntRange{0, num_member_channels_available, 1};
}

int32_t mpe_zone_channels_value(const MenuContext& ctx, const MenuState& state) {
	// `ZoneNumMemberChannels::readCurrentValue()`
	// (`origin/main:src/deluge/gui/menu_item/mpe/zone_num_member_channels.cpp`).
	const std::optional<MpeZones> port = mpe_zones(ctx, state);
	if (!port) {
		return 0;
	}
	return lower_zone(state) ? port->lower_last_member : 15 - port->upper_last_member;
}

// ---------------------------------------------------------------------------------------------
// The per-device binding family. Every hook here reads and writes the device `MenuContext::midi_device` names, through
// the MIDI devices port, and nothing else; see `nodes/midi_device.h` on why none reads 0 and writes nothing.

int32_t get_device_velocity_to_level(const MenuContext& ctx) {
	// `DefaultVelocityToLevel::readCurrentValue`
	// (`origin/main:src/deluge/gui/menu_item/midi/default_velocity_to_level.h`).
	const std::optional<MidiDeviceSettings> settings = device_settings(ctx);
	if (!settings) {
		return 0;
	}
	return static_cast<int32_t>(
	    ((static_cast<int64_t>(settings->velocity_to_level) * plugin::kMaxMenuSteps + 536870912) >> 30));
}

void set_device_velocity_to_level(const MenuContext& ctx, int32_t value) {
	// `DefaultVelocityToLevel::writeCurrentValue`: the device's default, then every input on it takes it, by the
	// app's Edit through the sound port (none for a song the app does not play).
	const bool written = edit_device(ctx, [value](MidiDeviceSettings& s) {
		s.velocity_to_level = static_cast<int32_t>(value * (2147483648 / (plugin::kMaxMenuSteps * 2)));
	});
	if (written && ctx.ports.sound_writes != nullptr) {
		(void)ctx.ports.sound_writes->velocity_to_level_everywhere(ctx.midi_device);
	}
}

int32_t get_device_send_clock(const MenuContext& ctx) {
	// `DeviceSendClock::readCurrentValue` (`origin/main:src/deluge/gui/menu_item/midi/device_send_clock.h`).
	const std::optional<MidiDeviceSettings> settings = device_settings(ctx);
	return settings && settings->send_clock ? 1 : 0;
}

void set_device_send_clock(const MenuContext& ctx, int32_t value) {
	// `DeviceSendClock::writeCurrentValue`.
	(void)edit_device(ctx, [value](MidiDeviceSettings& s) { s.send_clock = value != 0; });
}

int32_t get_device_receive_clock(const MenuContext& ctx) {
	// `DeviceReceiveClock::readCurrentValue` (`origin/main:src/deluge/gui/menu_item/midi/device_receive_clock.h`).
	const std::optional<MidiDeviceSettings> settings = device_settings(ctx);
	return settings && settings->receive_clock ? 1 : 0;
}

void set_device_receive_clock(const MenuContext& ctx, int32_t value) {
	// `DeviceReceiveClock::writeCurrentValue`.
	(void)edit_device(ctx, [value](MidiDeviceSettings& s) { s.receive_clock = value != 0; });
}

int32_t get_device_is_relative(const MenuContext& ctx) {
	// `DeviceIsRelative::readCurrentValue` (`origin/main:src/deluge/gui/menu_item/midi/device_is_relative.h`).
	const std::optional<MidiDeviceSettings> settings = device_settings(ctx);
	return settings && settings->relative ? 1 : 0;
}

void set_device_is_relative(const MenuContext& ctx, int32_t value) {
	// `DeviceIsRelative::writeCurrentValue`.
	(void)edit_device(ctx, [value](MidiDeviceSettings& s) { s.relative = value != 0; });
}

int32_t get_device_send_thru(const MenuContext& ctx) {
	const std::optional<MidiDeviceSettings> settings = device_settings(ctx);
	return settings && settings->thru ? 1 : 0;
}

void set_device_send_thru(const MenuContext& ctx, int32_t value) {
	(void)edit_device(ctx, [value](MidiDeviceSettings& s) { s.thru = value != 0; });
}

// ---------------------------------------------------------------------------------------------
// `mpe::DirectionSelector` (`origin/main:src/deluge/gui/menu_item/mpe/direction_selector.cpp`)

void MpeDirectionItem::on_focus(const MenuContext& /*ctx*/, MenuState& state) const {
	focus_selection(state);
	// `DirectionSelector::beginSession` (`origin/main:src/deluge/gui/menu_item/mpe/direction_selector.cpp`).
	state.walk.mpe_direction = std::to_underlying(MidiDirection::IN);
}

deluge::ui::views::oled::MenuEnum MpeDirectionItem::present(const MenuState& state, OptionWords& words) const {
	// `DirectionSelector::getTitle()` (`origin/main:src/deluge/gui/menu_item/mpe/direction_selector.h`) -- computed
	// from the value, which is why this item cannot be a data node with a static `Node::title`.
	const uint8_t direction = chosen(state, 2);
	// `DirectionSelector::getOptions` (`origin/main:src/deluge/gui/menu_item/mpe/direction_selector.h`).
	words.names[0] = deluge::ui::scenes::text_lookup(sid(String::STRING_FOR_IN));
	words.names[1] = deluge::ui::scenes::text_lookup(sid(String::STRING_FOR_OUT));
	return {.title = deluge::ui::scenes::text_lookup(
	            sid(direction != 0 ? String::STRING_FOR_MPE_OUTPUT : String::STRING_FOR_MPE_INPUT)),
	        .index = direction,
	        .names = std::span<const std::string_view>{words.names.data(), 2}};
}

deluge::ui::widgets::core::Response MpeDirectionItem::draw(deluge::ui::widgets::oled::OledFrame& f,
                                                           const MenuContext& /*ctx*/, MenuState& state) const {
	const bool changed = turn_selection(f, state, 2);
	OptionWords words;
	(void)draw_selection(f, state, present(state, words), changed);

	// `writeCurrentValue` (`origin/main:src/deluge/gui/menu_item/mpe/direction_selector.h`):
	// `whichDirection = getValue()`. A legacy `Value` writes on every encoder move, not only on the press, and
	// `ZoneNumMemberChannels` reads the member -- so this republishes every frame, exactly as `SourceSelectionItem`
	// does for `MenuWalkState::patch_source` (`ui/scenes/menu/nodes/patch_cables.cpp`).
	state.walk.mpe_direction = chosen(state, 2);
	return state.tick.render_resp;
}

deluge::ui::shell::Result MpeDirectionItem::handle(const deluge::ui::shell::UiEvent& /*event*/,
                                                   const deluge::ui::shell::UiContext& /*ui_ctx*/,
                                                   const MenuContext& /*ctx*/, MenuState& /*state*/) const {
	return {};
}

// ---------------------------------------------------------------------------------------------
// `mpe::ZoneSelector` (`origin/main:src/deluge/gui/menu_item/mpe/zone_selector.cpp`)

void MpeZoneItem::on_focus(const MenuContext& /*ctx*/, MenuState& state) const {
	focus_selection(state);
	// `ZoneSelector::beginSession` (`origin/main:src/deluge/gui/menu_item/mpe/zone_selector.cpp`).
	state.walk.mpe_zone = std::to_underlying(MpeZone::LOWER);
}

deluge::ui::views::oled::MenuEnum MpeZoneItem::present(const MenuState& state, OptionWords& words) const {
	// `ZoneSelector::getOptions` (`origin/main:src/deluge/gui/menu_item/mpe/zone_selector.h`).
	words.names[0] = deluge::ui::scenes::text_lookup(sid(String::STRING_FOR_LOWER_ZONE));
	words.names[1] = deluge::ui::scenes::text_lookup(sid(String::STRING_FOR_UPPER_ZONE));
	// `ZoneSelector` has no name and no `getTitle()`, so legacy's title is empty: the separator alone.
	return {.title = {}, .index = chosen(state, 2), .names = std::span<const std::string_view>{words.names.data(), 2}};
}

deluge::ui::widgets::core::Response MpeZoneItem::draw(deluge::ui::widgets::oled::OledFrame& f,
                                                      const MenuContext& /*ctx*/, MenuState& state) const {
	const bool changed = turn_selection(f, state, 2);
	OptionWords words;
	(void)draw_selection(f, state, present(state, words), changed);

	state.walk.mpe_zone =
	    chosen(state, 2); // `writeCurrentValue` (`origin/main:src/deluge/gui/menu_item/mpe/zone_selector.h`)
	return state.tick.render_resp;
}

deluge::ui::shell::Result MpeZoneItem::handle(const deluge::ui::shell::UiEvent& /*event*/,
                                              const deluge::ui::shell::UiContext& /*ui_ctx*/,
                                              const MenuContext& /*ctx*/, MenuState& /*state*/) const {
	return {};
}

// ---------------------------------------------------------------------------------------------
// `mpe::ZoneNumMemberChannels` (`origin/main:src/deluge/gui/menu_item/mpe/zone_num_member_channels.cpp`)

void MpeZoneChannelsItem::on_focus(const MenuContext& ctx, MenuState& state) const {
	// `Number::beginSession` -> `readCurrentValue()`. A `Kind::Custom` node's `enter_leaf` does not
	// seed `MenuState::edit_int` (there is no `Binding` to read), so the item does it here -- the
	// one hook that stands for `beginSession`.
	state.edit_int = mpe_zone_channels_value(ctx, state);
}

void MpeZoneChannelsItem::on_reread(const MenuContext& ctx, MenuState& state) const {
	// `ZoneNumMemberChannels::readCurrentValue`.
	state.edit_int = mpe_zone_channels_value(ctx, state);
}

deluge::ui::views::oled::MenuInt MpeZoneChannelsItem::present(const MenuContext& ctx, const MenuState& state,
                                                              deluge::ui::shell::TextScratch& title) const {
	// `IntegerWithOff::drawPixelsForOled` (`origin/main:src/deluge/gui/menu_item/integer.cpp`): the huge centred
	// number, or "OFF" at 0.
	return {.title = node_title(state, title),
	        .value = state.edit_int,
	        .range = mpe_zone_channels_range(ctx, state),
	        .look = deluge::ui::widgets::oled::IntLook{.off_at_zero = true}};
}

deluge::ui::widgets::core::Response MpeZoneChannelsItem::draw(deluge::ui::widgets::oled::OledFrame& f,
                                                              const MenuContext& ctx, MenuState& state) const {
	// `Integer::selectEncoderAction` on the select encoder, applied before the value is drawn, as
	// `MenuScene::draw_screen` applies a leaf's.
	f.claim_turn();
	const deluge::ui::widgets::oled::Range range = mpe_zone_channels_range(ctx, state);
	const int32_t offset = deluge::ui::widgets::oled::select_offset(f.turn(), f.shift());
	const int32_t next =
	    offset != 0 ? deluge::ui::widgets::oled::step_int(state.edit_int, offset, range) : state.edit_int;
	const bool changed = next != state.edit_int;
	if (changed) {
		state.edit_int = next;
		f.gate().request_repaint();
		state.tick.value_changed = true;
		state.tick.value_node = focused_of(state);
	}
	// The select press that leaves the item (`MenuItem::selectButtonPress` returning nullptr -> `goUpOneLevel`) is
	// `menu_int`'s to report.
	deluge::ui::shell::TextScratch title;
	state.tick.render_resp =
	    deluge::ui::views::oled::menu_int(f, present(ctx, state, title), state.scroll[depth_of(state)]);
	state.tick.render_resp.changed = changed;
	return state.tick.render_resp;
}

void MpeZoneChannelsItem::commit(const MenuContext& ctx, MenuState& state) const {
	// `ZoneNumMemberChannels::writeCurrentValue`
	// (`origin/main:src/deluge/gui/menu_item/mpe/zone_num_member_channels.cpp`).
	// The zone, then -- the host's half of the same write -- the recount, the save mark and, for an output, the MCM
	// message that tells the device about its zone: "If this was for an output, we transmit an MCM message to tell the
	// device about our MPE zone for the MIDI they'll be receiving from us."
	const size_t direction = direction_of(state);
	(void)edit_device(ctx, [&](MidiDeviceSettings& s) {
		MpeZones& port = s.zones[direction];
		if (lower_zone(state)) {
			port.lower_last_member = static_cast<uint8_t>(state.edit_int);
		}
		else {
			port.upper_last_member = static_cast<uint8_t>(15 - state.edit_int);
		}
	});
}

deluge::ui::shell::Result MpeZoneChannelsItem::handle(const deluge::ui::shell::UiEvent& /*event*/,
                                                      const deluge::ui::shell::UiContext& /*ui_ctx*/,
                                                      const MenuContext& /*ctx*/, MenuState& /*state*/) const {
	return {};
}

ValueText midi_device_title(const MenuContext& ctx, int32_t, ValueTextUse use, std::span<char> out) {
	if (use != ValueTextUse::Title || ctx.ports.midi == nullptr || !ctx.midi_device) {
		return kValueTextFallback;
	}
	const std::string_view name = ctx.ports.midi->name(ctx.midi_device);
	const size_t n = std::min(name.size(), out.size());
	std::copy_n(name.begin(), n, out.begin());
	return ValueText{.length = n};
}

} // namespace deluge::ui::scenes::menu::nodes
