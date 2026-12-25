#include "ui/scenes/services/message_text.h"

#include "base/notify/message.h"

import deluge.ui.l10n.id;

namespace deluge::ui::scenes::services {

using l10n::TextId;

TextId message_string(base::notify::Message message) {
	using base::notify::Message;
	// Every code is named, so a code added without its text does not compile (-Werror=switch).
	switch (message) {
	case Message::UsbHubAttached:
		return TextId::UsbHubAttached;
	case Message::UsbDeviceDetached:
		return TextId::UsbDeviceDetached;
	case Message::UsbDeviceNotRecognized:
		return TextId::UsbDeviceNotRecognized;
	case Message::UsbDevicesMax:
		return TextId::UsbDevicesMax;
	case Message::HelloSysex:
		return TextId::HelloSysex;
	case Message::ClipNotEmpty:
		return TextId::ClipNotEmpty;
	case Message::NoFreeChannelSlotsAvailableInSong:
		return TextId::NoFreeChannelSlotsAvailableInSong;
	case Message::NoAvailableChannels:
		return TextId::NoAvailableChannels;
	case Message::NoUnusedChannelsAvailable:
		return TextId::NoUnusedChannelsAvailable;
	case Message::SdCardError:
		return TextId::SdCardError;
	case Message::ParameterAutomationDeleted:
		return TextId::ParameterAutomationDeleted;
	case Message::ExportCancelled:
		return TextId::StopExportStems;
	case Message::StemNameTooLong:
		return TextId::StemNameTooLong;
	case Message::RebootToUseThisSdCard:
		return TextId::RebootToUseThisSdCard;
	case Message::NextSongAfterTake:
		return TextId::NextSongAfterTake;
	case Message::NextSongAfterSlice:
		return TextId::NextSongAfterSlice;
	case Message::FollowingExternalClock:
		return TextId::FollowingExternalClock;
	case Message::SyncNudged:
		return TextId::SyncNudged;
	case Message::CantGrabTempoFromClip:
		return TextId::CantGrabTempoFromClip;
	case Message::AudioTrackHasNoInputChannel:
		return TextId::AudioTrackHasNoInputChannel;
	case Message::CreateOverdubFromWhichClip:
		return TextId::CreateOverdubFromWhichClip;
	case Message::FactoryReset:
		return TextId::FactoryReset;
	case Message::None:
	case Message::Count:
		break;
	}
	return TextId::Empty;
}

} // namespace deluge::ui::scenes::services
