/// @file
/// @brief Who gets a MIDI message offered for learn: `PlaybackHandler`'s four dispatchers and the base `UI` answer.
///
/// The expectations are `main`'s dispatch, split where it is decided:
///
/// - `PlaybackHandler` offers a note-on, a program change, a non-MPE CC and a non-MPE pitch bend to the current UI and
///   stops when it answers true. It never offers a note-off, an MPE member channel's CC or an MPE pitch bend.
/// - The base `UI` answer is what `main`'s dispatchers did for a UI with no learn of its own: outside learn mode,
///   nothing (the message plays); in learn mode, MIDI learn for a note-on, a program change and a CC, and the
///   message is used up; a pitch bend is never used.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_guest_knobs.h"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "hid/display/oled_canvas/canvas.h"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_engine.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "project/device_settings.h"
#include "support/held_gestures.h"
#include "support/midi_live_group.h"
#include "support/received_midi.h"
#include "support/spec_device.h"
#include "ui/scenes/services/midi_learn.h"

#include "support/song_fixture.h"

#include "ui/shell/gesture.h"
#include "util/misc.h"

#include <cstdint>

#include "support/current_song.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.midi.protocol;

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

/// @brief A current UI that records every learn offer and answers `answer`.
struct SpecUI final : UI {
	Record seen;
	bool answer = true;

