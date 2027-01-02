/// @file
/// @brief The gates a MIDI global command meets in `services::GlobalControls::midi_command`, the one place the panel's
///        buttons and a MIDI command are decided by the same transport port: RECORD, UNDO, REDO, LOOP, LAYER and TAP
///        act only when the port allows them; PLAY, PLAYBACK_RESTART, FILL, TRANSPOSE and NEXT_SONG ask it nothing;
///        SHIFT is the shell's own. Each command is shown in the port's refusing state and in its accepting one.

#include "fakes.h"

#include "project/device_settings.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/services/global_controls.h"

#include <cstdint>
#include <vector>

#include "support/printers/transport_action_printer.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.input_lowering;
import deluge.ui.shell.profiles.deluge;
import deluge.ui.shell.scene;
import deluge.ui.shell.scene_stack;

namespace bind = deluge::ui::scenes::bind;
using deluge::project::GlobalCommand;
using deluge::ui::scenes::services::GlobalControls;
using Call = bind::test::RecordingTransportActions::Call;
using K = Call::Kind;

namespace {

constexpr uint32_t kNow = 1'000;
constexpr int32_t kNote = 50;

/// @brief Whether SHIFT is held, as a state.
enum class Shift : uint8_t { Up, Down };

/// @brief A global-controls service over the transport fakes, and a MIDI command handed to it.
struct MidiRig {
	deluge::ui::shell::SceneRegistry reg{};
	deluge::ui::shell::SceneStack stack{reg};
	deluge::ui::shell::InputLowering lowering{deluge::ui::shell::deluge_profile(), {}};
	GlobalControls gc{stack, lowering};
	bind::test::FakeHost host;
	bind::Ports ports = host.ports();

	MidiRig() { gc.set_ports(&ports); }

	/// @brief Every gate the port has closed.
	void refuse_all() {
		host.transport.undo_ok = false;
		host.transport.record_ok = false;
		host.transport.tap_ok = false;
		host.transport.loop_ok = false;
	}
	/// @brief Every gate the port has opened.
	void allow_all() {
		host.transport.undo_ok = true;
		host.transport.record_ok = true;
		host.transport.tap_ok = true;
		host.transport.loop_ok = true;
	}
	void press(GlobalCommand command) { gc.midi_command(command, true, kNote, kNow); }
	void release(GlobalCommand command) { gc.midi_command(command, false, kNote, kNow); }
	[[nodiscard]] const std::vector<Call>& calls() const { return host.transport_actions.calls; }
	[[nodiscard]] Shift shift() const { return lowering.shift() ? Shift::Down : Shift::Up; }
};

} // namespace

// clang-format off
describe midi_command_ungated("MIDI global commands that ask the screen nothing", $ {
	it("PLAY plays whatever the port refuses", _ {
		MidiRig rig;
		rig.refuse_all();
		rig.press(GlobalCommand::PLAY);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::PLAY_BY_MIDI}});
	});
	it("PLAYBACK_RESTART restarts whatever the port refuses", _ {
		MidiRig rig;
		rig.refuse_all();
		rig.press(GlobalCommand::PLAYBACK_RESTART);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::RESTART_PLAYBACK}});
	});
	it("NEXT_SONG goes whatever the port refuses", _ {
		MidiRig rig;
		rig.refuse_all();
		rig.press(GlobalCommand::NEXT_SONG);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::NEXT_SONG}});
	});
	it("FILL holds while pressed and lets go on the release, whatever the port refuses", _ {
		MidiRig rig;
		rig.refuse_all();
		rig.press(GlobalCommand::FILL);
		rig.release(GlobalCommand::FILL);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::FILL, .flag = true}, {.kind = K::FILL, .flag = false}});
	});
	it("TRANSPOSE acts on both edges with its note, whatever the port refuses", _ {
		MidiRig rig;
		rig.refuse_all();
		rig.press(GlobalCommand::TRANSPOSE);
		rig.release(GlobalCommand::TRANSPOSE);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::TRANSPOSE, .flag = true, .offset = kNote},
		                                                {.kind = K::TRANSPOSE, .flag = false, .offset = kNote}});
	});
	it("acts on a press only: a release of PLAY, RECORD, TAP, LOOP, UNDO or NEXT_SONG does nothing", _ {
		MidiRig rig;
		rig.allow_all();
		for (const GlobalCommand command : {GlobalCommand::PLAY, GlobalCommand::RECORD, GlobalCommand::TAP,
		                                    GlobalCommand::LOOP, GlobalCommand::UNDO, GlobalCommand::NEXT_SONG}) {
			rig.release(command);
		}
		expect(rig.calls()).to_equal(std::vector<Call>{});
	});
});

