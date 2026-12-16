/// @file
/// @brief Today's rules for what a received note or CC drives: the global commands, and what a command hit keeps from
///        MIDI follow.
///
/// Each example is one rule, titled `rule: …`. They characterise `main`'s dispatch (`PlaybackHandler`'s
/// `tryGlobalMIDICommands`, `tryGlobalMIDICommandsOff`, `offerNoteToLearnedThings` and `midiCCReceived`) and must hold
/// unchanged while the MIDI settings resolver takes over the lookups (MIDI settings stage 2). Stage 2b goes through
/// them one by one: a rule it changes changes its example with it.
#include "definitions_cxx.hpp"
#include "gui/views/session_root.h"
#include "hid/buttons.h"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "midi/device.h"
#include "midi/endpoint.h"
#include "midi/protocol/expression_config.h"
#include "model/clip/clip.h"
#include "model/instrument/melodic_instrument.h"
#include "model/model_stack.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/knob_target.h"
#include "modulation/params/param.h"
#include "modulation/params/param_behaviour.h"
#include "playback/playback_handler.h"
#include "processing/players/playing_value.h"
#include "project/device_settings.h"
#include "project/mapping_table.h"
#include "project/param_address.h"
#include "support/lane_stacks.h"
#include "support/midi_live_group.h"
#include "support/midi_out_tap.h"
#include "support/midi_settings_held.h"
#include "support/received_midi.h"
#include "support/spec_device.h"
#include "util/functions.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>

// Before <cppspec.hpp>: it #defines `it`, which collides with locals named `it` in the project headers.
#include "support/learned_fixture.h"
#include "support/song_fixture.h"

#include "util/misc.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace spec = deluge::ui::scenes::spec;
namespace params = deluge::modulation::params;
namespace project = deluge::project;

using namespace deluge::ui::scenes::spec::learned;

namespace {

constexpr uint8_t kCcOffset = 18; ///< a CC's channel in a learned slot: its channel or zone plus this
constexpr uint8_t kLowerZone = 16;
constexpr uint8_t kNoNumber = 255;
constexpr uint8_t kChannel = 3;
constexpr uint8_t kNote = 60;
constexpr uint8_t kCc = 20;
/// MIDI follow's mute and solo CCs on a Track channel.
constexpr uint8_t kMuteCc = 89;
constexpr uint8_t kSoloCc = 90;
/// A channel of its own for a Track follow channel.
constexpr uint8_t kTrackChannel = 5;

/// @brief A hosted device of its own, one port.
struct RulesDevice final : deluge::ui::test::SpecDevice {
	explicit RulesDevice(const char* name) : SpecDevice(name) {}
};

RulesDevice& deviceA() {
	static RulesDevice instance{"rules A"};
	static const bool connected = [] {
		MIDIDeviceManager::hostedEndpoints.push_back(&instance.own_endpoint); // a learn names it, so it is plugged in
		return true;
	}();
	(void)connected;
	return instance;
}

RulesDevice& deviceB() {
	static RulesDevice instance{"rules B"};
	static const bool connected = [] {
		MIDIDeviceManager::hostedEndpoints.push_back(&instance.own_endpoint); // a learn names it, so it is plugged in
		return true;
	}();
	(void)connected;
	return instance;
}

/// @brief A hosted device with two ports, each its own `Device`.
struct TwoPorts {
	deluge::midi::Endpoint endpoint{deluge::midi::EndpointKind::UsbDownstream, "rules two ports", 0x1209, 0x0002};
	deluge::midi::Device first{deluge::midi::Device::hosted(endpoint, 0, false)};
	deluge::midi::Device second{deluge::midi::Device::hosted(endpoint, 1, false)};
	TwoPorts() {
		endpoint.set_port(0, &first);
		endpoint.set_port(1, &second);
	}
	TwoPorts(const TwoPorts&) = delete;
	TwoPorts& operator=(const TwoPorts&) = delete;
};

TwoPorts& twoPorts() {
	static TwoPorts instance;
	static const bool connected = [] {
		MIDIDeviceManager::hostedEndpoints.push_back(&instance.endpoint);
		return true;
	}();
	(void)connected;
	return instance;
}

deluge::midi::Device& din() {
	return MIDIDeviceManager::dinMIDIPorts;
}

/// @brief Every learned command gone for one example, the MIDI settings put back after it.
struct Commands {
	deluge::test::midi_settings::Held held;
	Commands() { deluge::test::midi_settings::clear_commands(); }

