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
/// @brief `MidiCommandItem`'s members. See `nodes/midi_command.h`.

#include "ui/scenes/menu/nodes/midi_command.h"

#include "gui/l10n/strings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/node.h"
#include "ui/shell/scene.h"
#include "ui/views/oled/menu_midi.h"

#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/scenes/profile.h"

#include "ui/scenes/bind/ports/learn_sink.h"
#include "ui/scenes/bind/ports/midi_devices.h"

#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"

#include "ui/shell/profile.h"

#include "project/device_settings.h"
#include "project/midi_channels.h"
#include "project/midi_command.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/oled/frame.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace deluge::ui::scenes::menu::nodes {

namespace {

using deluge::l10n::String;
using deluge::project::kFirstCcChannel;
using deluge::project::kFirstProgramChangeChannel;

/// @brief `l10n::get(id)` through the profile's own table.
std::string_view text_of(String id, deluge::ui::shell::TextScratch& scratch) {
	return deluge_profile().text_or_digits(sid(id), scratch);
}

} // namespace

deluge::ui::views::oled::MenuMidiCommand MidiCommandItem::present(const MenuContext& ctx, const MenuState& state,
                                                                  CommandText& text) const {
	const Node* node = state.depth < kMenuDepth ? state.path[state.depth] : nullptr;
	deluge::ui::views::oled::MenuMidiCommand m{
	    .title = node != nullptr ? deluge_profile().text_or_digits(node->title, text.title) : std::string_view{},
	    .unassigned = text_of(String::STRING_FOR_COMMAND_UNASSIGNED, text.unassigned)};

	// A context with no MIDI devices port has no binding to show: the command reads as unassigned.
	std::optional<bind::LearnedBinding> command =
	    ctx.ports.midi != nullptr ? ctx.ports.midi->global_command(command_) : std::nullopt;
	if (!command || !command->channel_or_zone) {
		return m; // a command is learned only with its channel, as `LearnedMIDI::containsSomething` has it
	}
	m.assigned = true;

	// Row 0: the display name of the device the binding names, or "ANY MIDI DEVICE" for a binding with none.
	m.device = command->device ? ctx.ports.midi->name(*command->device)
	                           : text_of(String::STRING_FOR_ANY_MIDI_DEVICE, text.device);

	// Row 1: the channel or MPE zone. The "great CC channel hack" is that `channel_or_zone` carries the message type in
	// its high range (`kFirstCcChannel`, `kFirstProgramChangeChannel` -- `project/midi_command.h`), so the printed
	// channel is the stored value minus whichever band it falls in, plus one for 1-based display.
	//
	// The two MPE-zone arms are live, not defensive: the dispatch (`PlaybackHandler::dispatchReceivedMidi`,
	// `playback/playback_handler.cpp`) finds the channel's zone on the input port and its learn receiver passes the
	// zone to `noteOnReceivedForMidiLearn`, so a note-on learn from an MPE-configured input port really does store
	// `MIDI_CHANNEL_MPE_LOWER_ZONE`/`UPPER_ZONE` here. A CC's channel is resolved the same way.
	const int32_t channel = *command->channel_or_zone;
	int32_t band = 0;
	if (channel >= kFirstProgramChangeChannel) {
		band = kFirstProgramChangeChannel;
	}
	else if (channel >= kFirstCcChannel) {
		band = kFirstCcChannel;
	}
	if (channel == project::kMidiChannelLowerZone) {
		m.channel = text_of(String::STRING_FOR_MPE_LOWER_ZONE, text.channel);
	}
	else if (channel == project::kMidiChannelUpperZone) {
		m.channel = text_of(String::STRING_FOR_MPE_UPPER_ZONE, text.channel);
	}
	else {
		m.channel = text_of(String::STRING_FOR_CHANNEL, text.channel);
		m.channel_number = channel + 1 - band;
	}

	// Row 2: which kind of message, and its number. "Note"/"CC"/"PC" are bare literals in legacy too -- they are not
	// in the string table.
	m.kind = band == kFirstProgramChangeChannel ? std::string_view{"PC"}
	         : band == kFirstCcChannel          ? std::string_view{"CC"}
	                                            : std::string_view{"Note"};
	m.number = command->note_or_cc.value_or(project::MidiCommand::kNone);
	return m;
}

