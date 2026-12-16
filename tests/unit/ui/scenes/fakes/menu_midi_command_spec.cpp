/// @file
/// @brief A global MIDI command's learn item (`menu/nodes/midi_command.cpp`) over the learn and MIDI devices
///        fakes: what it learns, from which device, and what it refuses.

#include "gui/l10n/l10n.h"
#include "gui/l10n/language.h"
#include "gui/l10n/strings.h"
#include "ui/scenes/bind/ports/midi_devices.h"
#include "ui/scenes/l10n_bridge.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/nodes/detail.h"
#include "ui/scenes/menu/nodes/midi_command.h"

#include "midi/device_id.h"
#include "project/device_settings.h"
#include "project/midi_channels.h"
#include "project/midi_command.h"

#include "fakes.h"

#include "support/printers/learned_binding_printer.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "ui/views/oled/menu_midi.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::project::GlobalCommand;
using deluge::ui::scenes::bind::LearnedBinding;
using deluge::ui::scenes::bind::test::FakeHost;
using deluge::ui::scenes::bind::test::RecordingLearnSink;
using deluge::ui::scenes::menu::MenuContext;
using Call = RecordingLearnSink::Call;

namespace nodes = deluge::ui::scenes::menu::nodes;

namespace {

/// A hosted USB device the MIDI devices fake knows, so a learn from it is kept.
constexpr deluge::midi::DeviceId kHosted = deluge::midi::kFirstHosted;

/// @brief A context binding only @p host's ports, as the settings root binds them with no song.
MenuContext context_over(FakeHost& host) {
	MenuContext ctx{};
	ctx.ports = host.ports();
	return ctx;
}

/// @brief What @p item's page shows for @p binding (none: unlearned), presented over @p host.
deluge::ui::views::oled::MenuMidiCommand presented(FakeHost& host, const nodes::MidiCommandItem& item,
                                                   std::optional<LearnedBinding> binding, nodes::CommandText& text,
                                                   bool with_port = true) {
	deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
	if (binding) {
		host.midi.globals[item.command()] = *binding;
	}
	MenuContext ctx = context_over(host);
	if (!with_port) {
		ctx.ports.midi = nullptr;
	}
	deluge::ui::scenes::menu::MenuState state{};
	return item.present(ctx, state, text);
}

std::string word(deluge::l10n::String id) {
	return std::string{deluge::ui::scenes::text_lookup(nodes::sid(id))};
}

} // namespace

// clang-format off
describe menu_midi_command("scenes::menu::nodes::MidiCommandItem -- a global command's learn", ${
	it("learns a note-on onto its command with the device, the channel and the note it came with", _ {
		FakeHost host;
		host.midi.connect(kHosted, "HOSTED");
		const MenuContext ctx = context_over(host);
		expect(nodes::kMidiCommandPlayItem.learn_note_on(ctx, kHosted, 3, 60)).to_be_true();
		const LearnedBinding want{.device = kHosted, .channel_or_zone = 3, .note_or_cc = 60};
		expect(host.learn.calls.size()).to_equal(size_t{1});
		if (host.learn.calls.size() == 1) {
			expect(host.learn.calls[0].kind).to_equal(Call::Kind::LEARN_GLOBAL);
			expect(host.learn.calls[0].global).to_equal(GlobalCommand::PLAY);
			expect(host.learn.calls[0].binding).to_equal(std::optional{want});
		}
		expect(host.midi.global_command(GlobalCommand::PLAY)).to_equal(std::optional{want});
	});

	it("learns nothing from a device the MIDI devices port does not know", _ {
		FakeHost host;
		const MenuContext ctx = context_over(host);
		expect(nodes::kMidiCommandPlayItem.learn_note_on(ctx, kHosted, 3, 60)).to_be_false();
		expect(host.learn.calls.size()).to_equal(size_t{0});
	});

	it("learns a CC in the CC band, and nothing from its zero-valued release", _ {
		FakeHost host;
		const MenuContext ctx = context_over(host);
		expect(nodes::kMidiCommandRecordItem.learn_cc(ctx, deluge::midi::kDin, 2, 20, 0)).to_be_false();
		expect(host.learn.calls.size()).to_equal(size_t{0});
		expect(nodes::kMidiCommandRecordItem.learn_cc(ctx, deluge::midi::kDin, 2, 20, 127)).to_be_true();
		const LearnedBinding cc{.device = deluge::midi::kDin,
		                        .channel_or_zone = static_cast<uint8_t>(deluge::project::kFirstCcChannel + 2),
		                        .note_or_cc = 20};
		expect(host.midi.global_command(GlobalCommand::RECORD)).to_equal(std::optional{cc});
	});

	it("refuses a program change on FILL alone", _ {
		FakeHost host;
		const MenuContext ctx = context_over(host);
		expect(nodes::kMidiCommandFillItem.learn_program_change(ctx, deluge::midi::kDin, 0, 5)).to_be_false();
		expect(host.learn.calls.size()).to_equal(size_t{0});
		expect(nodes::kMidiCommandTapItem.learn_program_change(ctx, deluge::midi::kDin, 0, 5)).to_be_true();
		const LearnedBinding pc{
		    .device = deluge::midi::kDin, .channel_or_zone = deluge::project::kFirstProgramChangeChannel, .note_or_cc = 5};
		expect(host.midi.global_command(GlobalCommand::TAP)).to_equal(std::optional{pc});
	});

	it("unlearns its command as a learn of nothing", _ {
		FakeHost host;
		const MenuContext ctx = context_over(host);
		expect(nodes::kMidiCommandUndoItem.learn_note_on(ctx, deluge::midi::kDin, 1, 40)).to_be_true();
		expect(nodes::kMidiCommandUndoItem.unlearn(ctx)).to_be_true();
		expect(host.learn.calls.size()).to_equal(size_t{2});
		if (host.learn.calls.size() == 2) {
			expect(host.learn.calls[1].kind).to_equal(Call::Kind::LEARN_GLOBAL);
			expect(host.learn.calls[1].global).to_equal(GlobalCommand::UNDO);
			expect(host.learn.calls[1].binding).not_().to_have_value();
		}
		expect(host.midi.global_command(GlobalCommand::UNDO)).not_().to_have_value();
	});
});