	/// Learn @p command as MIDI learn would from a slot holding @p channel_or_zone and @p number from @p cable.
	static void learn(GlobalMIDICommand command, deluge::midi::Device* cable, uint8_t channel_or_zone, uint8_t number,
	                  bool any_port = false) {
		deluge::test::midi_settings::learn_command(static_cast<project::GlobalCommand>(util::to_underlying(command)),
		                                           cable, channel_or_zone, number, any_port);
	}
};

/// @brief Input differentiation set for one example.
struct Differentiation {
	bool saved = MIDIDeviceManager::differentiatingInputsByDevice;
	explicit Differentiation(bool on) { MIDIDeviceManager::differentiatingInputsByDevice = on; }
	~Differentiation() { MIDIDeviceManager::differentiatingInputsByDevice = saved; }
	Differentiation(const Differentiation&) = delete;
	Differentiation& operator=(const Differentiation&) = delete;
};

/// @brief A bare song current, fill and shift let go after the example.
struct World {
	Song* song = spec::detail::make_bare_song();
	~World() {
		song->changeFillMode(false);
		Buttons::commandToggleShift(false);
	}
};

/// @brief An MPE lower zone on @p device's input for one example: channels 1..@p last are member channels.
struct MpeZone {
	deluge::midi::Device& device;
	uint8_t saved;
	MpeZone(deluge::midi::Device& d, uint8_t last)
	    : device(d), saved(d.expression_config().zones(deluge::midi::Direction::In).lower_last_member()) {
		set(last);
	}
	~MpeZone() { set(saved); }
	MpeZone(const MpeZone&) = delete;
	MpeZone& operator=(const MpeZone&) = delete;

private:
	void set(uint8_t last) {
		const uint8_t upper = device.expression_config().zones(deluge::midi::Direction::In).upper_last_member();
		deluge::test::set_zones(device, deluge::midi::Direction::In, last, upper);
	}
};

void noteOn(deluge::midi::Device& from, uint8_t channel, uint8_t note) {
	bool thru = false;
	deluge::test::received::note(deluge::test::group_of(from), true, channel, note, 100, &thru);
}

void noteOff(deluge::midi::Device& from, uint8_t channel, uint8_t note) {
	bool thru = false;
	deluge::test::received::note(deluge::test::group_of(from), false, channel, note, 64, &thru);
}

void cc(deluge::midi::Device& from, uint8_t channel, uint8_t number, uint8_t value) {
	bool thru = false;
	deluge::test::received::cc(deluge::test::group_of(from), channel, number, value, &thru);
}

bool fill() {
	return currentSong->isFillModeActive();
}

bool shift() {
	return Buttons::isShiftButtonPressed();
}

/// @brief MIDI follow with channel A on DIN channel @ref kChannel and only @p cc following a synth's LPF frequency, and
///        that synth's clip current with its LPF at 0, for one example.
struct Followed {
	deluge::test::midi_settings::Held held;
	::LearnedMIDI saved_channel = midiEngine.midiFollowChannelType[0];
	MIDITakeoverMode saved_mode = midiEngine.midiTakeover;
	MIDIFollowFeedbackChannelType saved_feedback = midiEngine.midiFollowFeedbackChannelType;
	bool saved_display = midiEngine.midiFollowDisplayParam;
	Song* song = spec::detail::make_bare_song();
	spec::SongFixture synth = addSynth(song);
	project::ParamAddress lpf;

	explicit Followed(uint8_t cc) {
		// First: projecting the store sets the follow channels, which this then overrides.
		const project::ParamTarget target = project::engine_target(
		    deluge::bridge::controlTargetOf(deluge::modulation::knobParam(params::LOCAL_LPF_FREQ),
		                                    params::Kind::UnpatchedSound)
		        .id.value);
		deluge::test::midi_settings::follow_nothing();
		deluge::test::midi_settings::follow_cc(cc, target);
		midiEngine.midiFollowChannelType[0].clear();
		midiEngine.midiFollowChannelType[0].cable = &din();
		midiEngine.midiFollowChannelType[0].channelOrZone = kChannel;
		std::fill(std::begin(midiFollow.previousKnobPos), std::end(midiFollow.previousKnobPos), kNoSelection);
		std::fill(std::begin(midiFollow.timeLastCCSent), std::end(midiFollow.timeLastCCSent), 0u);
		midiEngine.midiTakeover = MIDITakeoverMode::JUMP;
		midiEngine.midiFollowFeedbackChannelType = MIDIFollowFeedbackChannelType::NONE;
		midiEngine.midiFollowDisplayParam = false;
		activate(*song, *synth.instrument, *synth.clip);
		song->setCurrentClip(synth.clip);
		lpf = project::ParamAddress{.owner = project::OwnerId::instrument(*synth.instrument->id()),
		                            .space = target.space,
		                            .id = target.id,
		                            .clip_id = synth.clip->id()};
		setLpf(0);
	}
	~Followed() {
		song->changeFillMode(false);
		midiEngine.midiFollowChannelType[0] = saved_channel;
		midiEngine.midiTakeover = saved_mode;
		midiEngine.midiFollowFeedbackChannelType = saved_feedback;
		midiEngine.midiFollowDisplayParam = saved_display;
	}
	Followed(const Followed&) = delete;
	Followed& operator=(const Followed&) = delete;

