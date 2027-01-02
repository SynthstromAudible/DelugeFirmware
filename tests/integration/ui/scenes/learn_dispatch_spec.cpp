/// @file
/// @brief Who gets a MIDI message offered for learn: `PlaybackHandler`'s four dispatchers and the host's offer.
///
/// The expectations are `main`'s dispatch, split where it is decided:
///
/// - `PlaybackHandler` offers a note-on, a program change, a non-MPE CC and a non-MPE pitch bend to the UI's receivers
///   (`host::midi::control::UiReceivers::learn`) and stops when they answer true. It never offers a note-off, an MPE
///   member channel's CC or an MPE pitch bend.
/// - The host's offer (`offerMidiLearn`), past an input chain that takes nothing, is what `main`'s dispatchers did for
///   a UI with no learn of its own: outside learn mode,
///   nothing (the message plays); in learn mode, MIDI learn for a note-on, a program change and a CC, and the
///   message is used up; a pitch bend is never used.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_engine.h"
#include "io/midi/ui_receivers.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "ports/shell_guest_knobs.h"
#include "ports/shell_guest_services.h"
#include "ports/view.h"
#include "project/device_settings.h"
#include "project/while_recording.h"
#include "support/held_gestures.h"
#include "support/midi_live_group.h"
#include "support/spec_device.h"
#include "ui/scenes/root_kinds.h"
#include "ui/scenes/services/midi_learn.h"

#include "support/song_fixture.h"

#include "util/misc.h"

#include <cstdint>

#include "support/current_song.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.host.midi.control;
import deluge.midi.protocol;
import deluge.ui.shell.gesture;

using namespace CppSpec;

namespace {

/// @brief A cable this spec owns: `deluge::midi::Device` is abstract and no shipped subclass builds without a backend.
struct SpecCable final : deluge::ui::test::SpecDevice {
	SpecCable() : SpecDevice("learn dispatch") {}
};

SpecCable& cable() {
	static SpecCable instance;
	return instance;
}

/// @brief Which learn message reached a UI or an item, and with what.
enum class Got { Nothing, NoteOn, ProgramChange, Cc, PitchBend };

struct Record {
	Got got = Got::Nothing;
	int32_t channel = -1;
	int32_t number = -1;
};

/// @brief The UI's receivers for one example: every learn offer recorded and answered `answer`, the rest handed to
///        the receivers installed before, which are put back after.
struct SpecReceivers final : deluge::host::midi::control::UiReceivers {
	Record seen;
	bool answer = true;
	deluge::host::midi::control::UiReceivers* const inner = deluge::host::midi::control::ui_receivers();

	SpecReceivers() { deluge::host::midi::control::set_ui_receivers(this); }
	~SpecReceivers() override { deluge::host::midi::control::set_ui_receivers(inner); }
	SpecReceivers(const SpecReceivers&) = delete;
	SpecReceivers& operator=(const SpecReceivers&) = delete;