deluge::ui::widgets::core::Response MidiCommandItem::draw(deluge::ui::widgets::oled::OledFrame& f,
                                                          const MenuContext& ctx, MenuState& state) const {
	// The device row side-scrolls with the menu's own per-depth `ScrollText` (`MenuState::scroll`), which nothing else
	// on this screen uses. A leaf's select press leaves the item -- `MenuItem::selectButtonPress`'s `return nullptr`
	// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`); `menu_midi_command` reports it.
	CommandText text;
	state.tick.render_resp = deluge::ui::views::oled::menu_midi_command(
	    f, present(ctx, state, text), state.scroll[state.depth < kMenuDepth ? state.depth : 0]);
	return state.tick.render_resp;
}

deluge::ui::shell::Result MidiCommandItem::handle(const deluge::ui::shell::UiEvent& event,
                                                  const deluge::ui::shell::UiContext& /*ui_ctx*/,
                                                  const MenuContext& ctx, MenuState& /*state*/) const {
	// `Command::selectEncoderAction` (`origin/main:src/deluge/gui/menu_item/midi/command.cpp`): *any* select-encoder
	// motion unlearns the command, in either direction -- the item has no value to walk, so legacy spends the encoder
	// on "forget this". `owned_input` leaves the turn unclaimed so that it arrives here, and taking it keeps the scene
	// from also acting on it. `midi::Command` has no `buttonAction`/`padAction` override, and MIDI learn reaches the
	// item through `MenuLearn::offer`, which calls the learn members below.
	using deluge::ui::shell::UiEvent;
	if (event.kind != UiEvent::Kind::Encoder || event.encoder != deluge::ui::widgets::core::EncoderRole::Select
	    || event.delta == 0) {
		return {};
	}
	if (ctx.ports.learn != nullptr) {
		ctx.ports.learn->learn_global(command_, std::nullopt);
	}
	deluge::base::notify::dirty().raise(deluge::base::notify::Dirty::Oled);
	return {.handled = true};
}

bool MidiCommandItem::learn_note_on(const MenuContext& ctx, deluge::midi::DeviceId device, int32_t channel,
                                    int32_t note) const {
	// `Command::learnNoteOn` (`origin/main:src/deluge/gui/menu_item/midi/command.cpp`), minus its display arm:
	// `MenuLearn` pops or redraws (`nodes/midi_command.h`'s note). A device the MIDI devices port does not know learns
	// nothing.
	if (ctx.ports.learn == nullptr || ctx.ports.midi == nullptr || !ctx.ports.midi->settings(device)) {
		return false;
	}
	ctx.ports.learn->learn_global(command_, bind::LearnedBinding{.device = device,
	                                                             .channel_or_zone = static_cast<uint8_t>(channel),
	                                                             .note_or_cc = static_cast<uint8_t>(note)});
	deluge::base::notify::dirty().raise(deluge::base::notify::Dirty::Oled);
	return true;
}

bool MidiCommandItem::learn_cc(const MenuContext& ctx, deluge::midi::DeviceId device, int32_t channel, int32_t cc,
                               int32_t value) const {
	// `Command::learnCC` (`origin/main:src/deluge/gui/menu_item/midi/command.cpp`): a zero-valued CC is the release
	// half of a momentary controller and binds nothing; the menu still uses the message, as `SoundEditor` does.
	if (value != 0) {
		return learn_note_on(ctx, device, channel + kFirstCcChannel, cc);
	}
	return false;
}

bool MidiCommandItem::learn_program_change(const MenuContext& ctx, deluge::midi::DeviceId device, int32_t channel,
                                           int32_t program) const {
	// `Command::learnProgramChange` (`origin/main:src/deluge/gui/menu_item/midi/command.cpp`). FILL is the one command
	// a program change cannot drive -- it is a momentary hold, and a PC has no off half -- so legacy refuses it with a
	// popup; the menu still uses the message, as `SoundEditor::pcReceivedForMidiLearn` does.
	if (command_ == deluge::project::GlobalCommand::FILL) {
		deluge::base::notify::notice_string(sid(String::STRING_FOR_CANT_LEARN_PC));
		return false;
	}
	return learn_note_on(ctx, device, channel + kFirstProgramChangeChannel, program);
}

bool MidiCommandItem::unlearn(const MenuContext& ctx) const {
	// `Command::unlearnAction`.
	if (ctx.ports.learn == nullptr) {
		return false;
	}
	ctx.ports.learn->learn_global(command_, std::nullopt);
	deluge::base::notify::dirty().raise(deluge::base::notify::Dirty::Oled);
	return true;
}

} // namespace deluge::ui::scenes::menu::nodes
