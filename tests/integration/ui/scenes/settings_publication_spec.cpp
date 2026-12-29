/// @file
/// @brief The song's settings reach the render as a part of the pass's batch, taken whole at the top of a block; a
/// swap's incoming part is promoted at the swap.

#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/note/row_publication.h"
#include "model/song/settings_publication.h"
#include "model/song/song.h"
#include "model/topology/topology_publication.h"
#include "processing/engines/audio_engine.h"
#include "project/lane_write_scope.h"
#include "project/song_settings.h"

#include "support/current_song.h"
#include "support/song_fixture.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import std.compat;

namespace {
namespace spec = deluge::ui::scenes::spec;
using deluge::model::played_settings;
using deluge::model::SettingsPart;

/// A synth song made current.
spec::SongFixture& fresh() {
	static spec::SongFixture fixture = spec::make_synth_song();
	deluge::test::make_current(fixture.song);
	return fixture;
}

/// @brief @p song's settings with @p edit applied, as a load writes them: no step holds them.
template <class Edit>
void write(Song& song, Edit edit) {
	const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
	deluge::project::SongSettings after = song.settings();
	edit(after);
	song.writeSettings(after);
}

/// The pass's end: the batch handed over.
void pass(Song& song) {
	static_cast<void>(song.live.rows.publish(song));
}

/// @return The part the render reads for @p song, on the render tier.
const SettingsPart* on_render(const Song& song) {
	deluge::memory::noteRenderBlock(true);
	const SettingsPart* part = played_settings(song);
	deluge::memory::noteRenderBlock(false);
	return part;
}

/// The render's block top: the batch taken.
void take(Song& song) {
	deluge::memory::noteRenderBlock(true);
	song.live.rows.take(song);
	deluge::memory::noteRenderBlock(false);
}

/// Sets @p clip, of @p song, as the sync-scaling clip, @p length long.
void sync_to(Song& song, Clip& clip, uint32_t length) {
	const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
	song.setClipLength(&clip, length, false);
	song.setInputTickScaleClip(&clip);
}

} // namespace

// clang-format off
describe settings_publication_spec_body("the song's settings as a part of the pass's batch", $ {
	it("takes a settings write with the pass's batch", _ {
		Song& song = *fresh().song;
		pass(song);
		take(song);
		const float before = on_render(song)->settings->reverb.room_size;
		write(song, [](deluge::project::SongSettings& s) { s.reverb.room_size = s.reverb.room_size == 0.25f ? 0.5f : 0.25f; });
		const float after = song.settings().reverb.room_size;
		pass(song);
		expect(on_render(song)->settings->reverb.room_size).to_equal(before);
		take(song);
		expect(on_render(song)->settings->reverb.room_size).to_equal(after);
	});

	it("derives the input tick scale from the sync clip's length", _ {
		spec::SongFixture& f = fresh();
		sync_to(*f.song, *f.clip, 192);
		pass(*f.song);
		take(*f.song);
		expect(on_render(*f.song)->input_tick_scale).to_equal(3u);
		expect(on_render(*f.song)->sync_clip_id).to_equal(std::optional<uint32_t>{f.clip->id()});
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			f.song->setClipLength(f.clip, 320, false);
		}
		pass(*f.song);
		take(*f.song);
		expect(on_render(*f.song)->input_tick_scale).to_equal(5u);
		const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
		f.song->setInputTickScaleClip(nullptr);
	});

	it("stages nothing when the settings did not change", _ {
		Song& song = *fresh().song;
		pass(song);
		take(song);
		const SettingsPart* first = on_render(song);
		pass(song);
		take(song);
		expect(on_render(song)).to_equal(first);
	});

	it("promotes an incoming song's settings at its swap", _ {
		Song* const before = currentSong;
		spec::SongFixture incoming = spec::make_synth_song(); // made current as it is built
		deluge::test::make_current(before);
		write(*incoming.song, [](deluge::project::SongSettings& s) { s.reverb.pan = 7; });
		deluge::test::make_current(incoming.song);
		expect(on_render(*incoming.song)->settings->reverb.pan).to_equal(7);
		deluge::test::make_current(before);
	});

	it("drops a held part of a song that is no longer current", _ {
		Song* const before = currentSong;
		Song& old = *fresh().song;
		write(old, [](deluge::project::SongSettings& s) { s.reverb.pan = s.reverb.pan == 3 ? 4 : 3; });
		deluge::model::hold_settings(old);
		const uint32_t declined = deluge::model::batch_parts_declined();
		spec::SongFixture other = spec::make_synth_song();
		deluge::test::make_current(other.song);
		pass(*other.song);
		take(*other.song);
		expect(deluge::model::held_settings_for(old)).to_equal(false);
		expect(deluge::model::batch_parts_declined() - declined).to_equal(0u);
		deluge::test::make_current(before);
	});

	it("publishes a part for a song made current with no swap", _ {
		Song* const before = currentSong;
		spec::SongFixture other = spec::make_synth_song();
		deluge::test::make_current(other.song);
		expect(on_render(*other.song)->song).to_equal(static_cast<const Song*>(other.song));
		deluge::test::make_current(before);
	});
});
// clang-format on

DELUGE_SPEC(settings_publication_spec, settings_publication_spec_body)