	bool learn(deluge::midi::GroupRef /*from*/, const deluge::host::midi::control::Arrival& arrival) override {
		const deluge::midi::Message& m = arrival.message;
		// the channel, or the zone the shim found it in, as learn records note-ons and CCs
		const int32_t corz = arrival.zone.value_or(m.channel);
		switch (m.kind) {
		case deluge::midi::Kind::NoteOn:
			seen = {Got::NoteOn, corz, m.data1};
			break;
		case deluge::midi::Kind::ControlChange:
			seen = {Got::Cc, corz, m.data1};
			break;
		case deluge::midi::Kind::ProgramChange:
			seen = {Got::ProgramChange, m.channel, m.data1};
			break;
		case deluge::midi::Kind::PitchBend:
			seen = {Got::PitchBend, m.channel, -1};
			break;
		default:
			return false;
		}
		return answer;
	}
	void command(deluge::project::GlobalCommand command, deluge::host::midi::control::Edge edge,
	             const deluge::host::midi::control::Control& control) override {
		inner->command(command, edge, control);
	}
	void mapping(const deluge::host::midi::control::Target& target, deluge::host::midi::control::Edge edge) override {
		inner->mapping(target, edge);
	}
	[[nodiscard]] deluge::host::midi::control::FollowView& follow_view() override { return inner->follow_view(); }
	[[nodiscard]] deluge::project::WhileRecording while_recording() override { return inner->while_recording(); }
	void incoming_note(int32_t note, uint8_t value) override { inner->incoming_note(note, value); }
	void norns_note(int32_t note, uint8_t value) override { inner->norns_note(note, value); }
};

/// @brief A received message dispatched as `deluge::test::received`'s are, to whichever receivers are installed: those
///        helpers install the app's first, which would take the place of an example's `SpecReceivers`.
namespace direct {
inline void note(deluge::midi::GroupRef from, bool on, uint8_t channel, uint8_t note, uint8_t velocity, bool* thru) {
	playbackHandler.dispatchReceivedMidi(from,
	                                     on ? deluge::midi::Message::note_on(channel, note, velocity)
	                                        : deluge::midi::Message::note_off(channel, note, velocity),
	                                     thru);
}
inline void cc(deluge::midi::GroupRef from, uint8_t channel, uint8_t number, uint8_t value, bool* thru) {
	playbackHandler.dispatchReceivedMidi(from, deluge::midi::Message::control_change(channel, number, value), thru);
}
inline void program_change(deluge::midi::GroupRef from, uint8_t channel, uint8_t program) {
	bool thru = false;
	playbackHandler.dispatchReceivedMidi(from, deluge::midi::Message::program_change(channel, program), &thru);
}
inline void pitch_bend(deluge::midi::GroupRef from, uint8_t channel, uint8_t lsb, uint8_t msb, bool* thru) {
	playbackHandler.dispatchReceivedMidi(
	    from,
	    deluge::midi::Message{.kind = deluge::midi::Kind::PitchBend, .channel = channel, .data1 = lsb, .data2 = msb},
	    thru);
}
} // namespace direct

constexpr uint8_t kPoisonChannel = 0xEE;

/// @brief MIDI learn's held target: the PLAY command held for learn, its slot poisoned so a write shows.
struct LearnHeld {
	::LearnedMIDI& slot = midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::PLAY)];
	::LearnedMIDI saved = slot;
	deluge::ui::scenes::services::MidiLearn& learn = deluge::gui::ui::sharedMidiLearn();
	const deluge::ui::scenes::services::LearnTarget target =
	    deluge::ui::scenes::services::LearnTarget::global_command(deluge::project::GlobalCommand::PLAY);

	const bool learning;

	/// @param learning Whether learn is on, with PLAY held; off, only the slot is poisoned.
	explicit LearnHeld(bool learning = true) : learning(learning) {
		if (learning) {
			learn.begin();
			learn.thing_pressed(target, true);
		}
		slot.cable = nullptr;
		slot.channelOrZone = kPoisonChannel;
		slot.noteOrCC = 0;
	}
	~LearnHeld() {
		if (learning) {
			learn.thing_pressed(target, false);
			learn.end();
		}
		slot = saved;
	}
	[[nodiscard]] bool written() const { return slot.channelOrZone != kPoisonChannel; }
};

/// @brief Learn mode for one example, put back after it.
struct Mode : deluge::ui::scenes::spec::HeldGestures {
	explicit Mode(bool learning)
	    : HeldGestures(learning ? deluge::ui::shell::Gestures{deluge::ui::shell::Gesture::MidiLearn}
		                        : deluge::ui::shell::Gestures{}) {}
};

/// @brief A song with no tracks, and @p ui as the only open UI, for one example. A message the dispatcher passes on
///        reaches no instrument.
struct Current {
	Song* saved_song = currentSong;
	Song* song = deluge::ui::scenes::spec::detail::make_bare_song();
	explicit Current(deluge::ports::view::RootKind root = deluge::ui::scenes::root_kind::kSession) {
		deluge::test::make_current(song);
		deluge::app::take_down_uis();
		deluge::app::seat_root(root);
	}
	~Current() {
		deluge::app::take_down_uis();
		deluge::test::make_current(saved_song);
	}
};

/// @brief An MPE lower zone on the cable's input for one example: channels 1..@p last are member channels.
struct MpeZone {
	deluge::midi::Device& device = cable();
	uint8_t saved = device.expression_config().zones(deluge::midi::Direction::In).lower_last_member();
	explicit MpeZone(uint8_t last) { set(last); }
	~MpeZone() { set(saved); }
	MpeZone(const MpeZone&) = delete;
	MpeZone& operator=(const MpeZone&) = delete;

private:
	void set(uint8_t last) {
		const uint8_t upper = device.expression_config().zones(deluge::midi::Direction::In).upper_last_member();
		deluge::test::set_zones(device, deluge::midi::Direction::In, last, upper);
	}
};

} // namespace