	bool opened() override { return true; }
	bool noteOnReceivedForMidiLearn(deluge::midi::GroupRef, int32_t channel, int32_t note, int32_t) override {
		seen = {Got::NoteOn, channel, note};
		return answer;
	}
	bool pcReceivedForMidiLearn(deluge::midi::GroupRef, int32_t channel, int32_t program) override {
		seen = {Got::ProgramChange, channel, program};
		return answer;
	}
	bool ccReceivedForMidiLearn(deluge::midi::GroupRef, int32_t channel, int32_t cc, int32_t) override {
		seen = {Got::Cc, channel, cc};
		return answer;
	}
	bool pitchBendReceivedForMidiLearn(deluge::midi::GroupRef, int32_t channel, uint8_t, uint8_t) override {
		seen = {Got::PitchBend, channel, -1};
		return answer;
	}
	void renderOLED(deluge::hid::display::oled_canvas::Canvas&) override {}
	UIType getUIType() override { return UIType::NONE; }
};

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
	explicit Current(UI& ui) {
		deluge::test::make_current(song);
		nullifyUIs();
		setRootUILowLevel(&ui);
	}
	~Current() {
		nullifyUIs();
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
describe learn_dispatch_offers("PlaybackHandler offers learnable messages to the current UI", $ {
	it("offers a note-on, in or out of learn mode", _ {
		SpecUI ui;
		Current current{ui};
		for (const bool learning : {false, true}) {
			Mode mode{learning};
			ui.seen = {};
			bool thru = false;
			deluge::test::received::note(deluge::test::group_of(cable()), true, 2, 60, 100, &thru);
			expect(ui.seen.got).to_equal(Got::NoteOn);
			expect(ui.seen.number).to_equal(60);
		}
	});

	it("never offers a note-off, so a note held across learn mode does not stick", _ {
		SpecUI ui;
		Current current{ui};
		Mode mode{true};
		bool thru = false;
		deluge::test::received::note(deluge::test::group_of(cable()), false, 2, 60, 0, &thru);
		expect(ui.seen.got).to_equal(Got::Nothing);
	});

	it("offers a program change, in or out of learn mode", _ {
		SpecUI ui;
		Current current{ui};
		for (const bool learning : {false, true}) {
			Mode mode{learning};
			ui.seen = {};
			deluge::test::received::program_change(deluge::test::group_of(cable()), 3, 7);
			expect(ui.seen.got).to_equal(Got::ProgramChange);
			expect(ui.seen.channel).to_equal(3);
			expect(ui.seen.number).to_equal(7);
		}
	});

	it("offers a CC on a channel outside any MPE zone", _ {
		SpecUI ui;
		Current current{ui};
		Mode mode{true};
		bool thru = false;
		deluge::test::received::cc(deluge::test::group_of(cable()), 15, 74, 64, &thru);
		expect(ui.seen.got).to_equal(Got::Cc);
		expect(ui.seen.number).to_equal(74);
	});

	it("does not offer a CC on an MPE member channel", _ {
		SpecUI ui;
		Current current{ui};
		MpeZone zone{4};
		Mode mode{true};
		bool thru = false;
		deluge::test::received::cc(deluge::test::group_of(cable()), 2, 74, 64, &thru);
		expect(ui.seen.got).to_equal(Got::Nothing);
	});

	it("offers a pitch bend outside any MPE zone, and not an MPE one", _ {
		SpecUI ui;
		Current current{ui};
		Mode mode{true};
		bool thru = false;
		deluge::test::received::pitch_bend(deluge::test::group_of(cable()), 15, 0, 64, &thru);
		expect(ui.seen.got).to_equal(Got::PitchBend);

		MpeZone zone{4};
		ui.seen = {};
		deluge::test::received::pitch_bend(deluge::test::group_of(cable()), 2, 0, 64, &thru);
		expect(ui.seen.got).to_equal(Got::Nothing);
	});

	it("stops at a UI that answers true: MIDI learn does not also run", _ {
		SpecUI ui;
		Current current{ui};
		Mode mode{true};
		LearnHeld held;
		bool thru = false;
		deluge::test::received::note(deluge::test::group_of(cable()), true, 2, 60, 100, &thru);
		deluge::test::received::program_change(deluge::test::group_of(cable()), 3, 7);
		deluge::test::received::cc(deluge::test::group_of(cable()), 15, 74, 64, &thru);
		expect(held.written()).to_be_false();
	});
});

describe learn_dispatch_base("the base UI answer is MIDI learn, in learn mode only", $ {
	it("outside learn mode uses nothing, and MIDI learn is not reached", _ {
		Current current{sessionView};
		Mode mode{false};
		LearnHeld held{false};
		UI& ui = sessionView;
		expect(ui.noteOnReceivedForMidiLearn(deluge::test::group_of(cable()), 2, 60, 100)).to_be_false();
		expect(ui.pcReceivedForMidiLearn(deluge::test::group_of(cable()), 2, 7)).to_be_false();
		expect(ui.ccReceivedForMidiLearn(deluge::test::group_of(cable()), 2, 74, 64)).to_be_false();
		expect(ui.pitchBendReceivedForMidiLearn(deluge::test::group_of(cable()), 2, 0, 64)).to_be_false();
		expect(held.written()).to_be_false();
	});

	it("in learn mode a note-on reaches MIDI learn and is used", _ {
		Current current{sessionView};
		Mode mode{true};
		LearnHeld held;
		UI& ui = sessionView;
		expect(ui.noteOnReceivedForMidiLearn(deluge::test::group_of(cable()), 2, 60, 100)).to_be_true();
		expect(held.slot.channelOrZone).to_equal(2);
		expect(held.slot.noteOrCC).to_equal(60);
	});

	it("in learn mode a CC reaches MIDI learn as a note-on on channel + IS_A_CC, and is used", _ {
		Current current{sessionView};
		Mode mode{true};
		LearnHeld held;
		UI& ui = sessionView;
		expect(ui.ccReceivedForMidiLearn(deluge::test::group_of(cable()), 2, 74, 64)).to_be_true();
		expect(held.slot.channelOrZone).to_equal(2 + IS_A_CC);
		expect(held.slot.noteOrCC).to_equal(74);
	});

	it("in learn mode a program change is used, and a pitch bend is not", _ {
		Current current{sessionView};
		Mode mode{true};
		UI& ui = sessionView;
		expect(ui.pcReceivedForMidiLearn(deluge::test::group_of(cable()), 2, 7)).to_be_true();
		expect(ui.pitchBendReceivedForMidiLearn(deluge::test::group_of(cable()), 2, 0, 64)).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(learn_dispatch_spec, learn_dispatch_offers, learn_dispatch_base)
