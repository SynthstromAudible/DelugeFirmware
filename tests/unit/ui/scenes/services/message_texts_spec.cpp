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

// Every engine message names the text it showed before `message_text` moved into the scenes' services, and the factory
// reset's code the text its l10n notice showed.

#include "ui/scenes/services/message_text.h"

#include "base/notify/message.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.l10n;
import std.compat;

using deluge::base::notify::Message;

namespace {

/// @brief A message and the text it shows.
struct MessageText {
	Message message;
	std::string_view text;
};

/// @brief Every message, in code order.
constexpr std::array kMessageTexts{
    MessageText{Message::UsbHubAttached, "USB hub attached"},
    MessageText{Message::UsbDeviceDetached, "USB device detached"},
    MessageText{Message::UsbDeviceNotRecognized, "USB device not recognized"},
    MessageText{Message::UsbDevicesMax, "Maximum number of USB devices already hosted"},
    MessageText{Message::HelloSysex, "hello sysex"},
    MessageText{Message::ClipNotEmpty, "Clip not empty"},
    MessageText{Message::NoFreeChannelSlotsAvailableInSong, "No free channel slots available in song"},
    MessageText{Message::NoAvailableChannels, "No available channels"},
    MessageText{Message::NoUnusedChannelsAvailable, "No unused channels available"},
    MessageText{Message::SdCardError, "SD card error"},
    MessageText{Message::ParameterAutomationDeleted, "Parameter automation deleted"},
    MessageText{Message::ExportCancelled, "Export Cancelled"},
    MessageText{Message::StemNameTooLong, "Export stopped: name too long"},
    MessageText{Message::RebootToUseThisSdCard, "Reboot to use this SD card"},
    MessageText{Message::NextSongAfterTake, "Next song after take"},
    MessageText{Message::NextSongAfterSlice, "Next song after slice"},
    MessageText{Message::FollowingExternalClock, "Following external clock"},
    MessageText{Message::SyncNudged, "Sync nudged"},
    MessageText{Message::CantGrabTempoFromClip, "Can't grab tempo from clip"},
    MessageText{Message::AudioTrackHasNoInputChannel, "Audio track has no input channel"},
    MessageText{Message::CreateOverdubFromWhichClip, "Create overdub from which clip?"},
    MessageText{Message::FactoryReset, "Factory Reset"},
};
static_assert(kMessageTexts.size() + 1 == std::to_underlying(Message::Count), "every message has its text here");

/// @brief The text @p message shows.
std::string shown(Message message) {
	return std::string{deluge::ui::l10n::text(deluge::ui::scenes::services::message_string(message))};
}

} // namespace

// clang-format off
describe message_texts("services::message_string", ${
	it("names every message's text as before", _ {
		for (const MessageText& entry : kMessageTexts) {
			expect(shown(entry.message)).to_equal(std::string{entry.text});
		}
	});
	it("names no text for no message and for a value past the codes", _ {
		expect(shown(Message::None)).to_equal(std::string{});
		expect(shown(Message::Count)).to_equal(std::string{});
	});
});
// clang-format on

DELUGE_SPEC(message_texts_spec, message_texts)
