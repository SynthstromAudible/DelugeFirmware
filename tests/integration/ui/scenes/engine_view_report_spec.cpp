/// @file
/// @brief The classic sound's engine view: the watch list goes down, the watched synth's newest voice comes up as one
///        record a render block, its local params as the matrix put them.

#include "definitions_cxx.hpp"
#include "extern.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "model/voice/voice_part.h" // IWYU pragma: keep — host-app: member access into incomplete type 'SoundVoice'
#include "modulation/params/param.h"
#include "plugin/types/engine_view.h"
#include "processing/engines/engine_watch.h"
#include "processing/sound/sound_instrument.h"
#include "project/param_address.h"
#include "support/song_fixture.h"

#include <array>
#include <cstddef>
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace spec = deluge::ui::scenes::spec;

namespace {

namespace params = deluge::modulation::params;
using deluge::plugin::EngineKind;
using deluge::plugin::EngineView;
using deluge::processing::WatchList;

/// The synth's owner, as the watch list names it.
deluge::project::OwnerId owner_of(const spec::SongFixture& f) {
	return deluge::project::OwnerId::instrument(f.instrument->id().value_or(0));
}

/// A synth song, current, with its clip active on its synth (the arp reads the clip's settings).
spec::SongFixture synth_song() {
	spec::SongFixture f = spec::make_synth_song();
	spec::make_current(f.song);
	alignas(ModelStack) char memory[MODEL_STACK_MAX_SIZE];
	std::ignore = f.instrument->setActiveClip(setupModelStackWithSong(memory, f.song)->addTimelineCounter(f.clip),
	                                          PgmChangeSend::NEVER);
	return f;
}

/// Starts @p note on @p f 's synth, as a pad audition does.
void note_on(spec::SongFixture& f, int32_t note) {
	auto* synth = static_cast<SoundInstrument*>(f.instrument);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* ms =
	    setupModelStackWithThreeMainThingsButNoNoteRow(memory, f.song, synth, f.clip, &f.clip->paramManager);
	synth->Sound::noteOn(ms, &synth->arpeggiator, note, zeroMPEValues);
}

/// One render block: the record opened, @p f 's synth rendered unless @p skip_synth (a song without it), the record
/// published. @return What the screen takes.
EngineView render_block(spec::SongFixture& f, bool skip_synth = false) {
	deluge::processing::begin_engine_view_block();
	if (!skip_synth) {
		auto* synth = static_cast<SoundInstrument*>(f.instrument);
		std::array<StereoSample, 64> buffer{};
		alignas(ModelStack) char memory[MODEL_STACK_MAX_SIZE];
		synth->renderOutput(setupModelStackWithSong(memory, f.song), buffer, nullptr, 0, 0, false, true);
	}
	deluge::processing::end_engine_view_block();
	return deluge::processing::engine_view_observation().latest();
}

/// The synth's newest voice's final value of @p param.
int32_t voice_value(spec::SongFixture& f, params::Local param) {
	auto* synth = static_cast<SoundInstrument*>(f.instrument);
	int32_t value = 0;
	synth->voicePool().read([&](const auto& voices) {
		if (!voices.empty()) {
			value = voices.back()->kernel.param_final_values()[param];
		}
	});
	return value;
}

} // namespace

// clang-format off
describe engine_view_report("the classic sound's engine view", $ {
	it("reports a playing subtractive sound's cutoff as the matrix put it", _ {
		spec::SongFixture f = synth_song();
		deluge::processing::watch({.sound = owner_of(f), .any = true});
		note_on(f, 60);
		render_block(f);
		const EngineView v = render_block(f);
		expect(static_cast<int>(v.kind)).to_equal(static_cast<int>(EngineKind::Subtractive));
		expect(v.sounding).to_be_true();
		expect(static_cast<int>(v.param_count)).to_equal(static_cast<int>(params::LOCAL_LAST));
		expect(v.params[params::LOCAL_LPF_FREQ]).to_equal(static_cast<float>(voice_value(f, params::LOCAL_LPF_FREQ)));
		expect(v.age_samples).to_equal(64U);
		spec::make_current(nullptr);
	});

	it("reports nothing for an unwatched sound", _ {
		spec::SongFixture f = synth_song();
		deluge::processing::watch({.sound = deluge::project::OwnerId::instrument(f.instrument->id().value_or(0) + 1),
		                           .any = true});
		note_on(f, 60);
		const EngineView v = render_block(f);
		expect(static_cast<int>(v.kind)).to_equal(static_cast<int>(EngineKind::None));
		expect(v.sounding).to_be_false();
		spec::make_current(nullptr);
	});

	it("reports kind None and not sounding once the watched sound is deleted", _ {
		spec::SongFixture f = synth_song();
		deluge::processing::watch({.sound = owner_of(f), .any = true});
		note_on(f, 60);
		expect(render_block(f).sounding).to_be_true();
		// Deleted, the sound renders no more: the watch list still names it, and finds nothing
		const EngineView v = render_block(f, /*skip_synth=*/true);
		expect(static_cast<int>(v.kind)).to_equal(static_cast<int>(EngineKind::None));
		expect(v.sounding).to_be_false();
		spec::make_current(nullptr);
	});

	it("costs one publish per block", _ {
		spec::SongFixture f = synth_song();
		deluge::processing::watch({.sound = owner_of(f), .any = true});
		const uint32_t before = deluge::processing::engine_view_observation().sequence();
		for (int b = 0; b < 5; ++b) {
			std::ignore = render_block(f);
		}
		expect(deluge::processing::engine_view_observation().sequence() - before).to_equal(5U);
		spec::make_current(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(engine_view_report_spec, engine_view_report)
