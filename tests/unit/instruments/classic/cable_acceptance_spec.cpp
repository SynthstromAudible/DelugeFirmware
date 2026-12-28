#include "effects/words.h"
#include "instruments/classic/cable_acceptance.h"
#include "instruments/classic/cables.h"
#include "instruments/classic/engine_params.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/state_access.h"

#include "instruments/classic/words.h"
#include "plugin/types/param.h"
#include "plugin/types/sync.h"
#include "support/record_state.h"
#include <cstdint>
#include <string>
#include <utility>

#include <cppspec.hpp>

import deluge.instruments.classic.params;

using namespace deluge::instruments::classic;
using deluge::effects::HpfMode;
using deluge::effects::LpfMode;
using deluge::plugin::ParamId;
using deluge::plugin::SyncLevel;

namespace {

SoundState subtractive() {
	return deluge::test::with(SoundState{}, "mode", to_string(SynthMode::Subtractive));
}

bool allowed(PatchSource source, ParamId destination, const SoundState& state = subtractive(), bool is_drum = false) {
	return cable_allowed(source, destination, state, is_drum);
}

SoundState with_filters(LpfMode lpf, HpfMode hpf) {
	SoundState state = subtractive();
	sound_effects(state).filter.lpf_mode = lpf;
	sound_effects(state).filter.hpf_mode = hpf;
	return state;
}

} // namespace