describe midi_command_gated("MIDI global commands that meet the transport port's gates", $ {
	it("RECORD toggles recording when the port allows it", _ {
		MidiRig rig;
		rig.press(GlobalCommand::RECORD);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::RECORD}});
	});
	it("RECORD toggles nothing when the port refuses it", _ {
		MidiRig rig;
		rig.host.transport.record_ok = false;
		rig.press(GlobalCommand::RECORD);
		expect(rig.calls()).to_equal(std::vector<Call>{});
	});
	it("TAP taps the normal way when the port allows it, with SHIFT held too", _ {
		MidiRig rig;
		rig.lowering.toggle_shift(true, kNow);
		rig.press(GlobalCommand::TAP);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::TAP_TEMPO, .flag = true}});
	});
	it("TAP taps nothing when the port refuses it", _ {
		MidiRig rig;
		rig.host.transport.tap_ok = false;
		rig.press(GlobalCommand::TAP);
		expect(rig.calls()).to_equal(std::vector<Call>{});
	});
	it("LOOP and LAYER loop-record when the port allows it", _ {
		MidiRig rig;
		rig.press(GlobalCommand::LOOP);
		rig.press(GlobalCommand::LOOP_CONTINUOUS_LAYERING);
		expect(rig.calls()).to_equal(std::vector<Call>{{.kind = K::LOOP, .flag = false}, {.kind = K::LOOP, .flag = true}});
	});
	it("LOOP and LAYER do nothing when the port refuses them", _ {
		MidiRig rig;
		rig.host.transport.loop_ok = false;
		rig.press(GlobalCommand::LOOP);
		rig.press(GlobalCommand::LOOP_CONTINUOUS_LAYERING);
		expect(rig.calls()).to_equal(std::vector<Call>{});
	});
	it("UNDO and REDO ask for a reversion when the port allows it", _ {
		MidiRig rig;
		rig.host.transport.undo_ok = true;
		rig.press(GlobalCommand::UNDO);
		rig.press(GlobalCommand::REDO);
		expect(rig.calls()).to_equal(
		    std::vector<Call>{{.kind = K::REQUEST_REVERSION, .flag = false}, {.kind = K::REQUEST_REVERSION, .flag = true}});
	});
	it("UNDO and REDO ask for nothing when the port refuses them", _ {
		MidiRig rig;
		rig.host.transport.undo_ok = false;
		rig.press(GlobalCommand::UNDO);
		rig.press(GlobalCommand::REDO);
		expect(rig.calls()).to_equal(std::vector<Call>{});
	});
});

describe midi_command_shift("a MIDI SHIFT command", $ {
	it("holds the shell's SHIFT while pressed and lets it go on the release", _ {
		MidiRig rig;
		rig.press(GlobalCommand::SHIFT);
		const Shift during = rig.shift();
		rig.release(GlobalCommand::SHIFT);
		expect(during).to_equal(Shift::Down);
		expect(rig.shift()).to_equal(Shift::Up);
	});
	it("asks the transport for nothing", _ {
		MidiRig rig;
		rig.press(GlobalCommand::SHIFT);
		rig.release(GlobalCommand::SHIFT);
		expect(rig.calls()).to_equal(std::vector<Call>{});
	});
});
// clang-format on

DELUGE_SPEC(midi_command_gates_spec, midi_command_ungated, midi_command_gated, midi_command_shift)