	void setLpf(int32_t pos) const {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* stack = deluge::test::param_stack_exact(*song, lpf, memory);
		deluge::automation::set_current_value_no_reversion(deluge::bridge::target_of(*stack, std::nullopt),
		                                                   params::value_for_knob(stack->kind, stack->paramId, pos));
	}
	[[nodiscard]] int32_t lpfKnob() const {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* stack = deluge::test::param_stack_exact(*song, lpf, memory);
		return params::knob_pos_for(stack->kind, stack->paramId, deluge::players::shownValue(*stack));
	}
};

/// @brief Every MIDI follow channel (A, B, C and the tracks') and the feedback mode, put back as they were when it
///        goes out of scope, so an example that rebinds them leaves nothing behind even if an expectation fails.
struct FollowChannelsKept {
	std::array<::LearnedMIDI, kNumMIDIFollowChannelTypesIncludingTracks> saved{};
	MIDIFollowFeedbackChannelType saved_feedback = midiEngine.midiFollowFeedbackChannelType;
	FollowChannelsKept() { std::ranges::copy(midiEngine.midiFollowChannelType, saved.begin()); }
	~FollowChannelsKept() {
		std::ranges::copy(saved, std::begin(midiEngine.midiFollowChannelType));
		midiEngine.midiFollowFeedbackChannelType = saved_feedback;
	}
	FollowChannelsKept(const FollowChannelsKept&) = delete;
	FollowChannelsKept& operator=(const FollowChannelsKept&) = delete;
};

/// @brief A clip's mute and solo state, put back as it was when it goes out of scope.
struct ClipStateKept {
	Clip& clip;
	bool active = clip.activeIfNoSolo;
	bool soloing = clip.soloingInSessionMode;
	explicit ClipStateKept(Clip& kept) : clip{kept} {}
	~ClipStateKept() {
		clip.activeIfNoSolo = active;
		clip.soloingInSessionMode = soloing;
	}
	ClipStateKept(const ClipStateKept&) = delete;
	ClipStateKept& operator=(const ClipStateKept&) = delete;
};

} // namespace