describe menu_midi_command_present("scenes::menu::nodes::MidiCommandItem::present -- the command page's rows", ${
	using deluge::l10n::String;

	it("presents a note on a plain channel: its device, CHANNEL and the 1-based number, Note and the note", _ {
		FakeHost host;
		host.midi.connect(kHosted, "HOSTED");
		nodes::CommandText text;
		const auto m = presented(host, nodes::kMidiCommandPlayItem,
		                         LearnedBinding{.device = kHosted, .channel_or_zone = 2, .note_or_cc = 60}, text);
		expect(m.assigned).to_be_true();
		expect(std::string{m.device}).to_equal(std::string{"HOSTED"});
		expect(std::string{m.channel}).to_equal(word(String::STRING_FOR_CHANNEL));
		expect(m.channel_number).to_equal(std::optional<int32_t>{3});
		expect(std::string{m.kind}).to_equal(std::string{"Note"});
		expect(m.number).to_equal(60);
	});

	it("presents a CC and a PC with their band taken off the channel", _ {
		FakeHost host;
		nodes::CommandText text;
		const auto cc = presented(host, nodes::kMidiCommandRecordItem,
		                          LearnedBinding{.device = deluge::midi::kDin,
		                                         .channel_or_zone = static_cast<uint8_t>(deluge::project::kFirstCcChannel + 4),
		                                         .note_or_cc = 20},
		                          text);
		expect(std::string{cc.kind}).to_equal(std::string{"CC"});
		expect(cc.channel_number).to_equal(std::optional<int32_t>{5});
		expect(cc.number).to_equal(20);

		nodes::CommandText pc_text;
		const auto pc = presented(host, nodes::kMidiCommandTapItem,
		                          LearnedBinding{.device = deluge::midi::kDin,
		                                         .channel_or_zone = deluge::project::kFirstProgramChangeChannel,
		                                         .note_or_cc = 5},
		                          pc_text);
		expect(std::string{pc.kind}).to_equal(std::string{"PC"});
		expect(pc.channel_number).to_equal(std::optional<int32_t>{1});
	});

	it("presents an MPE zone by its name and with no number, and a binding with no device as any device", _ {
		FakeHost host;
		nodes::CommandText text;
		const auto lower = presented(
		    host, nodes::kMidiCommandPlayItem,
		    LearnedBinding{.channel_or_zone = static_cast<uint8_t>(deluge::project::kMidiChannelLowerZone), .note_or_cc = 48}, text);
		expect(std::string{lower.channel}).to_equal(word(String::STRING_FOR_MPE_LOWER_ZONE));
		expect(lower.channel_number).not_().to_have_value();
		expect(std::string{lower.device}).to_equal(word(String::STRING_FOR_ANY_MIDI_DEVICE));

		nodes::CommandText upper_text;
		const auto upper = presented(
		    host, nodes::kMidiCommandRecordItem,
		    LearnedBinding{.channel_or_zone = static_cast<uint8_t>(deluge::project::kMidiChannelUpperZone), .note_or_cc = 72}, upper_text);
		expect(std::string{upper.channel}).to_equal(word(String::STRING_FOR_MPE_UPPER_ZONE));
	});

	it("presents UNASSIGNED with no binding, no channel, or no MIDI port", _ {
		FakeHost host;
		nodes::CommandText a;
		const auto none = presented(host, nodes::kMidiCommandPlayItem, std::nullopt, a);
		expect(none.assigned).to_be_false();
		expect(std::string{none.unassigned}).to_equal(word(String::STRING_FOR_COMMAND_UNASSIGNED));

		nodes::CommandText b;
		expect(presented(host, nodes::kMidiCommandRecordItem, LearnedBinding{.note_or_cc = 40}, b).assigned)
		    .to_be_false();

		nodes::CommandText c;
		expect(presented(host, nodes::kMidiCommandTapItem,
		                 LearnedBinding{.channel_or_zone = 1, .note_or_cc = 40}, c, /*with_port=*/false)
		           .assigned)
		    .to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(menu_midi_command_spec, menu_midi_command, menu_midi_command_present)
