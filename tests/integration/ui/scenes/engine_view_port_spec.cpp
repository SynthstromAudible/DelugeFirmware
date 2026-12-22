/// @file
/// @brief The engine-view port on the app's host: what a watched synth draws, from its knobs when nothing plays and
///        from its newest voice while one does, and nothing once unwatched.

#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/ui/shell_host/host_ports.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "plugin/types/engine_drawing.h"
#include "processing/engines/engine_watch.h"
#include "processing/sound/sound_instrument.h"
#include "project/param_address.h"
#include "support/song_fixture.h"
#include "ui/scenes/bind/ports/engine_view.h"
#include "ui/scenes/bind/ports/ports.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace spec = deluge::ui::scenes::spec;
namespace bind = deluge::ui::scenes::bind;

namespace {

namespace params = deluge::modulation::params;
using bind::DrawingKind;
using bind::EngineDrawing;

/// A synth song, current, with its clip active on its synth.
spec::SongFixture synth_song() {
	spec::SongFixture f = spec::make_synth_song();
	spec::make_current(f.song);
	alignas(ModelStack) char memory[MODEL_STACK_MAX_SIZE];
	std::ignore = f.instrument->setActiveClip(setupModelStackWithSong(memory, f.song)->addTimelineCounter(f.clip),
	                                          PgmChangeSend::NEVER);
	return f;
}

deluge::project::OwnerId owner_of(const spec::SongFixture& f) {
	return deluge::project::OwnerId::instrument(f.instrument->id().value_or(0));
}

bind::EngineViewPort& port() {
	return *deluge::gui::shell_host::host_ports().engine_view;
}

void note_on(spec::SongFixture& f, int32_t note) {
	auto* synth = static_cast<SoundInstrument*>(f.instrument);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* ms =
	    setupModelStackWithThreeMainThingsButNoNoteRow(memory, f.song, synth, f.clip, &f.clip->paramManager);
	synth->Sound::noteOn(ms, &synth->arpeggiator, note, zeroMPEValues);
}

/// One render block of @p f 's synth, its record published.
void render_block(spec::SongFixture& f) {
	deluge::processing::begin_engine_view_block();
	auto* synth = static_cast<SoundInstrument*>(f.instrument);
	std::array<StereoSample, 64> buffer{};
	alignas(ModelStack) char memory[MODEL_STACK_MAX_SIZE];
	synth->renderOutput(setupModelStackWithSong(memory, f.song), buffer, nullptr, 0, 0, false, true);
	deluge::processing::end_engine_view_block();
}

float peak(const std::array<float, 128>& cycle) {
	float p = 0;
	for (const float v : cycle) {
		p = std::isnan(v) ? p : std::max(p, std::abs(v));
	}
	return p;
}

} // namespace

// clang-format off
describe engine_view_port("the engine-view port", $ {
	it("draws the knob values when nothing plays", _ {
		spec::SongFixture f = synth_song();
		port().watch(owner_of(f), 0);
		EngineDrawing out;
		port().draw({}, out);
		expect(static_cast<int>(out.kind)).to_equal(static_cast<int>(DrawingKind::CyclePair));
		expect(peak(out.a)).to_be_greater_than(0.5F); // the default synth's saw
		expect(port().live().sounding).to_be_false();
		port().unwatch();
		spec::make_current(nullptr);
	});

	it("draws the modulated value while playing", _ {
		spec::SongFixture f = synth_song();
		port().watch(owner_of(f), 0);
		note_on(f, 60);
		const uint32_t before = port().live().sequence;
		render_block(f);
		render_block(f);
		expect(port().live().sounding).to_be_true();
		expect(port().live().sequence - before).to_equal(2U);
		EngineDrawing out;
		port().draw({}, out);
		expect(static_cast<int>(out.kind)).to_equal(static_cast<int>(DrawingKind::CyclePair));
		expect(peak(out.a)).to_be_greater_than(0.5F);
		port().unwatch();
		spec::make_current(nullptr);
	});

	it("maps a pulse width turn to the turned cycle and a cutoff turn to nothing", _ {
		spec::SongFixture f = synth_song();
		port().watch(owner_of(f), 0);
		EngineDrawing out;
		port().draw({.turned = true, .param_id = params::LOCAL_OSC_A_PHASE_WIDTH}, out);
		expect(static_cast<int>(out.kind)).to_equal(static_cast<int>(DrawingKind::TurnedCycle));
		expect(peak(out.a)).to_be_greater_than(0.5F);
		port().draw({.turned = true, .param_id = params::LOCAL_LPF_FREQ}, out);
		expect(static_cast<int>(out.kind)).to_equal(static_cast<int>(DrawingKind::None));
		port().unwatch();
		spec::make_current(nullptr);
	});

	it("draws None after unwatch", _ {
		spec::SongFixture f = synth_song();
		port().watch(owner_of(f), 0);
		port().unwatch();
		EngineDrawing out;
		port().draw({}, out);
		expect(static_cast<int>(out.kind)).to_equal(static_cast<int>(DrawingKind::None));
		spec::make_current(nullptr);
	});

	it("draws nothing for the watched sound once another song is current", _ {
		spec::SongFixture f = synth_song();
		port().watch(owner_of(f), 0);
		spec::SongFixture g = synth_song(); // its synth may carry the same per-song serial
		expect(g.instrument->id().value_or(0)).to_equal(f.instrument->id().value_or(0));
		EngineDrawing out;
		port().draw({}, out);
		expect(static_cast<int>(out.kind)).to_equal(static_cast<int>(DrawingKind::None));
		expect(port().live().sounding).to_be_false();
		port().unwatch();
		spec::make_current(nullptr);
	});

	it("ignores a record published under the watch before", _ {
		spec::SongFixture f = synth_song();
		port().watch(owner_of(f), 0);
		note_on(f, 60);
		render_block(f); // published for this sound, not yet taken
		port().watch(deluge::project::OwnerId::instrument(f.instrument->id().value_or(0) + 1), 0);
		expect(port().live().sounding).to_be_false();
		port().unwatch();
		spec::make_current(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(engine_view_port_spec, engine_view_port)
