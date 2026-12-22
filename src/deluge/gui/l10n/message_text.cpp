#include "gui/l10n/message_text.h"
#include "base/notify/message.h"
#include "gui/l10n/strings.h"

import std.compat;

namespace deluge::l10n {

String message_string(base::notify::Message message) {
	using base::notify::Message;
	// Every code is named, so a code added without its text does not compile (-Werror=switch).
	switch (message) {
	case Message::UsbHubAttached:
		return String::STRING_FOR_USB_HUB_ATTACHED;
	case Message::UsbDeviceDetached:
		return String::STRING_FOR_USB_DEVICE_DETACHED;
	case Message::UsbDeviceNotRecognized:
		return String::STRING_FOR_USB_DEVICE_NOT_RECOGNIZED;
	case Message::UsbDevicesMax:
		return String::STRING_FOR_USB_DEVICES_MAX;
	case Message::HelloSysex:
		return String::STRING_FOR_HELLO_SYSEX;
	case Message::ClipNotEmpty:
		return String::STRING_FOR_CLIP_NOT_EMPTY;
	case Message::NoFreeChannelSlotsAvailableInSong:
		return String::STRING_FOR_NO_FREE_CHANNEL_SLOTS_AVAILABLE_IN_SONG;
	case Message::NoAvailableChannels:
		return String::STRING_FOR_NO_AVAILABLE_CHANNELS;
	case Message::NoUnusedChannelsAvailable:
		return String::STRING_FOR_NO_UNUSED_CHANNELS_AVAILABLE;
	case Message::SdCardError:
		return String::STRING_FOR_SD_CARD_ERROR;
	case Message::ParameterAutomationDeleted:
		return String::STRING_FOR_PARAMETER_AUTOMATION_DELETED;
	case Message::ExportCancelled:
		return String::STRING_FOR_STOP_EXPORT_STEMS;
	case Message::StemNameTooLong:
		return String::STRING_FOR_STEM_NAME_TOO_LONG;
	case Message::RebootToUseThisSdCard:
		return String::STRING_FOR_REBOOT_TO_USE_THIS_SD_CARD;
	case Message::NextSongAfterTake:
		return String::STRING_FOR_NEXT_SONG_AFTER_TAKE;
	case Message::NextSongAfterSlice:
		return String::STRING_FOR_NEXT_SONG_AFTER_SLICE;
	case Message::FollowingExternalClock:
		return String::STRING_FOR_FOLLOWING_EXTERNAL_CLOCK;
	case Message::SyncNudged:
		return String::STRING_FOR_SYNC_NUDGED;
	case Message::CantGrabTempoFromClip:
		return String::STRING_FOR_CANT_GRAB_TEMPO_FROM_CLIP;
	case Message::AudioTrackHasNoInputChannel:
		return String::STRING_FOR_AUDIO_TRACK_HAS_NO_INPUT_CHANNEL;
	case Message::CreateOverdubFromWhichClip:
		return String::STRING_FOR_CREATE_OVERDUB_FROM_WHICH_CLIP;
	case Message::None:
	case Message::Count:
		break;
	}
	return String::EMPTY_STRING;
}

} // namespace deluge::l10n