// clang-format off
describe learn_dispatch_offers("PlaybackHandler offers learnable messages to the UI's receivers", $ {
	it("offers a note-on, in or out of learn mode", _ {
		SpecReceivers ui;
		Current current;
		for (const bool learning : {false, true}) {
			Mode mode{learning};
			ui.seen = {};
			bool thru = false;
			direct::note(deluge::test::group_of(cable()), true, 2, 60, 100, &thru);
			expect(ui.seen.got).to_equal(Got::NoteOn);
			expect(ui.seen.number).to_equal(60);
		}
	});

	it("never offers a note-off, so a note held across learn mode does not stick", _ {
		SpecReceivers ui;
		Current current;
		Mode mode{true};
		bool thru = false;
		direct::note(deluge::test::group_of(cable()), false, 2, 60, 0, &thru);
		expect(ui.seen.got).to_equal(Got::Nothing);
	});

	it("offers a program change, in or out of learn mode", _ {
		SpecReceivers ui;
		Current current;
		for (const bool learning : {false, true}) {
			Mode mode{learning};
			ui.seen = {};
			direct::program_change(deluge::test::group_of(cable()), 3, 7);
			expect(ui.seen.got).to_equal(Got::ProgramChange);
			expect(ui.seen.channel).to_equal(3);
			expect(ui.seen.number).to_equal(7);
		}
	});

	it("offers a CC on a channel outside any MPE zone", _ {
		SpecReceivers ui;
		Current current;
		Mode mode{true};
		bool thru = false;
		direct::cc(deluge::test::group_of(cable()), 15, 74, 64, &thru);
		expect(ui.seen.got).to_equal(Got::Cc);
		expect(ui.seen.number).to_equal(74);
	});

	it("does not offer a CC on an MPE member channel", _ {
		SpecReceivers ui;
		Current current;
		MpeZone zone{4};
		Mode mode{true};
		bool thru = false;
		direct::cc(deluge::test::group_of(cable()), 2, 74, 64, &thru);
		expect(ui.seen.got).to_equal(Got::Nothing);
	});

	it("offers a pitch bend outside any MPE zone, and not an MPE one", _ {
		SpecReceivers ui;
		Current current;
		Mode mode{true};
		bool thru = false;
		direct::pitch_bend(deluge::test::group_of(cable()), 15, 0, 64, &thru);
		expect(ui.seen.got).to_equal(Got::PitchBend);

		MpeZone zone{4};
		ui.seen = {};
		direct::pitch_bend(deluge::test::group_of(cable()), 2, 0, 64, &thru);
		expect(ui.seen.got).to_equal(Got::Nothing);
	});

	it("stops at receivers that answer true: MIDI learn does not also run", _ {
		SpecReceivers ui;
		Current current;
		Mode mode{true};
		LearnHeld held;
		bool thru = false;
		direct::note(deluge::test::group_of(cable()), true, 2, 60, 100, &thru);
		direct::program_change(deluge::test::group_of(cable()), 3, 7);
		direct::cc(deluge::test::group_of(cable()), 15, 74, 64, &thru);
		expect(held.written()).to_be_false();
	});
});

describe learn_dispatch_base("a learn offer the input chain leaves is legacy's MIDI learn, in learn mode only", $ {
	it("outside learn mode uses nothing, and MIDI learn is not reached", _ {
		Current current{deluge::ui::scenes::root_kind::kSession};
		Mode mode{false};
		LearnHeld held{false};
		expect(deluge::gui::ui::offerMidiLearn(deluge::test::group_of(cable()), deluge::midi::Kind::NoteOn, 2, 60, 100)).to_be_false();
		expect(deluge::gui::ui::offerMidiLearn(deluge::test::group_of(cable()), deluge::midi::Kind::ProgramChange, 2, 7, 0)).to_be_false();
		expect(deluge::gui::ui::offerMidiLearn(deluge::test::group_of(cable()), deluge::midi::Kind::ControlChange, 2, 74, 64)).to_be_false();
		expect(deluge::gui::ui::offerMidiLearn(deluge::test::group_of(cable()), deluge::midi::Kind::PitchBend, 2, 0, 64)).to_be_false();
		expect(held.written()).to_be_false();
	});

	it("in learn mode a note-on reaches MIDI learn and is used", _ {
		Current current{deluge::ui::scenes::root_kind::kSession};
		Mode mode{true};
		LearnHeld held;
		expect(deluge::gui::ui::offerMidiLearn(deluge::test::group_of(cable()), deluge::midi::Kind::NoteOn, 2, 60, 100)).to_be_true();
		expect(held.slot.channelOrZone).to_equal(2);
		expect(held.slot.noteOrCC).to_equal(60);
	});

	it("in learn mode a CC reaches MIDI learn as a note-on on channel + IS_A_CC, and is used", _ {
		Current current{deluge::ui::scenes::root_kind::kSession};
		Mode mode{true};
		LearnHeld held;
		expect(deluge::gui::ui::offerMidiLearn(deluge::test::group_of(cable()), deluge::midi::Kind::ControlChange, 2, 74, 64)).to_be_true();
		expect(held.slot.channelOrZone).to_equal(2 + IS_A_CC);
		expect(held.slot.noteOrCC).to_equal(74);
	});

	it("in learn mode a program change is used, and a pitch bend is not", _ {
		Current current{deluge::ui::scenes::root_kind::kSession};
		Mode mode{true};
		expect(deluge::gui::ui::offerMidiLearn(deluge::test::group_of(cable()), deluge::midi::Kind::ProgramChange, 2, 7, 0)).to_be_true();
		expect(deluge::gui::ui::offerMidiLearn(deluge::test::group_of(cable()), deluge::midi::Kind::PitchBend, 2, 0, 64)).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(learn_dispatch_spec, learn_dispatch_offers, learn_dispatch_base)
