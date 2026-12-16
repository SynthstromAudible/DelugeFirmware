#pragma once

/// @file
/// @brief The walk a MIDI or CV track takes to its next channel when its preset is navigated.

#include "project/track_kind.h"

#include <cstdint>
#include <functional>
#include <optional>

namespace deluge::project {

/// @brief Which channels a navigation may land on.
enum class ChannelAvailability : uint8_t {
	Any,                ///< every channel
	NotActiveInSession, ///< a channel whose track has no clip in session that keeps it (the clip moves on its own)
	Unused,             ///< a channel no track sits on (the whole track moves)
};

/// @brief A MIDI or CV channel and, for MIDI, its suffix: -1 for none, 0 to 25 for the letters.
struct Channel {
	int32_t channel = 0;
	int32_t suffix = -1;
	friend bool operator==(const Channel&, const Channel&) = default;
};

/// @brief What the walk asks the song about a channel. A navigating MIDI track that gives its channel up is left out of
///        every answer, so its own channel counts as free.
struct ChannelQuery {
	/// Whether a track of the kind on the channel has a clip in session that keeps it there.
	std::function<bool(TrackKind kind, Channel channel)> in_session;
	/// Whether a track of the kind sits on the channel.
	std::function<bool(TrackKind kind, Channel channel)> taken;
	/// The highest MIDI suffix in use on a channel; -1 when none is, and for every channel past the sixteen.
	std::function<int32_t(int32_t channel)> max_suffix;
};

/// @brief The next channel from @p from, the way @p offset turns, that @p availability allows.
///
/// MIDI steps through each channel's suffixes, one past the highest in use, then on through the sixteen channels, the
/// two MPE zones and the transpose, round to channel 0. CV steps through channel 1, channel 2 and both.
/// @param kind            `TrackKind::MIDI_OUT` or `TrackKind::CV`; any other kind has no channel to walk.
/// @param from            The track's channel.
/// @param offset          Which way: one step up when positive, down otherwise, whatever its size.
/// @param availability    Which channels it may land on.
/// @param old_replaceable The track gives its channel up: a CV track on both may land on either.
/// @param query           The song's answers.
/// @return The channel, or none when the walk came back round to @p from.
[[nodiscard]] std::optional<Channel> next_free_channel(TrackKind kind, Channel from, int32_t offset,
                                                       ChannelAvailability availability, bool old_replaceable,
                                                       const ChannelQuery& query);

} // namespace deluge::project
