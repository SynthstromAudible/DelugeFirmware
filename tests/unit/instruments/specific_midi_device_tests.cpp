// The devices the Deluge treats specially (io/midi/device_specific): how they're found, plugged into the Deluge or
// behind a computer, and what the hooks make them send.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "instruments.h"
#include "io/midi/cable_types/usb_hosted.h"
#include "io/midi/device_specific/midi_device_launch_control_xl.h"
#include "io/midi/device_specific/midi_device_lumi_keys.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "memory/general_memory_allocator.h"
#include "model/settings/runtime_feature_settings.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

extern "C" {
void configuredAsPeripheral(int32_t ip);
void detachedAsPeripheral(int32_t ip);
extern uint8_t anyUSBSendingStillHappening[];
}

namespace MIDIDeviceManager {
MIDICableUSBHosted* getOrCreateHostedMIDIDeviceFromDetails(String* name, uint16_t vendorId, uint16_t productId);
}

namespace {
using Hook = SpecificMidiDevice::Hook;
using SysEx = std::vector<uint8_t>;

// A connected cable which keeps the SysEx sent to it.
class RecordingCable final : public MIDICable {
public:
	RecordingCable() { connectionFlags = 1; }
	void writeToFlash(uint8_t* /*memory*/) override {}
	char const* getDisplayName() override { return "recording"; }
	void sendMessage(MIDIMessage /*message*/) override {}
	void sendSysex(const uint8_t* data, int32_t len) override { sent.emplace_back(data, data + len); }
	[[nodiscard]] size_t sendBufferSpace() const override { return 0; }
	void writeReferenceAttributesToFile(Serializer& /*writer*/) override {}

	std::vector<SysEx> sent;
};

// The community feature on, for as long as this lives.
class FeatureOn {
public:
	FeatureOn() { set(RuntimeFeatureStateToggle::On); }
	FeatureOn(const FeatureOn&) = delete;
	FeatureOn& operator=(const FeatureOn&) = delete;
	FeatureOn(FeatureOn&&) = delete;
	FeatureOn& operator=(FeatureOn&&) = delete;
	~FeatureOn() { set(RuntimeFeatureStateToggle::Off); }
	static void set(RuntimeFeatureStateToggle state) {
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::LaunchControlXLFeedback, state);
	}
};

// The computer connected to the Deluge's USB port, for as long as this lives. What's sent to it stays in the Deluge's
// buffer, as if a send was still going.
class Computer {
public:
	Computer() {
		configuredAsPeripheral(0);
		anyUSBSendingStillHappening[0] = 1;
		seen_ = connectedUSBMIDIDevices[0][0].ringBufWriteIdx;
	}
	Computer(const Computer&) = delete;
	Computer& operator=(const Computer&) = delete;
	Computer(Computer&&) = delete;
	Computer& operator=(Computer&&) = delete;
	~Computer() {
		detachedAsPeripheral(0);
		connectedUSBMIDIDevices[0][0].ringBufReadIdx = connectedUSBMIDIDevices[0][0].ringBufWriteIdx;
	}
	// How many USB MIDI packets, of up to 3 bytes of MIDI each, have been sent since this was last called.
	uint32_t packets() {
		const uint32_t before = seen_;
		seen_ = connectedUSBMIDIDevices[0][0].ringBufWriteIdx;
		return seen_ - before;
	}
	static void answers() {
		// What a Launch Control XL sends back, on firmware 59
		std::array<uint8_t, 17> reply{0xF0, 0x7E, 0x00, 0x06, 0x02, 0x00, 0x20, 0x29, 0x61,
		                              0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x09, 0xF7};
		// On another port than the request went out on
		midiEngine.midiSysexReceived(MIDIDeviceManager::upstreamUSBMIDICable1, reply.data(), reply.size());
	}
	static SpecificMidiDevice* device() { return getSpecificMidiDevice(MIDIDeviceManager::upstreamUSBMIDICable3); }

private:
	uint32_t seen_ = 0;
};
constexpr uint32_t kRequestPackets = 2;   // 6 bytes
constexpr uint32_t kLedPackets = 16 * 14; // 41 bytes for each template

