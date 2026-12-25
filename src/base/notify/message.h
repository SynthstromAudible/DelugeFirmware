#pragma once

import std.compat;

/// @file
/// @brief The words the layers below the UI raise as a code. They name what happened; the UI's map
///        (`ui/scenes/services/message_text.h`) names the `TextId` that says it, in the locale in use.

namespace deluge::base::notify {

/// @brief One notice the layers below the UI raise, named after what it says. 0 names none, so a `Notice` that
///        carries no message stays a text or an l10n id. Nothing stores a message by number across a build: a notice
///        lives in the queue until the shell's tick drains it.
enum class Message : uint8_t {
	None = 0,
	// The USB host stack's events, console lines
	UsbHubAttached,
	UsbDeviceDetached,
	UsbDeviceNotRecognized,
	UsbDevicesMax,
	// A "popup" sysex from the computer
	HelloSysex,
	// Instrument and output changes, refused
	ClipNotEmpty,
	NoFreeChannelSlotsAvailableInSong,
	NoAvailableChannels,
	NoUnusedChannelsAvailable,
	// A favourites bank write failed
	SdCardError,
	// A write while recording that deleted the lane's automation
	ParameterAutomationDeleted,
	// Stem export stopping
	ExportCancelled,
	StemNameTooLong,
	// The card
	RebootToUseThisSdCard,
	// Playback
	NextSongAfterTake,
	NextSongAfterSlice,
	FollowingExternalClock,
	SyncNudged,
	CantGrabTempoFromClip,
	AudioTrackHasNoInputChannel,
	CreateOverdubFromWhichClip,
	// The device's settings
	FactoryReset,
	/// One past the last: the count of codes, with `None`.
	Count,
};

/// @brief Where a message sits in a notice's string id: ids from here up are messages, ids below are l10n strings.
///        The l10n table is a few thousand strings long, far below this.
constexpr uint16_t kMessageIdBase = 0x8000;

/// @brief The string id a notice carries for @p message.
/// @param message The code.
/// @return `kMessageIdBase` plus the code.
[[nodiscard]] constexpr uint16_t id_of(Message message) {
	return static_cast<uint16_t>(kMessageIdBase + std::to_underlying(message));
}

/// @param string_id A notice's string id.
/// @return Whether it carries a message rather than an l10n string.
[[nodiscard]] constexpr bool is_message_id(uint16_t string_id) {
	return string_id >= kMessageIdBase;
}

/// @param string_id A notice's string id; `is_message_id` holds.
/// @return The message it carries; `Message::None` when the number is past the last code.
[[nodiscard]] constexpr Message message_of(uint16_t string_id) {
	const auto code = static_cast<uint16_t>(string_id - kMessageIdBase);
	return code < std::to_underlying(Message::Count) ? static_cast<Message>(code) : Message::None;
}

} // namespace deluge::base::notify