// clang-format off
describe dispatch_rules("today's rules for what a received message drives", $ {
	it("rule: one note-on fires every command learned on it", _ {
		World world;
		Commands commands;
		Differentiation differentiation{true};
		Commands::learn(GlobalMIDICommand::FILL, &deviceA(), kChannel, kNote);
		Commands::learn(GlobalMIDICommand::SHIFT, &deviceA(), kChannel, kNote);
		noteOn(deviceA(), kChannel, kNote);
		expect(fill()).to_equal(true, "fill");
		expect(shift()).to_equal(true, "shift");
	});

	it("rule: a note-off releases every momentary command it hits", _ {
		World world;
		Commands commands;
		Differentiation differentiation{true};
		Commands::learn(GlobalMIDICommand::FILL, &deviceA(), kChannel, kNote);
		Commands::learn(GlobalMIDICommand::SHIFT, &deviceA(), kChannel, kNote);
		noteOn(deviceA(), kChannel, kNote);
		expect(fill()).to_equal(true, "fill after the note-on");
		expect(shift()).to_equal(true, "shift after the note-on");
		noteOff(deviceA(), kChannel, kNote);
		expect(fill()).to_equal(false, "fill after the note-off");
		expect(shift()).to_equal(false, "shift after the note-off");
	});

	it("rule: transpose takes every note or CC number on its channel, and nothing after it sees the message", _ {
		Commands commands;
		Differentiation differentiation{true};
		Followed followed{kCc};
		Commands::learn(GlobalMIDICommand::TRANSPOSE, &din(), kChannel + kCcOffset, kNoNumber);
		cc(din(), kChannel, kCc, 100);
		expect(static_cast<bool>(followed.song->hasBeenTransposed)).to_equal(true, "transposed");
		expect(followed.lpfKnob()).to_equal(0, "the followed LPF");
	});

	it("rule: a command answers the raw channel and its zone, for notes, CCs and PCs", _ {
		World world;
		Commands commands;
		Differentiation differentiation{true};
		MpeZone zone{deviceA(), 4};
		Commands::learn(GlobalMIDICommand::FILL, &deviceA(), kLowerZone, kNote);
		noteOn(deviceA(), 0, kNote);
		expect(fill()).to_equal(true, "fill, by a note on the zone's master");
		noteOff(deviceA(), 0, kNote);
		expect(fill()).to_equal(false, "fill released by the master's note-off");
		noteOn(deviceA(), 1, kNote);
		expect(fill()).to_equal(true, "fill, by a note on a member");
		noteOff(deviceA(), 1, kNote);
		Commands::learn(GlobalMIDICommand::SHIFT, &deviceA(), kLowerZone + kCcOffset, kCc);
		cc(deviceA(), 0, kCc, 127);
		expect(shift()).to_equal(true, "shift, by a CC on the zone's master");
	});

	it("rule: a CC command learned on a plain channel still fires after the channel becomes a zone's master", _ {
		World world;
		Commands commands;
		Differentiation differentiation{true};
		Commands::learn(GlobalMIDICommand::SHIFT, &deviceA(), 0 + kCcOffset, kCc);
		MpeZone zone{deviceA(), 4};
		cc(deviceA(), 0, kCc, 127);
		expect(shift()).to_equal(true, "shift, by the CC on the now-master channel");
	});

	it("rule: transpose learned on a zone takes a member's notes", _ {
		World world;
		Commands commands;
		Differentiation differentiation{true};
		MpeZone zone{deviceA(), 4};
		Commands::learn(GlobalMIDICommand::TRANSPOSE, &deviceA(), kLowerZone, kNoNumber);
		noteOn(deviceA(), 1, kNote);
		expect(static_cast<bool>(world.song->hasBeenTransposed)).to_equal(true, "transposed by the member's note-on");
	});

	it("rule: a CC at 0 is claimed by any command it hits", _ {
		Commands commands;
		Differentiation differentiation{true};
		Followed followed{kCc};
		Commands::learn(GlobalMIDICommand::FILL, &din(), kChannel + kCcOffset, kCc + 1);
		cc(din(), kChannel, kCc + 1, 127);
		expect(fill()).to_equal(true, "fill at 127");
		cc(din(), kChannel, kCc + 1, 0);
		expect(fill()).to_equal(false, "fill at 0");
		Commands::learn(GlobalMIDICommand::TAP, &din(), kChannel + kCcOffset, kCc);
		followed.setLpf(10);
		cc(din(), kChannel, kCc, 0);
		expect(followed.lpfKnob()).to_equal(10, "the followed LPF after the tap CC at 0");
	});

	it("rule: a CC that fires a command never reaches MIDI follow", _ {
		Commands commands;
		Differentiation differentiation{true};
		Followed followed{kCc};
		Commands::learn(GlobalMIDICommand::FILL, &din(), kChannel + kCcOffset, kCc);
		cc(din(), kChannel, kCc, 100);
		expect(fill()).to_equal(true, "fill");
		expect(followed.lpfKnob()).to_equal(0, "the followed LPF");
	});

	it("rule: a CC on an MPE member channel skips the commands", _ {
		World world;
		Commands commands;
		Differentiation differentiation{true};
		MpeZone zone{deviceA(), 4};
		Commands::learn(GlobalMIDICommand::SHIFT, &deviceA(), kLowerZone + kCcOffset, kCc);
		cc(deviceA(), 2, kCc, 127);
		expect(shift()).to_equal(false, "shift, by a CC on a member channel");
	});

	it("rule: whichever of follow channels A, B and C matches drives the clip", _ {
		Followed followed{kCc};
		const FollowChannelsKept kept;
		midiEngine.midiFollowChannelType[0].channelOrZone = kChannel + 6;
		for (const size_t which : {size_t{1}, size_t{2}}) {
			midiEngine.midiFollowChannelType[1].clear();
			midiEngine.midiFollowChannelType[2].clear();
			midiEngine.midiFollowChannelType[which].cable = &din();
			midiEngine.midiFollowChannelType[which].channelOrZone = kChannel;
			followed.setLpf(0);
			cc(din(), kChannel, kCc, 100);
			expect(followed.lpfKnob()).to_equal(36, which == 1 ? "the LPF, B alone matching" : "the LPF, C alone matching");
		}
	});

	it("rule: CC 89 and 90 on a Track channel mute and solo its clip and are swallowed at 0", _ {
		Followed followed{kMuteCc};
		const FollowChannelsKept kept;
		// Track 1 (the synth, the song's only track) on a channel of its own, A staying on kChannel; CC 89 follows the
		// LPF, so a CC the track channel let through would move it
		::LearnedMIDI& track = midiEngine.midiFollowChannelType[kNumMIDIFollowChannelTypes];
		track.clear();
		track.cable = &din();
		track.channelOrZone = kTrackChannel;
		Clip& clip = *followed.synth.clip;
		const ClipStateKept clip_kept{clip};
		const bool was_active = clip.activeIfNoSolo;
		followed.setLpf(10);
		cc(din(), kTrackChannel, kMuteCc, 127);
		expect(clip.activeIfNoSolo).to_equal(!was_active, "the clip after CC 89 at 127");
		cc(din(), kTrackChannel, kMuteCc, 0);
		expect(clip.activeIfNoSolo).to_equal(!was_active, "the clip after CC 89 at 0");
		expect(followed.lpfKnob()).to_equal(10, "the LPF after CC 89 at 0");
		cc(din(), kTrackChannel, kSoloCc, 127);
		expect(static_cast<bool>(clip.soloingInSessionMode)).to_equal(true, "the clip soloed after CC 90 at 127");
		cc(din(), kTrackChannel, kSoloCc, 0);
		expect(static_cast<bool>(clip.soloingInSessionMode)).to_equal(true, "the clip soloed after CC 90 at 0");
	});

	it("rule: track-and-A feedback, both on one channel, goes to each bound device when inputs are told apart", _ {
		Followed followed{kCc};
		const FollowChannelsKept kept;
		::LearnedMIDI& track = midiEngine.midiFollowChannelType[kNumMIDIFollowChannelTypes];
		track.clear();
		track.cable = &deviceA();
		track.channelOrZone = kChannel;
		midiEngine.midiFollowFeedbackChannelType = MIDIFollowFeedbackChannelType::TrackAndA;
		{
			Differentiation differentiation{true};
			spec::midi_out::clear();
			midiFollow.sendCCForMidiFollowFeedback(kCc, 0);
			expect(spec::midi_out::take()).to_equal(std::string{"b3 14 40"}, "DIN, channel A's device, told apart");
		}
		{
			Differentiation differentiation{false};
			spec::midi_out::clear();
			midiFollow.sendCCForMidiFollowFeedback(kCc, 0);
			expect(spec::midi_out::take()).to_equal(std::string{"b3 14 40"}, "DIN, once, not told apart");
		}
	});

	it("rule: a note-off on a command with no release passes through", _ {
		Commands commands;
		Differentiation differentiation{true};
		Followed followed{kCc};
		auto& synth = static_cast<MelodicInstrument&>(*followed.synth.instrument);
		noteOn(din(), kChannel, kNote);
		expect(synth.notesAuditioned.size()).to_equal(size_t{1}, "notes sounding after the note-on");
		Commands::learn(GlobalMIDICommand::TAP, &din(), kChannel, kNote);
		noteOff(din(), kChannel, kNote);
		expect(synth.notesAuditioned.size()).to_equal(size_t{0}, "notes sounding after the note-off on TAP's note");
	});

	it("rule: with input differentiation off a command fires from any device; on, only from the one it was learned from", _ {
		World world;
		Commands commands;
		{
			// Learned with inputs told apart, so the learn keeps its device (the parent spec's Learning rule).
			Differentiation differentiation{true};
			Commands::learn(GlobalMIDICommand::SHIFT, &deviceA(), kChannel, kNote);
			noteOn(deviceB(), kChannel, kNote);
			expect(shift()).to_equal(false, "shift from another device, differentiating");
			noteOn(deviceA(), kChannel, kNote);
			expect(shift()).to_equal(true, "shift from its own device, differentiating");
			Buttons::commandToggleShift(false);
		}
		Differentiation differentiation{false};
		noteOn(deviceB(), kChannel, kNote);
		expect(shift()).to_equal(true, "shift from another device, not differentiating");
	});

	it("rule: a command learned for any port of a device fires from each of its ports", _ {
		World world;
		Commands commands;
		Differentiation differentiation{true};
		Commands::learn(GlobalMIDICommand::SHIFT, &twoPorts().first, kChannel, kNote, false);
		noteOn(twoPorts().second, kChannel, kNote);
		expect(shift()).to_equal(false, "shift from the other port, learned for one port");
		Commands::learn(GlobalMIDICommand::SHIFT, &twoPorts().first, kChannel, kNote, true);
		noteOn(twoPorts().second, kChannel, kNote);
		expect(shift()).to_equal(true, "shift from the other port, learned for any port");
	});
});
// clang-format on

DELUGE_SPEC(dispatch_rules_spec, dispatch_rules)
