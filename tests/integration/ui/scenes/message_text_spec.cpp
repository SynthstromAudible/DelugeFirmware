/// @file
/// @brief What each engine message says: one example per code, raised the way the engine raises it, read as the user
///        sees it, so the words, the popup's kind and the route a code takes are held for every code.
///
/// Every code but `None` and `Count` is sampled here by name; the last example fails if a code is added without one.

#include "base/notify/message.h"
#include "base/notify/notice_queue.h"
#include "deluge/deluge.h"
#include "hid/display/display.h"
#include "support/popup_capture.h"
#include "util/notify.h"

#include <array>
#include <cstdint>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::base::notify::Message;
using deluge::base::notify::Notice;
using deluge::ui::scenes::spec::PopupCapture;

namespace {

/// @return What the user sees when the engine raises @p message as a popup, as its callers raise it.
std::string popup_of(Message message) {
	PopupCapture popups;
	deluge::base::notify::notice(message);
	return popups.seen_text();
}

/// @return What the user sees when the engine raises @p message on the console.
std::string console_of(Message message) {
	PopupCapture popups;
	deluge::base::notify::notice(message, Notice::Kind::Console);
	return popups.seen_text();
}

/// @return What the user sees when the USB host's slow routine reports @p message on the panel's console.
std::string usb_line_of(Message message) {
	PopupCapture popups;
	setTimeUSBInitializationEnds(0); // the hub's settling period is over
	consoleMessageIfAllBootedUp(message);
	return popups.seen_text();
}

/// Every code the examples below sample, in the order of the enum.
constexpr std::array kSampled{
    Message::UsbHubAttached,
    Message::UsbDeviceDetached,
    Message::UsbDeviceNotRecognized,
    Message::UsbDevicesMax,
    Message::HelloSysex,
    Message::ClipNotEmpty,
    Message::NoFreeChannelSlotsAvailableInSong,
    Message::NoAvailableChannels,
    Message::NoUnusedChannelsAvailable,
    Message::SdCardError,
    Message::ParameterAutomationDeleted,
    Message::ExportCancelled,
    Message::StemNameTooLong,
    Message::RebootToUseThisSdCard,
    Message::NextSongAfterTake,
    Message::NextSongAfterSlice,
    Message::FollowingExternalClock,
    Message::SyncNudged,
    Message::CantGrabTempoFromClip,
    Message::AudioTrackHasNoInputChannel,
    Message::CreateOverdubFromWhichClip,
    Message::FactoryReset,
};

} // namespace

// clang-format off
describe message_text("engine messages", $ {
	it("says UsbHubAttached as the USB hub line", _ {
		expect(usb_line_of(Message::UsbHubAttached)).to_equal(std::string{"console: USB hub attached\n"});
	});
	it("says UsbDeviceDetached as the USB device line", _ {
		expect(usb_line_of(Message::UsbDeviceDetached)).to_equal(std::string{"console: USB device detached\n"});
		expect(console_of(Message::UsbDeviceDetached)).to_equal(std::string{"console: USB device detached\n"});
	});
	it("says UsbDeviceNotRecognized as the USB device line", _ {
		expect(usb_line_of(Message::UsbDeviceNotRecognized)).to_equal(std::string{"console: USB device not recognized\n"});
	});
	it("says UsbDevicesMax as the USB hosting line", _ {
		expect(usb_line_of(Message::UsbDevicesMax)).to_equal(std::string{"console: Maximum number of USB devices already hosted\n"});
	});
	it("says nothing on the console while a hub's devices are still enumerating", _ {
		PopupCapture popups;
		setTimeUSBInitializationEnds(1 << 30);
		consoleMessageIfAllBootedUp(Message::UsbDeviceDetached);
		setTimeUSBInitializationEnds(0);
		expect(popups.seen_text()).to_equal(std::string{});
	});
	it("says HelloSysex", _ {
		expect(popup_of(Message::HelloSysex)).to_equal(std::string{"popup: hello sysex\n"});
	});
	it("says ClipNotEmpty", _ {
		expect(popup_of(Message::ClipNotEmpty)).to_equal(std::string{"popup: Clip not empty\n"});
	});
	it("says NoFreeChannelSlotsAvailableInSong", _ {
		expect(popup_of(Message::NoFreeChannelSlotsAvailableInSong))
		    .to_equal(std::string{"popup: No free channel slots available in song\n"});
	});
	it("says NoAvailableChannels", _ {
		expect(popup_of(Message::NoAvailableChannels)).to_equal(std::string{"popup: No available channels\n"});
	});
	it("says NoUnusedChannelsAvailable", _ {
		expect(popup_of(Message::NoUnusedChannelsAvailable)).to_equal(std::string{"popup: No unused channels available\n"});
	});
	it("says SdCardError", _ {
		expect(popup_of(Message::SdCardError)).to_equal(std::string{"popup: SD card error\n"});
	});
	it("says ParameterAutomationDeleted", _ {
		expect(popup_of(Message::ParameterAutomationDeleted)).to_equal(std::string{"popup: Parameter automation deleted\n"});
	});
	it("says ExportCancelled", _ {
		expect(popup_of(Message::ExportCancelled)).to_equal(std::string{"popup: Export Cancelled\n"});
	});
	it("says StemNameTooLong", _ {
		expect(popup_of(Message::StemNameTooLong)).to_equal(std::string{"popup: Export stopped: name too long\n"});
	});
	it("says RebootToUseThisSdCard", _ {
		expect(popup_of(Message::RebootToUseThisSdCard)).to_equal(std::string{"popup: Reboot to use this SD card\n"});
	});
	it("says NextSongAfterTake", _ {
		expect(popup_of(Message::NextSongAfterTake)).to_equal(std::string{"popup: Next song after take\n"});
	});
	it("says NextSongAfterSlice", _ {
		expect(popup_of(Message::NextSongAfterSlice)).to_equal(std::string{"popup: Next song after slice\n"});
	});
	it("says FollowingExternalClock", _ {
		expect(popup_of(Message::FollowingExternalClock)).to_equal(std::string{"popup: Following external clock\n"});
	});
	it("says SyncNudged", _ {
		expect(popup_of(Message::SyncNudged)).to_equal(std::string{"popup: Sync nudged\n"});
	});
	it("says CantGrabTempoFromClip", _ {
		expect(popup_of(Message::CantGrabTempoFromClip)).to_equal(std::string{"popup: Can't grab tempo from clip\n"});
	});
	it("says AudioTrackHasNoInputChannel", _ {
		expect(popup_of(Message::AudioTrackHasNoInputChannel))
		    .to_equal(std::string{"popup: Audio track has no input channel\n"});
	});
	it("says CreateOverdubFromWhichClip", _ {
		expect(popup_of(Message::CreateOverdubFromWhichClip))
		    .to_equal(std::string{"popup: Create overdub from which clip?\n"});
	});
	it("says FactoryReset", _ {
		expect(popup_of(Message::FactoryReset)).to_equal(std::string{"popup: Factory Reset\n"});
	});
	it("samples every code the engine can raise", _ {
		expect(static_cast<int>(kSampled.size())).to_equal(static_cast<int>(Message::Count) - 1);
		for (size_t i = 0; i < kSampled.size(); i++) {
			expect(static_cast<int>(kSampled[i])).to_equal(static_cast<int>(i) + 1);
		}
	});
	it("says nothing for no message", _ {
		expect(popup_of(Message::None)).to_equal(std::string{"popup: \n"});
	});
});

DELUGE_SPEC(message_text_spec, message_text)