void followFirstThreeTracks(Instruments& world) {
	for (int32_t t = 0; t < 3; ++t) {
		world.follow(kNumMIDIFollowChannelTypes + t, static_cast<uint8_t>(8 + t));
	}
}

int32_t count(MIDIFollowTrackState state) {
	const MidiFollow::TrackStates states = midiFollow.getTrackStates();
	return static_cast<int32_t>(std::ranges::count(states, state));
}

void destroy(SpecificMidiDevice* device) {
	device->~SpecificMidiDevice();
	delugeDealloc(device);
}

// What a Launch Control XL is sent to show the tracks as they are now.
std::vector<SysEx> ledsForTracks() {
	const MidiFollow::TrackStates states = midiFollow.getTrackStates();
	launch_control_xl::Columns columns{};
	std::copy_n(states.begin(), columns.size(), columns.begin());
	std::vector<SysEx> messages;
	for (uint8_t t = 0; t < launch_control_xl::kNumTemplates; ++t) {
		const launch_control_xl::LEDMessage message = launch_control_xl::ledMessage(columns, t);
		messages.emplace_back(message.begin(), message.end());
	}
	return messages;
}
} // namespace

TEST_GROUP(SpecificMidiDeviceTests){};

// MIDI Follow says what the tracks with a Track channel are doing, and leaves out those without.
TEST(SpecificMidiDeviceTests, MidiFollowGivesTheTracksStates) {
	Instruments world;
	CHECK_EQUAL(kNumMIDIFollowChannelTrackTypes, count(MIDIFollowTrackState::NONE));

	followFirstThreeTracks(world);
	CHECK_EQUAL(3, count(MIDIFollowTrackState::PLAYING));

	world.synth_clip->activeIfNoSolo = false;
	CHECK_EQUAL(2, count(MIDIFollowTrackState::PLAYING));
	CHECK_EQUAL(1, count(MIDIFollowTrackState::MUTED));

	world.kit_clip->soloingInSessionMode = true;
	world.song->reassessWhetherAnyClipsSoloing();
	CHECK_EQUAL(1, count(MIDIFollowTrackState::SOLOED));
	CHECK_EQUAL(2, count(MIDIFollowTrackState::MUTED));
}

// Each state is the one of the track that channel controls, so a button lights for the track it mutes.
TEST(SpecificMidiDeviceTests, ATrackChannelsStateIsOfTheTrackItMutes) {
	constexpr uint8_t mute_cc = 89;
	Instruments world;
	followFirstThreeTracks(world);
	for (int32_t t = 0; t < 3; ++t) {
		MidiFollow::TrackStates expected = midiFollow.getTrackStates();
		CHECK(expected[t] == MIDIFollowTrackState::PLAYING);
		expected[t] = MIDIFollowTrackState::MUTED;
		world.cc(mute_cc, 127, static_cast<uint8_t>(8 + t));
		CHECK(midiFollow.getTrackStates() == expected);
	}
}

// A hosted cable gets the device its USB ID is of, on that cable, and an ordinary MIDI device gets none.
TEST(SpecificMidiDeviceTests, AHostedCableGetsItsDeviceByItsUSBID) {
	constexpr std::array<std::array<uint16_t, 2>, 2> kSpecific{{{0x2af4, 0x0e00}, {0x1235, 0x0061}}};
	for (const auto& [vendor, product] : kSpecific) {
		MIDICableUSBHosted cable;
		cable.vendorId = vendor;
		cable.productId = product;
		createSpecificMidiDevice(cable);
		SpecificMidiDevice* device = getSpecificMidiDevice(cable);
		CHECK(device != nullptr);
		POINTERS_EQUAL(&cable, &device->cable);
		destroy(device);
		POINTERS_EQUAL(nullptr, getSpecificMidiDevice(cable));
	}
	MIDICableUSBHosted ordinary;
	ordinary.vendorId = 0x1235;
	ordinary.productId = 0x0062;
	createSpecificMidiDevice(ordinary);
	POINTERS_EQUAL(nullptr, getSpecificMidiDevice(ordinary));
}

