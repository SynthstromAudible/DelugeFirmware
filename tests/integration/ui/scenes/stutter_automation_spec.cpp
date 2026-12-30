// A quantized stutter's rate is its snapped note length moved by the stutter-rate param relative to where the param
// stood when the stutter began: so the param can be automated (its playback sets the param's absolute value) without
// the snap being counted twice, a knob turn during the stutter moves the note length by as much as it moves the param,
// and the param is back where it was when the stutter ends.

#include "effects/state.h"
#include "gui/ui/legacy_ui_modes.h"
#include "model/clip/instrument_clip.h"
#include "model/fx/song_stutter.h"
#include "model/fx/stutter_gesture.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_behaviour.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "playback/playback_handler.h"
#include "ports/view.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound_instrument.h"
#include "project/lane_write_scope.h"
#include "support/held_gestures.h"
#include "support/param_values.h"

#include "support/song_fixture.h"
#include "support/stem_export_run.h"

#include <cstdint>

#include "support/current_song.h"

#include "ui/shell/gesture.h"

#include "cppspec.hpp"

using namespace deluge::ui::scenes;
namespace params = deluge::modulation::params;

namespace {

/// The rate @p f's sound stutters at now.
int32_t stutter_rate(spec::SongFixture& f) {
	return deluge::model::stutterRate(&f.clip->paramManager, currentSong->live.stutter.lastQuantizedKnobDiff,
	                                  currentSong->getInputTickMagnitude(),
	                                  playbackHandler.getTimePerInternalTickInverse());
}

/// The rate a free stutter takes with the stutter-rate knob at @p knob_pos.
int32_t rate_at(spec::SongFixture& f, int32_t knob_pos) {
	UnpatchedParamSet* unpatched = f.clip->paramManager.getUnpatchedParamSet();
	const int32_t held = deluge::players::shownValue(*unpatched, params::UNPATCHED_STUTTER_RATE);
	setValueForTest(*unpatched, params::UNPATCHED_STUTTER_RATE,
	                deluge::modulation::params::value_for_knob(
	                    unpatched->kind, deluge::modulation::params::UNPATCHED_STUTTER_RATE, knob_pos));
	const int32_t at = deluge::model::stutterRate(&f.clip->paramManager, 0, currentSong->getInputTickMagnitude(),
	                                              playbackHandler.getTimePerInternalTickInverse());
	setValueForTest(*unpatched, params::UNPATCHED_STUTTER_RATE, held);
	return at;
}

} // namespace

