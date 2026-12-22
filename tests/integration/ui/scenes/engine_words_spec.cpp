/// @file
/// @brief The words the UI says over engine calls that carry none: the resets, the tempo automation's clearing, the
///        song transpose's refusal, the record threshold's readout, a CC's and a MIDI cable's name.
///
/// Each example asserts what the user sees (`PopupCapture::seen`), the route left out, so the text and the popup's
/// kind are held whichever way a notice reaches the screen.

#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "support/popup_capture.h"
#include "support/session_rig.h"
#include "support/session_song.h"

#include "gui/ui/shell_host/cc_names.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/midi_devices.h"
#include "gui/ui/threshold_readout.h"
#include "io/midi/midi_device_manager.h"
#include "model/instrument/midi_instrument.h"
#include "model/song/song.h"
#include "support/host_flash.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"

#include <cstdint>
#include <etl/string.h>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace ss = deluge::ui::test::session;
using deluge::ui::scenes::context_menu::DescriptorId;
using deluge::ui::scenes::spec::PopupCapture;

namespace {

/// @return What the user sees from the popups @p capture holds, one per element.
std::vector<std::string> seen_of(const PopupCapture& capture) {
	return capture.seen();
}

/// @return "up" or "gone" for whether a readout is up, so an example compares text.
std::string state_of(bool up) {
	return up ? "up" : "gone";
}

/// @return The name the screen shows for @p cc on @p instrument.
std::string cc_name(MIDIInstrument& instrument, int32_t cc) {
	etl::string<30> name;
	(void)deluge::gui::shell_host::append_cc_name(name, cc, instrument.getNameFromCC(cc));
	return std::string{name.c_str()};
}

/// @return What the user sees when @p reset's menu item is accepted.
std::vector<std::string> accepted(deluge::ui::scenes::context_menu::DescriptorId reset) {
	deluge::ui::scenes::menu::MenuContext ctx{};
	ctx.ports = deluge::gui::shell_host::host_ports();
	PopupCapture popups;
	(void)deluge::ui::scenes::context_menu::descriptor(reset).accept(ctx, 0);
	return popups.seen();
}

} // namespace