// One known only by its name, as from a file without its ID, gets its device once it's plugged in and gives its ID.
TEST(SpecificMidiDeviceTests, AHostedCableGetsItsDeviceOnceItsIDIsKnown) {
	using namespace MIDIDeviceManager;
	String name;
	name.set("Launch Control XL");
	MIDICableUSBHosted* cable = getOrCreateHostedMIDIDeviceFromDetails(&name, 0, 0);
	POINTERS_EQUAL(nullptr, getSpecificMidiDevice(*cable));

	POINTERS_EQUAL(cable, getOrCreateHostedMIDIDeviceFromDetails(&name, 0x1235, 0x0061));
	SpecificMidiDevice* device = getSpecificMidiDevice(*cable);
	CHECK(device != nullptr);
	// Seen again, it keeps the one it has
	getOrCreateHostedMIDIDeviceFromDetails(&name, 0x1235, 0x0061);
	POINTERS_EQUAL(device, getSpecificMidiDevice(*cable));

	destroy(device);
	POINTERS_EQUAL(nullptr, getSpecificMidiDevice(*cable));
	hostedMIDIDevices.removeElement(0);
	hostedMIDIDevices.empty();
	cable->~MIDICableUSBHosted();
	delugeDealloc(cable);
}

// Hooks reach every device there is, and none that's gone, whichever order they go in.
TEST(SpecificMidiDeviceTests, HooksReachEveryDevice) {
	Instruments world;
	const FeatureOn on;
	followFirstThreeTracks(world);
	std::array<RecordingCable, 3> cables;
	MIDIDeviceLaunchControlXL first(cables[0]);
	{
		MIDIDeviceLaunchControlXL second(cables[1]);
		iterateAndCallSpecificDeviceHook(Hook::HOOK_ON_CHANGE_TRACK_STATE);
	}
	MIDIDeviceLaunchControlXL third(cables[2]);
	world.synth_clip->activeIfNoSolo = false;
	iterateAndCallSpecificDeviceHook(Hook::HOOK_ON_CHANGE_TRACK_STATE);
	CHECK_EQUAL(32, cables[0].sent.size());
	CHECK_EQUAL(16, cables[1].sent.size());
	CHECK_EQUAL(16, cables[2].sent.size());
}

TEST(SpecificMidiDeviceTests, ALaunchControlXLShowsTheTracksWhenTheyChange) {
	Instruments world;
	const FeatureOn on;
	followFirstThreeTracks(world);
	RecordingCable cable;
	MIDIDeviceLaunchControlXL device(cable);
	device.hookOnChangeTrackState();
	CHECK(cable.sent == ledsForTracks());

	// Nothing's changed
	cable.sent.clear();
	device.hookOnChangeTrackState();
	CHECK(cable.sent.empty());

	world.synth_clip->activeIfNoSolo = false;
	device.hookOnChangeTrackState();
	CHECK(cable.sent == ledsForTracks());
}

// One that's unplugged isn't taken to have been sent anything.
TEST(SpecificMidiDeviceTests, ALaunchControlXLIsSentNothingWhileUnplugged) {
	Instruments world;
	const FeatureOn on;
	followFirstThreeTracks(world);
	RecordingCable cable;
	cable.connectionFlags = 0;
	MIDIDeviceLaunchControlXL device(cable);
	device.hookOnChangeTrackState();
	CHECK(cable.sent.empty());
	cable.connectionFlags = 1;
	device.hookOnChangeTrackState();
	CHECK_EQUAL(16, cable.sent.size());
}