// clang-format off
describe stutter_automation("a quantized stutter's rate, with the stutter-rate param automated", ${
	it("plays its snapped note length moved by the param relative to where it began", _ {
		spec::SongFixture f = spec::make_synth_song();
		Song* const saved = currentSong;
		deluge::test::make_current(f.song);
		f.song->setCurrentClip(f.clip);
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			deluge::model::changeEffects(*sound.effectsOwner(), [](deluge::effects::EffectStates& e) {
				e.stutter.use_song_stutter = false;
				e.stutter.quantized = true;
			});
		}
		UnpatchedParamSet* unpatched = f.clip->paramManager.getUnpatchedParamSet();
		const int32_t began_at = deluge::modulation::params::value_for_knob(unpatched->kind, deluge::modulation::params::UNPATCHED_STUTTER_RATE, 20); // snaps to 32nds: knob position 8
		setValueForTest(*unpatched, params::UNPATCHED_STUTTER_RATE, began_at);

		deluge::ui::scenes::spec::hold(deluge::ui::shell::Gesture::Auditioning);
		deluge::model::beginStutter(*sound.effectsOwner(), f.clip->paramManager);
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering)).to_be_true();
		expect(stutter_rate(f)).to_equal(rate_at(f, 8));

		// Automation playing back sets the param to its recorded, absolute value: unchanged, the rate stays put.
		setValueForTest(*unpatched, params::UNPATCHED_STUTTER_RATE, began_at);
		expect(stutter_rate(f)).to_equal(rate_at(f, 8));
		// A turn of four knob positions moves the note length by four.
		setValueForTest(*unpatched, params::UNPATCHED_STUTTER_RATE, deluge::modulation::params::value_for_knob(unpatched->kind, deluge::modulation::params::UNPATCHED_STUTTER_RATE, 24));
		expect(stutter_rate(f)).to_equal(rate_at(f, 12));

		deluge::model::endStutter(&f.clip->paramManager);
		deluge::ui::scenes::spec::let_go(deluge::ui::shell::Gesture::Auditioning);
		expect(deluge::players::shownValue(*unpatched, params::UNPATCHED_STUTTER_RATE)).to_equal(began_at);
		deluge::test::make_current(saved);
	});

	it("begins no stutter during a record count-in, nor while a stem export runs, as main's modes refused it", _ {
		spec::SongFixture f = spec::make_synth_song();
		Song* const saved = currentSong;
		deluge::test::make_current(f.song);
		f.song->setCurrentClip(f.clip);
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		const auto stutters = [&] {
			deluge::model::beginStutter(*sound.effectsOwner(), f.clip->paramManager);
			const bool began = deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering);
			if (began) {
				deluge::model::endStutter(&f.clip->paramManager);
			}
			return began;
		};
		const bool idle = stutters();
		playbackHandler.ticksLeftInCountIn = 96;
		const bool counting_in = stutters();
		playbackHandler.ticksLeftInCountIn = 0;
		bool exporting = false;
		{
			const deluge::ui::test::StemExportGuard guard;
			guard.start_mixdown();
			exporting = stutters();
		}
		deluge::test::make_current(saved);
		expect(idle).to_equal(true, "the control: no mode, no count-in, no export");
		expect(counting_in).to_equal(false, "a record count-in");
		expect(exporting).to_equal(false, "a stem export");
	});

	it("begins no stutter in a UI mode its list does not hold, and begins one when the mode ends", _ {
		spec::SongFixture f = spec::make_synth_song();
		Song* const saved = currentSong;
		deluge::test::make_current(f.song);
		f.song->setCurrentClip(f.clip);
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		const auto stutters = [&] {
			deluge::model::beginStutter(*sound.effectsOwner(), f.clip->paramManager);
			const bool began = deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering);
			if (began) {
				deluge::model::endStutter(&f.clip->paramManager);
			}
			return began;
		};
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::SaveHeld});
		const bool holding_save = stutters();
		deluge::ui::scenes::spec::stage({});
		const bool idle = stutters();
		deluge::test::make_current(saved);
		expect(holding_save).to_equal(false, "SAVE held");
		expect(idle).to_equal(true, "nothing held");
	});

	it("begins the next stutter as soon as the last ends, before the UI looks again", _ {
		spec::SongFixture f = spec::make_synth_song();
		Song* const saved = currentSong;
		deluge::test::make_current(f.song);
		f.song->setCurrentClip(f.clip);
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		deluge::ui::scenes::spec::stage({});
		deluge::model::beginStutter(*sound.effectsOwner(), f.clip->paramManager);
		const bool first = currentSong->live.stutter.active();
		// The UI's decisions as its tick sends them while the stutter runs.
		deluge::gui::ui::send_engine_decisions();
		// A handover: one owner's stutter ends and the next begins in the same step, as the performance view makes it.
		deluge::model::endStutter(&f.clip->paramManager);
		const bool ended = !currentSong->live.stutter.active();
		deluge::model::beginStutter(*sound.effectsOwner(), f.clip->paramManager);
		const bool handed_over = currentSong->live.stutter.active();
		deluge::model::endStutter(&f.clip->paramManager);
		deluge::test::make_current(saved);
		expect(first).to_be_true();
		expect(ended).to_be_true();
		expect(handed_over).to_be_true();
	});
});

CPPSPEC_SPEC(stutter_automation)