// clang-format off
describe cable_acceptance("which sources a Deluge sound lets patch to which params", ${
	it("lets a drum take no note-tracking cable", _ {
		expect(allowed(PatchSource::Note, params::kPitch)).to_be_true();
		expect(allowed(PatchSource::Note, params::kPitch, subtractive(), true)).to_be_false();
	});

	it("lets no per-voice source reach a param of the whole sound", _ {
		expect(allowed(PatchSource::Envelope1, params::kLfo1Rate)).to_be_false();
		expect(allowed(PatchSource::LfoGlobal1, params::kLfo3Rate)).to_be_true();
	});

	it("keeps envelopes and the sidechain off the voice's volume", _ {
		expect(allowed(PatchSource::Envelope0, params::kVolume)).to_be_false();
		expect(allowed(PatchSource::Sidechain, params::kVolume)).to_be_false();
		expect(allowed(PatchSource::Velocity, params::kVolume)).to_be_true();
	});

	it("follows the synth mode", _ {
		const SoundState fm = deluge::test::with(subtractive(), "mode", to_string(SynthMode::Fm));
		const SoundState ringmod = deluge::test::with(subtractive(), "mode", to_string(SynthMode::Ringmod));
		expect(allowed(PatchSource::Velocity, params::kOscAPhaseWidth, fm)).to_be_false();
		expect(allowed(PatchSource::Velocity, params::kOscAPhaseWidth)).to_be_true();
		expect(allowed(PatchSource::Velocity, params::kOscBVolume, ringmod)).to_be_false();
		expect(allowed(PatchSource::Velocity, params::kCarrier1Feedback)).to_be_false();
		expect(allowed(PatchSource::Velocity, params::kCarrier1Feedback, fm)).to_be_true();
		expect(allowed(PatchSource::Velocity, params::kModulator2Volume)).to_be_false();
		expect(allowed(PatchSource::Velocity, params::kNoiseVolume, fm)).to_be_false();
	});

	it("lets no cable reach a filter that is off", _ {
		expect(allowed(PatchSource::Velocity, params::kLpfFrequency,
		               with_filters(LpfMode::Off, HpfMode::HpLadder))).to_be_false();
		expect(allowed(PatchSource::Velocity, params::kHpfMorph,
		               with_filters(LpfMode::Transistor24dB, HpfMode::Off))).to_be_false();
		expect(allowed(PatchSource::Velocity, params::kHpfMorph,
		               with_filters(LpfMode::Transistor24dB, HpfMode::HpLadder))).to_be_true();
	});

	it("lets a synced LFO's rate take no cable", _ {
		SoundState synced = deluge::test::with(subtractive(), "lfo1/syncLevel", std::to_string(std::to_underlying(SyncLevel::Quarter)));
		expect(allowed(PatchSource::LfoGlobal2, params::kLfo1Rate, synced)).to_be_false();
		expect(allowed(PatchSource::LfoGlobal2, params::kLfo3Rate, synced)).to_be_true();
		deluge::test::set(synced, "lfo3/syncLevel", std::to_string(std::to_underlying(SyncLevel::Quarter)));
		expect(allowed(PatchSource::LfoGlobal1, params::kLfo3Rate, synced)).to_be_false();
	});

	it("keeps the post-FX volume manual, the reverb send the sidechain's, and X off pitch", _ {
		expect(allowed(PatchSource::Sidechain, params::kVolumePostFX)).to_be_false();
		expect(allowed(PatchSource::LfoGlobal1, params::kVolumePostReverbSend)).to_be_false();
		expect(allowed(PatchSource::Sidechain, params::kVolumePostReverbSend)).to_be_true();
		expect(allowed(PatchSource::X, params::kPitch)).to_be_false();
		expect(allowed(PatchSource::Y, params::kPitch)).to_be_true();
	});

	it("lets no cable reach a param of an engine that is not playing", _ {
		const SoundState dx7 = deluge::test::with(subtractive(), "mode", to_string(SynthMode::Dx7));
		for (const ParamId id : kOscillatorEngineParams) {
			expect(allowed(PatchSource::LfoGlobal1, id, dx7)).to_equal(false);
		}
		expect(allowed(PatchSource::LfoGlobal1, params::kPitch, dx7)).to_equal(true);
		expect(allowed(PatchSource::LfoGlobal1, params::kLpfFrequency, dx7)).to_equal(true);
	});

	it("lets a cable reach the DX7's params only in DX7 mode", _ {
		const SoundState dx7 = deluge::test::with(subtractive(), "mode", to_string(SynthMode::Dx7));
		for (const ParamId id : {params::kDx7Level, params::kDx7AmpMod, params::kDx7Pitch}) {
			for (const SynthMode mode : {SynthMode::Subtractive, SynthMode::Fm, SynthMode::Ringmod}) {
				const SoundState other = deluge::test::with(subtractive(), "mode", to_string(mode));
				expect(allowed(PatchSource::Velocity, id, other)).to_equal(false);
				expect(allowed(PatchSource::LfoGlobal1, id, other)).to_equal(false);
			}
			expect(allowed(PatchSource::Velocity, id, dx7)).to_equal(true);
			expect(allowed(PatchSource::Envelope1, id, dx7)).to_equal(true);
			// A drum takes no note-tracking cable, onto these as onto oscillator A's
			expect(allowed(PatchSource::Note, id, dx7, true)).to_equal(false);
		}
	});

	it("gives each DX7 param, in DX7 mode, exactly the sources its oscillator A counterpart takes in subtractive", _ {
		const std::pair<ParamId, ParamId> kCounterparts[] = {{params::kDx7Level, params::kOscAVolume},
		                                                     {params::kDx7AmpMod, params::kOscAPhaseWidth},
		                                                     {params::kDx7Pitch, params::kOscAPitch}};
		const SoundState dx7 = deluge::test::with(subtractive(), "mode", to_string(SynthMode::Dx7));
		for (const auto& [id, osc] : kCounterparts) {
			for (const bool drum : {false, true}) {
				for (uint8_t s = 0; s < static_cast<uint8_t>(PatchSource::None); ++s) {
					const auto source = static_cast<PatchSource>(s);
					expect(allowed(source, id, dx7, drum)).to_equal(allowed(source, osc, subtractive(), drum));
				}
			}
		}
	});
});

CPPSPEC_SPEC(cable_acceptance)
