// The song's own settings as one record of parts: an undo puts back each part a step changed, on its own, and clashes
// where a later write changed the same part; the transport the file holds comes and goes through it.
#include "project/parts.h"
#include "project/song_settings.h"
#include "project/transport.h"

#include <cstdint>
#include <optional>

#include <cppspec.hpp>

using deluge::project::restore3;
using deluge::project::SongSettings;
using deluge::project::SyncScaling;
using deluge::project::take_transport;
using deluge::project::Transport;
using deluge::project::transport_of;

// clang-format off
describe song_settings("the song's settings as one record of parts", ${
	it("restores each part on its own", _ {
		const SongSettings a{};
		SongSettings b = a;
		b.samples_per_timer_tick_big = uint64_t{3} << 32;
		SongSettings now = b;
		now.reverb.room_size = 0.5F;
		const auto restored = restore3(a, b, now);
		expect(restored.has_value()).to_be_true();
		expect(restored->samples_per_timer_tick_big).to_equal(a.samples_per_timer_tick_big);
		expect(restored->reverb.room_size).to_equal(0.5F);
	});

	it("clashes when a later write changed the same part", _ {
		const SongSettings a{};
		SongSettings b = a;
		b.samples_per_timer_tick_big = uint64_t{3} << 32;
		SongSettings now = b;
		now.samples_per_timer_tick_big = uint64_t{5} << 32;
		expect(restore3(a, b, now).has_value()).to_be_false();
	});

	it("keeps the clip and its offset together", _ {
		const SongSettings a{};
		SongSettings b = a;
		b.sync_scaling = SyncScaling{.clip_id = 7, .offset_from_bpm = 1};
		SongSettings now = b;
		now.sync_scaling = SyncScaling{.clip_id = 9, .offset_from_bpm = 2};
		expect(restore3(a, b, now).has_value()).to_be_false();
	});

	it("round-trips a transport", _ {
		Transport t{};
		t.samples_per_timer_tick_big = (uint64_t{2} << 32) + 12345;
		t.inside_world_tick_magnitude = 2;
		t.inside_world_tick_magnitude_offset_from_bpm = -1;
		t.sync_scaling_clip_id = 11;
		SongSettings s{};
		take_transport(s, t);
		expect(s.clock_scale).to_equal(2);
		expect(s.input_tick_magnitude()).to_equal(1);
		const Transport back = transport_of(s);
		expect(back.samples_per_timer_tick_big).to_equal(t.samples_per_timer_tick_big);
		expect(back.inside_world_tick_magnitude).to_equal(2);
		expect(back.inside_world_tick_magnitude_offset_from_bpm).to_equal(-1);
		expect(back.sync_scaling_clip_id).to_equal(std::optional<uint32_t>{11});
	});
});
// clang-format on

CPPSPEC_SPEC(song_settings)
