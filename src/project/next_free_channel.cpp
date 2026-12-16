#include "project/next_free_channel.h"
#include "project/midi_channels.h"
#include "project/track_kind.h"
#include <cstdint>
#include <optional>

namespace deluge::project {
namespace {

/// The highest MIDI suffix: z.
constexpr int32_t kMaxSuffix = 25;
/// CV's channels: 1, 2, and both.
constexpr int32_t kCvChannels = 3;
constexpr int32_t kCvBoth = 2;
/// More steps than the MIDI ring holds (19 channels of at most 27 suffixes), so a walk always ends.
constexpr int32_t kMaxSteps = 19 * (kMaxSuffix + 2) + 1;

/// The MIDI channel after (@p step 1) or before (-1) @p channel in the ring of the sixteen channels, the two MPE zones
/// and the transpose.
int32_t next_midi_channel(int32_t channel, int32_t step) {
	const int32_t next = channel + step;
	if (step > 0) {
		if (next > kMidiChannelUpperZone && next < kMidiChannelTranspose) {
			return kMidiChannelTranspose;
		}
		return next > kMidiChannelTranspose ? 0 : next;
	}
	if (next < 0) {
		return kMidiChannelTranspose;
	}
	return next > kMidiChannelUpperZone && next < kMidiChannelTranspose ? kMidiChannelUpperZone : next;
}

/// Whether @p availability lets the walk land on @p at.
bool allowed(TrackKind kind, Channel at, ChannelAvailability availability, const ChannelQuery& query) {
	switch (availability) {
	case ChannelAvailability::Any:
		return true;
	case ChannelAvailability::NotActiveInSession:
		return !query.in_session(kind, at);
	case ChannelAvailability::Unused:
		return !query.taken(kind, at);
	}
	return false;
}

std::optional<Channel> walk_midi(Channel from, int32_t step, ChannelAvailability availability,
                                 const ChannelQuery& query) {
	Channel at = from;
	for (int32_t i = 0; i < kMaxSteps; ++i) {
		at.suffix += step;
		if (step < 0 && at.suffix < -1) {
			at.channel = next_midi_channel(at.channel, step);
			at.suffix = query.max_suffix(at.channel);
		}
		else if (step > 0 && (at.suffix > kMaxSuffix || at.suffix > query.max_suffix(at.channel))) {
			at.channel = next_midi_channel(at.channel, step);
			at.suffix = -1;
		}
		if (at == from) {
			return std::nullopt;
		}
		if (allowed(TrackKind::MIDI_OUT, at, availability, query)) {
			return at;
		}
	}
	return std::nullopt;
}

std::optional<Channel> walk_cv(Channel from, int32_t step, ChannelAvailability availability, bool old_replaceable,
                               const ChannelQuery& query) {
	int32_t at = from.channel;
	for (int32_t i = 0; i < kCvChannels; ++i) {
		at = (at + step + kCvChannels) % kCvChannels;
		if (at == from.channel) {
			return std::nullopt;
		}
		// Both needs the channel the track does not already hold.
		const int32_t other = from.channel == 0 ? 1 : 0;
		const Channel searched{.channel = at == kCvBoth ? other : at, .suffix = -1};
		// A track on both that gives them up frees whichever it lands on.
		const bool frees_both =
		    from.channel == kCvBoth && old_replaceable && availability == ChannelAvailability::Unused;
		if (frees_both || allowed(TrackKind::CV, searched, availability, query)) {
			return Channel{.channel = at, .suffix = -1};
		}
	}
	return std::nullopt;
}

} // namespace

std::optional<Channel> next_free_channel(TrackKind kind, Channel from, int32_t offset, ChannelAvailability availability,
                                         bool old_replaceable, const ChannelQuery& query) {
	const int32_t step = offset > 0 ? 1 : -1;
	switch (kind) {
	case TrackKind::MIDI_OUT:
		return walk_midi(from, step, availability, query);
	case TrackKind::CV:
		return walk_cv(from, step, availability, old_replaceable, query);
	case TrackKind::SYNTH:
	case TrackKind::KIT:
	case TrackKind::AUDIO:
		return std::nullopt;
	}
	return std::nullopt;
}

} // namespace deluge::project