// clang-format off
describe engine_words("the words the UI says over engine calls", $ {
	it("says Reset MIDI Follow when MIDI follow is reset", _ {
		deluge::ui::scenes::spec::ErasedFlash flash;
		expect(accepted(DescriptorId::ResetMidiFollow).front()).to_equal(std::string{"popup: Reset MIDI Follow"});
	});

	it("says Reset MIDI Devices when the MIDI devices are reset", _ {
		deluge::ui::scenes::spec::ErasedFlash flash;
		expect(accepted(DescriptorId::ResetMidiDevices).front()).to_equal(std::string{"popup: Reset MIDI Devices"});
	});

	it("says Reset Community Features when the community features are reset", _ {
		deluge::ui::scenes::spec::ErasedFlash flash;
		expect(accepted(DescriptorId::ResetCommunityFeatures).front())
		    .to_equal(std::string{"popup: Reset Community Features"});
	});

	it("says Reset Flash when the settings are reset", _ {
		deluge::ui::scenes::spec::ErasedFlash flash;
		expect(accepted(DescriptorId::ResetFlash).front()).to_equal(std::string{"popup: Reset Flash"});
	});

	it("shows the record threshold's mode Disabled", _ {
		ss::Rig rig{ss::SongKind::Boot};
		currentSong->thresholdRecordingMode = ThresholdRecordingMode::OFF;
		PopupCapture popups;
		deluge::gui::ui::threshold_readout::turn(*currentSong, 0);
		expect(seen_of(popups)).to_equal(std::vector<std::string>{"persistent: Threshold: Disabled"});
	});

	it("shows the record threshold's mode Low", _ {
		ss::Rig rig{ss::SongKind::Boot};
		currentSong->thresholdRecordingMode = ThresholdRecordingMode::LOW;
		PopupCapture popups;
		deluge::gui::ui::threshold_readout::turn(*currentSong, 0);
		expect(seen_of(popups)).to_equal(std::vector<std::string>{"persistent: Threshold: Low"});
	});

	it("shows the record threshold's mode Medium", _ {
		ss::Rig rig{ss::SongKind::Boot};
		currentSong->thresholdRecordingMode = ThresholdRecordingMode::MEDIUM;
		PopupCapture popups;
		deluge::gui::ui::threshold_readout::turn(*currentSong, 0);
		expect(seen_of(popups)).to_equal(std::vector<std::string>{"persistent: Threshold: Medium"});
	});

	it("shows the record threshold's mode High", _ {
		ss::Rig rig{ss::SongKind::Boot};
		currentSong->thresholdRecordingMode = ThresholdRecordingMode::HIGH;
		PopupCapture popups;
		deluge::gui::ui::threshold_readout::turn(*currentSong, 0);
		expect(seen_of(popups)).to_equal(std::vector<std::string>{"persistent: Threshold: High"});
	});

	it("edits the record threshold only while its readout is up", _ {
		ss::Rig rig{ss::SongKind::Boot};
		currentSong->thresholdRecordingMode = ThresholdRecordingMode::OFF;
		deluge::base::notify::popup_slot_taken(); // an earlier readout is not this one
		PopupCapture popups;
		deluge::gui::ui::threshold_readout::turn(*currentSong, 1); // not up: shows without editing
		const std::string after_show = state_of(deluge::gui::ui::threshold_readout::up());
		deluge::gui::ui::threshold_readout::turn(*currentSong, 1); // up: edits
		deluge::gui::ui::threshold_readout::turn(*currentSong, 5); // clamps at the last
		deluge::gui::ui::threshold_readout::turn(*currentSong, -1);
		expect(seen_of(popups))
		    .to_equal(std::vector<std::string>{"persistent: Threshold: Disabled", "persistent: Threshold: Low",
		                                       "persistent: Threshold: High", "persistent: Threshold: Medium"});
		expect(after_show).to_equal(std::string{"up"});
		deluge::base::notify::popup_slot_taken();
		expect(state_of(deluge::gui::ui::threshold_readout::up())).to_equal(std::string{"gone"});
	});

	it("names no CC 'No param'", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		MIDIInstrument instrument;
		expect(cc_name(instrument, CC_NUMBER_NONE)).to_equal(std::string{"No param"});
	});

	it("names the pitch bend CC 'Pitch bend'", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		MIDIInstrument instrument;
		expect(cc_name(instrument, CC_NUMBER_PITCH_BEND)).to_equal(std::string{"Pitch bend"});
	});

	it("names the aftertouch CC 'Channel pressure'", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		MIDIInstrument instrument;
		expect(cc_name(instrument, CC_NUMBER_AFTERTOUCH)).to_equal(std::string{"Channel pressure"});
	});

	it("names the mod wheel and the Y axis CCs 'Mod wheel'", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		MIDIInstrument instrument;
		expect(cc_name(instrument, CC_EXTERNAL_MOD_WHEEL)).to_equal(std::string{"Mod wheel"});
		expect(cc_name(instrument, CC_NUMBER_Y_AXIS)).to_equal(std::string{"Mod wheel"});
	});

	it("names any other CC by its number", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		MIDIInstrument instrument;
		expect(cc_name(instrument, 74)).to_equal(std::string{"CC 74"});
	});

	it("names the DIN ports", _ {
		expect(std::string{deluge::gui::shell_host::displayName(MIDIDeviceManager::dinMIDIPorts)})
		    .to_equal(std::string{"DIN ports"});
	});

	it("names the first upstream port", _ {
		expect(std::string{deluge::gui::shell_host::displayName(MIDIDeviceManager::upstreamUSBMIDICable1)})
		    .to_equal(std::string{"upstream USB port 1"});
	});

	it("names the second upstream port", _ {
		expect(std::string{deluge::gui::shell_host::displayName(MIDIDeviceManager::upstreamUSBMIDICable2)})
		    .to_equal(std::string{"upstream USB port 2"});
	});

	it("names the third upstream port", _ {
		expect(std::string{deluge::gui::shell_host::displayName(MIDIDeviceManager::upstreamUSBMIDICable3)})
		    .to_equal(std::string{"upstream USB port 3 (sysex)"});
	});
});
// clang-format on

DELUGE_SPEC(engine_words_spec, engine_words)
