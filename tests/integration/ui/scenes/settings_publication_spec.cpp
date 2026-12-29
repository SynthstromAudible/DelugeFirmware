/// @file
/// @brief The song's settings reach the render as a part of the pass's batch, taken whole at the top of a block; a
/// swap's incoming part is promoted at the swap.

#include "definitions_cxx.hpp"
#include "effects/reverb.h"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/note/row_publication.h"
#include "model/project_bridge/lane_target.h"
#include "model/song/settings_publication.h"
#include "model/song/song.h"
#include "model/topology/topology_publication.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_instrument.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/song_settings.h"
#include "util/render_model_writes.h"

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

	it("plays a reverb pan written in a pass only from the block that takes it", _ {
		Song& song = *fresh().song;
		pass(song);
		take(song);
		const int32_t old = AudioEngine::played_reverb_pan();
		const int32_t pan = old == 9 ? 10 : 9;
		write(song, [pan](deluge::project::SongSettings& s) { s.reverb.pan = pan; });
		pass(song);
		expect(AudioEngine::played_reverb_pan()).to_equal(old);
		take(song);
		expect(AudioEngine::played_reverb_pan()).to_equal(pan);
	});

	it("holds a knob change taken while the reverb's model changes until the change commits", _ {
		Song& song = *fresh().song;
		pass(song);
		take(song);
		const float old = AudioEngine::reverb.settings().room_size;
		const float room = old == 0.25f ? 0.5f : 0.25f;
		{
			const AudioExcludedSection section;
			AudioEngine::reverb.begin_change();
		}
		write(song, [room](deluge::project::SongSettings& s) { s.reverb.room_size = room; });
		pass(song);
		take(song);
		expect(AudioEngine::reverb.settings().room_size).to_equal(old);
		AudioEngine::reverb.prepare(AudioEngine::reverb.model());
		{
			const AudioExcludedSection section;
			AudioEngine::reverb.commit();
		}
		{
			const deluge::memory::RenderBlock block;
			AudioEngine::playPendingReverbKnobs();
		}
		expect(AudioEngine::reverb.settings().room_size).to_equal(room);
	});

	it("keeps the auto sidechain's rates when a part arrives", _ {
		spec::SongFixture& f = fresh();
		Song& song = *f.song;
		// The synth sends the most reverb, so on auto the sidechain takes its rates
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* clip_stack = setupModelStackWithTimelineCounter(memory, &song, f.clip);
		static_cast<void>(f.instrument->setActiveClip(clip_stack, PgmChangeSend::NEVER));
		ModelStackWithAutoParam* reverb_send =
		    setupModelStackWithThreeMainThingsButNoNoteRow(memory, &song, deluge::model::owner_of(*f.instrument), f.clip,
		                                                   &f.clip->paramManager)
		        ->getPatchedAutoParamFromId(deluge::modulation::params::GLOBAL_REVERB_AMOUNT);
		deluge::automation::set_current_value_no_reversion(deluge::bridge::target_of(*reverb_send, std::nullopt),
		                                                   std::numeric_limits<int32_t>::max());
		deluge::modulation::publishDirtyLanes(true);
		const int32_t sound_attack = static_cast<SoundInstrument*>(f.instrument)->renderEffects().sidechain.attack;
		write(song, [sound_attack](deluge::project::SongSettings& s) {
			s.reverb.sidechain_volume = 0;
			s.reverb.sidechain_attack = sound_attack + 2000;
		});
		pass(song);
		take(song);
		write(song, [](deluge::project::SongSettings& s) { s.reverb.sidechain_volume = -1; });
		pass(song);
		take(song);
		deluge::memory::noteRenderBlock(true);
		AudioEngine::updateReverbParams();
		deluge::memory::noteRenderBlock(false);
		const int32_t candidate_attack = AudioEngine::played_reverb_sidechain().attack;
		expect(candidate_attack).to_equal(sound_attack);
		write(song, [candidate_attack](deluge::project::SongSettings& s) { s.reverb.sidechain_attack = candidate_attack + 1000; });
		pass(song);
		take(song);
		expect(AudioEngine::played_reverb_sidechain().attack).to_equal(candidate_attack);
		write(song, [](deluge::project::SongSettings& s) { s.reverb.sidechain_volume = 0; });
		pass(song);
		take(song);
	});

	it("follows the sync clip's new length at the next take", _ {
		spec::SongFixture& f = fresh();
		sync_to(*f.song, *f.clip, 192);
		pass(*f.song);
		take(*f.song);
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			f.song->setClipLength(f.clip, 320, false);
		}
		deluge::memory::noteRenderBlock(true);
		const uint32_t before_take = f.song->getInputTickScale();
		deluge::memory::noteRenderBlock(false);
		expect(before_take).to_equal(3u);
		pass(*f.song);
		take(*f.song);
		deluge::memory::noteRenderBlock(true);
		const uint32_t after_take = f.song->getInputTickScale();
		deluge::memory::noteRenderBlock(false);
		expect(after_take).to_equal(5u);
		const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
		f.song->setInputTickScaleClip(nullptr);
	});

	it("counts a render read of the song's settings, and reads the published part there", _ {
		Song& song = *fresh().song;
		pass(song);
		take(song);
		const int32_t played = on_render(song)->settings->reverb.pan;
		write(song, [played](deluge::project::SongSettings& s) { s.reverb.pan = played + 1; });
		const uint32_t faults = deluge::render_settings_read_faults();
		const uint32_t reads = deluge::render_settings_reads();
		deluge::memory::noteRenderBlock(true);
		int32_t model = 0;
		int32_t published = 0;
		{
			const deluge::RenderReadProbe probe;
			model = song.settings().reverb.pan;
		}
		{
			const deluge::RenderReadProbe probe{deluge::RenderReadProbe::Reads::Published};
			published = song.settings().reverb.pan;
		}
		deluge::memory::noteRenderBlock(false);
		expect(std::tuple{model, published, deluge::render_settings_reads() - reads, deluge::render_settings_read_faults() - faults})
		    .to_equal(std::tuple{played + 1, played, 2u, 0u});
		pass(song);
		take(song);
	});

	it("writes the song's settings without holding the render", _ {
		Song& song = *fresh().song;
		const uint32_t held = deluge_model_edits_held();
		write(song, [](deluge::project::SongSettings& s) { s.samples_per_timer_tick_big += 1024; });
		expect(deluge_model_edits_held()).to_equal(held);
		write(song, [](deluge::project::SongSettings& s) { s.samples_per_timer_tick_big -= 1024; });
		pass(song);
		take(song);
	});
});
// clang-format on

DELUGE_SPEC(settings_publication_spec, settings_publication_spec_body)