// A burst of changes is sent once, and turning the feature off clears the buttons, even with a change still to send.
TEST(SpecificMidiDeviceTests, TrackChangesAreSentOnceWhileTheFeatureIsOn) {
	Instruments world;
	followFirstThreeTracks(world);
	RecordingCable cable;
	MIDIDeviceLaunchControlXL device(cable);
	// Off, nothing's scheduled: it would fail the test (firmware_host::OnceTasks)
	trackStateChanged();

	firmware_host::OnceTasks tasks;
	const FeatureOn on;
	trackStateChanged();
	trackStateChanged();
	CHECK_EQUAL(1, tasks.run());
	CHECK_EQUAL(16, cable.sent.size());

	// Connected again, it's sent what it was before
	cable.sent.clear();
	device.hookOnConnected();
	CHECK_EQUAL(1, tasks.run());
	CHECK_EQUAL(16, cable.sent.size());

	cable.sent.clear();
	world.synth_clip->activeIfNoSolo = false;
	trackStateChanged();
	FeatureOn::set(RuntimeFeatureStateToggle::Off);
	iterateAndCallSpecificDeviceHook(Hook::HOOK_ON_CHANGE_TRACK_STATE);
	CHECK_EQUAL(1, tasks.run());
	CHECK_EQUAL(16, cable.sent.size());
	const launch_control_xl::LEDMessage clear = launch_control_xl::ledMessage({}, 0);
	CHECK(cable.sent.front() == SysEx(clear.begin(), clear.end()));
}

// Behind a computer, a unit is asked for only when there's something to show it, until one answers.
TEST(SpecificMidiDeviceTests, ALaunchControlXLBehindAComputerIsFoundWhenItAnswers) {
	Instruments world;
	followFirstThreeTracks(world);
	firmware_host::OnceTasks tasks;
	const FeatureOn on;
	{
		Computer computer;
		CHECK_EQUAL(0, computer.packets());
		tasks.run(); // A few seconds after it's connected
		tasks.run();
		CHECK_EQUAL(kRequestPackets, computer.packets());
		POINTERS_EQUAL(nullptr, Computer::device());

		Computer::answers();
		SpecificMidiDevice* device = Computer::device();
		CHECK(device != nullptr);
		tasks.run();
		CHECK_EQUAL(kLedPackets, computer.packets());

		// Answering again changes nothing
		Computer::answers();
		POINTERS_EQUAL(device, Computer::device());
		CHECK_EQUAL(0, tasks.run());

		// Found, it's not asked for again
		world.synth_clip->activeIfNoSolo = false;
		trackStateChanged();
		tasks.run();
		CHECK_EQUAL(kLedPackets, computer.packets());
	}
	POINTERS_EQUAL(nullptr, Computer::device());
}

// With the feature off, nothing's asked for, and a reply to other software's request is ignored.
TEST(SpecificMidiDeviceTests, NothingIsAskedOfAComputerWithTheFeatureOff) {
	Instruments world;
	firmware_host::OnceTasks tasks;
	Computer computer;
	tasks.run();
	CHECK_EQUAL(0, tasks.run());
	Computer::answers();
	POINTERS_EQUAL(nullptr, Computer::device());
	CHECK_EQUAL(0, computer.packets());
}

// The Lumi Keys is sent the song's root note and scale, in its own SysEx, on the cable it's connected by.
TEST(SpecificMidiDeviceTests, ALumiKeysIsSentTheKey) {
	Instruments world;
	world.song->key.rootNote = 62;
	world.song->key.modeNotes = NoteSet{0, 2, 4, 5, 7, 9, 11};
	RecordingCable cable;
	MIDIDeviceLumiKeys lumi(cable);

	const SysEx rootD{0xF0, 0x00, 0x21, 0x10, 0x77, 0x00, 0x10, 0x30, 0x43, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0xF7};
	const SysEx major{0xF0, 0x00, 0x21, 0x10, 0x77, 0x00, 0x10, 0x60, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7E, 0xF7};
	const SysEx chromatic{0xF0, 0x00, 0x21, 0x10, 0x77, 0x00, 0x10, 0x60,
	                      0x42, 0x04, 0x00, 0x00, 0x00, 0x00, 0x02, 0xF7};
	iterateAndCallSpecificDeviceHook(Hook::HOOK_ON_ENTER_SCALE_MODE);
	CHECK(cable.sent == (std::vector<SysEx>{rootD, major}));

	cable.sent.clear();
	iterateAndCallSpecificDeviceHook(Hook::HOOK_ON_EXIT_SCALE_MODE);
	CHECK(cable.sent == (std::vector<SysEx>{rootD, chromatic}));
}
