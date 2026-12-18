// project::next_free_channel: the channel a MIDI or CV track's preset navigation lands on, over a song given as a table
// of taken channels, channels kept in session and each channel's highest suffix.
#include "project/next_free_channel.h"

#include "project/midi_channels.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "project/track_kind.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::project::Channel;
using deluge::project::ChannelAvailability;
using deluge::project::ChannelQuery;
using deluge::project::kMidiChannelLowerZone;
using deluge::project::kMidiChannelTranspose;
using deluge::project::kMidiChannelUpperZone;
using deluge::project::TrackKind;

namespace {

/// One walk and where it lands.
struct Row {
	TrackKind kind;
	Channel from;
	int32_t offset;
	ChannelAvailability availability;
	bool old_replaceable;
	std::vector<Channel> taken;
	std::vector<Channel> in_session;
	std::map<int32_t, int32_t> max_suffix;
	std::optional<Channel> expected;
};

constexpr TrackKind kMidi = TrackKind::MIDI_OUT;
constexpr TrackKind kCv = TrackKind::CV;
constexpr auto kAny = ChannelAvailability::Any;
constexpr auto kUnused = ChannelAvailability::Unused;
constexpr auto kNotActive = ChannelAvailability::NotActiveInSession;
constexpr Channel cv(int32_t channel) {
	return {.channel = channel, .suffix = -1};
}
constexpr Channel midi(int32_t channel, int32_t suffix = -1) {
	return {.channel = channel, .suffix = suffix};
}

/// Every MIDI slot the walk can reach: the ring's channels, each with no suffix.
std::vector<Channel> every_midi_channel() {
	std::vector<Channel> all;
	for (int32_t c = 0; c <= kMidiChannelUpperZone; ++c) {
		all.push_back(midi(c));
	}
	all.push_back(midi(kMidiChannelTranspose));
	return all;
}

std::string text(const std::optional<Channel>& c) {
	return c ? std::format("{}/{}", c->channel, c->suffix) : std::string{"none"};
}

std::string run(const Row& row) {
	const auto has = [](const std::vector<Channel>& set, Channel c) { return std::ranges::find(set, c) != set.end(); };
	const ChannelQuery query{.in_session = [&](TrackKind, Channel c) { return has(row.in_session, c); },
	                         .taken = [&](TrackKind, Channel c) { return has(row.taken, c); },
	                         .max_suffix =
	                             [&](int32_t channel) {
		                             const auto found = row.max_suffix.find(channel);
		                             return found == row.max_suffix.end() ? -1 : found->second;
	                             }};
	return text(deluge::project::next_free_channel(row.kind, row.from, row.offset, row.availability,
	                                               row.old_replaceable, query));
}

const std::vector<Row>& rows() {
	static const std::vector<Row> table{
	    // 0-4 CV steps 1 → 2 → both → 1, and back
	    {kCv, cv(0), 1, kAny, false, {}, {}, {}, cv(1)},
	    {kCv, cv(1), 1, kAny, false, {}, {}, {}, cv(2)},
	    {kCv, cv(2), 1, kAny, false, {}, {}, {}, cv(0)},
	    {kCv, cv(0), -1, kAny, false, {}, {}, {}, cv(2)},
	    // an accelerated turn still takes one step
	    {kCv, cv(0), -3, kAny, false, {}, {}, {}, cv(2)},
	    // 5 both needs the channel not held: channel 2 taken blocks both from channel 1, and the walk comes round
	    {kCv, cv(0), 1, kUnused, false, {cv(1)}, {}, {}, std::nullopt},
	    // 6 a track on both that gives them up may land on a taken one
	    {kCv, cv(2), 1, kUnused, true, {cv(0), cv(1)}, {}, {}, cv(0)},
	    // 7 one it keeps may not
	    {kCv, cv(2), 1, kUnused, false, {cv(0)}, {}, {}, cv(1)},
	    // 8 nor may one on channel 2 that passes both on its way: the track's own channel, not the last step, decides
	    {kCv, cv(1), 1, kUnused, true, {cv(0)}, {}, {}, std::nullopt},
	    // 9 kept in session
	    {kCv, cv(1), 1, kNotActive, false, {}, {cv(0)}, {}, std::nullopt},
	    // 10-13 MIDI suffixes: with none in use, on to the next channel; through those in use; past the highest, on
	    {kMidi, midi(3), 1, kAny, false, {}, {}, {}, midi(4)},
	    {kMidi, midi(3), 1, kAny, false, {}, {}, {{3, 1}}, midi(3, 0)},
	    {kMidi, midi(3, 1), 1, kAny, false, {}, {}, {{3, 1}}, midi(4)},
	    {kMidi, midi(3, 2), 1, kAny, false, {}, {}, {{3, 1}}, midi(4)},
	    // 14 left below no suffix: the channel before, at its highest suffix
	    {kMidi, midi(3), -1, kAny, false, {}, {}, {{2, 1}}, midi(2, 1)},
	    // 15-19 the ring: 0 ↔ transpose, 15 → lower zone, upper zone → transpose, transpose → upper zone
	    {kMidi, midi(0), -1, kAny, false, {}, {}, {}, midi(kMidiChannelTranspose)},
	    {kMidi, midi(kMidiChannelTranspose), 1, kAny, false, {}, {}, {}, midi(0)},
	    {kMidi, midi(15), 1, kAny, false, {}, {}, {}, midi(kMidiChannelLowerZone)},
	    {kMidi, midi(kMidiChannelUpperZone), 1, kAny, false, {}, {}, {}, midi(kMidiChannelTranspose)},
	    {kMidi, midi(kMidiChannelTranspose), -1, kAny, false, {}, {}, {}, midi(kMidiChannelUpperZone)},
	    // 20 the suffixes stop at z
	    {kMidi, midi(3, 25), 1, kAny, false, {}, {}, {{3, 30}}, midi(4)},
	    // 21 Unused skips a taken channel
	    {kMidi, midi(3), 1, kUnused, false, {midi(4)}, {}, {}, midi(5)},
	    // 22 NotActiveInSession skips one kept in session
	    {kMidi, midi(3), 1, kNotActive, false, {}, {midi(4)}, {}, midi(5)},
	    // 23 every other channel taken: round to the start
	    {kMidi, midi(3), 1, kUnused, false, every_midi_channel(), {}, {}, std::nullopt},
	    // 24 an accelerated turn still takes one step
	    {kMidi, midi(3), 5, kAny, false, {}, {}, {}, midi(4)},
	    // 25 a kind with no channel
	    {TrackKind::SYNTH, midi(3), 1, kAny, false, {}, {}, {}, std::nullopt},
	};
	return table;
}

} // namespace

// clang-format off
describe next_free_channel_spec_body("project::next_free_channel", ${
	it("lands where each row of the table says", _ {
		for (size_t i = 0; i < rows().size(); ++i) {
			expect(run(rows()[i])).to_equal(text(rows()[i].expected), std::format("row {}", i));
		}
	});
});
// clang-format on

DELUGE_SPEC(next_free_channel_spec, next_free_channel_spec_body)
