/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 * Licensed under the GNU General Public License v3 or later; see LICENSE.
 */

// synth::Voice played on the host, with nothing of the app: notes through the kernel's lifecycle, rendered from a
// RenderConfig, with fake ports behind its sources.

#include "instruments/classic/audio/matrix/compiler.h"
#include "instruments/classic/audio/matrix/program.h"
#include "instruments/classic/audio/modulation/patch_routing.h"
#include "modulation/params/param.h"
#include "plugin/types/voice_priority.h"

import deluge.instruments.classic.audio.voicing;
#include "instruments/classic/audio/voice/voice_inputs.h"
#include "voice_rig.h"

#include <algorithm>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.instruments.classic.types;
import deluge.instruments.classic.state;
import deluge.instruments.classic.patch;
import deluge.instruments.classic.audio.modulation;
import deluge.dsp.fixed.filter;

using namespace deluge::synth;
using namespace deluge::instruments::classic::audio::voicing;

using namespace deluge::instruments::classic::types;
using namespace deluge::instruments::classic::patch;

using namespace deluge::instruments::classic::state;
using namespace deluge::synth::test;
using deluge::instruments::classic::audio::modulation::EnvelopeStage;
using deluge::instruments::classic::audio::modulation::kSoftCullRate;

// clang-format off
describe synth_voice_spec_body("synth::Voice", ${
	it("plays a virtual-analog note and releases it to silence", _{
		auto rig = std::make_unique<Rig>();
		const NoteSetup setup = note_setup(OscType::Saw);
		const RenderConfig cfg = config(SynthMode::Subtractive, OscType::Saw);
		expect(rig->voice.note_on(setup, snapshot(SynthMode::Subtractive), note(60), rig->clock(), 1, rig->noise)).to_be_true();
		int64_t peak = 0;
		for (int32_t i = 0; i < 4; i++) {
			render_block(*rig, setup, cfg, &peak);
		}
		expect(peak).to_be_greater_than(int64_t{1} << 16);
		rig->voice.note_off(release(cfg), true, rig->clock());
		expect(blocks_until_silent(*rig, setup, cfg, 400)).to_be_less_than(400);
	});

	it("plays an FM note", _{
		auto rig = std::make_unique<Rig>();
		const NoteSetup setup = note_setup(OscType::Sine);
		const RenderConfig cfg = config(SynthMode::Fm, OscType::Sine);
		expect(rig->voice.note_on(setup, snapshot(SynthMode::Fm), note(60), rig->clock(), 1, rig->noise)).to_be_true();
		int64_t peak = 0;
		for (int32_t i = 0; i < 4; i++) {
			render_block(*rig, setup, cfg, &peak);
		}
		expect(peak).to_be_greater_than(int64_t{1} << 16);
	});

	// The FM modulator's pitch splits the note into an octave and a note within it, which indexes the frequency table
	it("plays an FM note whose modulator is transposed far below the lowest note", _{
		auto rig = std::make_unique<Rig>();
		const NoteSetup setup = note_setup(OscType::Sine);
		SoundConfig at_note_on = snapshot(SynthMode::Fm);
		at_note_on.voicing.transpose = -96;
		at_note_on.engine.modulators[0].transpose = -96;
		expect(rig->voice.note_on(setup, at_note_on, note(0), rig->clock(), 1, rig->noise)).to_be_true();
		RenderConfig cfg = config(SynthMode::Fm, OscType::Sine);
		cfg.sound.voicing.transpose = -96;
		cfg.sound.engine.modulators[0].transpose = -96;
		expect(render_block(*rig, setup, cfg)).to_be_true();
	});

	// The glide's start splits the interval into an octave and a note within it, which indexes the interval table
	it("glides from a note more than 120 semitones away", _{
		for (const int32_t last : {0, 127}) {
			auto rig = std::make_unique<Rig>();
			NoteSetup setup = note_setup(OscType::Saw);
			setup.porta = true;
			setup.last_note_code = last;
			expect(rig->voice.note_on(setup, snapshot(SynthMode::Subtractive), note(127 - last), rig->clock(), 1, rig->noise)).to_be_true();
			expect(render_block(*rig, setup, config(SynthMode::Subtractive, OscType::Saw))).to_be_true();
		}
	});

	it("plays a sample through its port and releases a play-once sample before its end", _{
		auto rig = std::make_unique<Rig>();
		rig->samples[0][0] = FakeSamplePort{4000};
		const NoteSetup setup = note_setup(OscType::Sample);
		const RenderConfig cfg = config(SynthMode::Subtractive, OscType::Sample);
		expect(rig->voice.note_on(setup, snapshot(SynthMode::Subtractive), note(60), rig->clock(), 1, rig->noise)).to_be_true();
		int64_t peak = 0;
		int64_t loudest = 0;
		bool released_before_end = false;
		for (int32_t i = 0; i < 64 && rig->samples[0][0].bytes_left_to_end() > 0; i++) {
			if (!render_block(*rig, setup, cfg, &peak, true)) {
				break;
			}
			loudest = std::max(loudest, peak);
			released_before_end = released_before_end
			    || (rig->voice.envelope(0).stage() >= EnvelopeStage::Release
			        && rig->samples[0][0].bytes_left_to_end() > 0);
		}
		expect(loudest).to_be_greater_than(int64_t{1} << 16);
		expect(released_before_end).to_be_true();
	});

	it("does not auto-release a sample whose loop end it still obeys", _{
		auto rig = std::make_unique<Rig>();
		rig->samples[0][0] = FakeSamplePort{4000};
		const NoteSetup setup = note_setup(OscType::Sample);
		const RenderConfig cfg = config(SynthMode::Subtractive, OscType::Sample);
		expect(rig->voice.note_on(setup, snapshot(SynthMode::Subtractive), note(60), rig->clock(), 1, rig->noise)).to_be_true();
		for (int32_t i = 0; i < 20; i++) {
			render_block(*rig, setup, cfg, nullptr, false);
		}
		expect(rig->voice.envelope(0).stage()).to_be_less_than(EnvelopeStage::Release);
	});

	it("fast-releases to silence", _{
		auto rig = std::make_unique<Rig>();
		const NoteSetup setup = note_setup(OscType::Saw);
		const RenderConfig cfg = config(SynthMode::Subtractive, OscType::Saw);
		expect(rig->voice.note_on(setup, snapshot(SynthMode::Subtractive), note(60), rig->clock(), 1, rig->noise)).to_be_true();
		render_block(*rig, setup, cfg);
		render_block(*rig, setup, cfg);
		expect(rig->voice.do_fast_release(kSoftCullRate.raw(), rig->clock())).to_be_true();
		expect(blocks_until_silent(*rig, setup, cfg, 64)).to_be_less_than(64);
	});

	it("fails a ring-mod note whose second source cannot play", _{
		auto rig = std::make_unique<Rig>();
		NoteSetup setup = note_setup(OscType::Saw);
		setup.sources[1] = {.osc_type = OscType::Wavetable, .ever_active = true, .playable = false};
		expect(rig->voice.note_on(setup, snapshot(SynthMode::Ringmod), note(60), rig->clock(), 1, rig->noise)).to_be_false();
	});

	// The voice patches its params at note-on before its envelopes give their note-on levels, so its first render must
	// patch from them, even where an envelope's level does not move in that render (an instant attack held at full)
	it("patches from the envelopes' note-on levels on its first render, though they do not move", _{
		auto rig = std::make_unique<Rig>();
		NoteSetup setup = note_setup(OscType::Saw);
		const std::array records{CableRecord{.source = PatchSource::Envelope1,
		                                     .target = CableTarget::param(params::LOCAL_OSC_A_PITCH_ADJUST),
		                                     .polarity = CablePolarity::Bipolar}};
		RoutingBuild build;
		compile_routing(records, std::bitset<kMaxCables>{1}, build);
		std::vector<std::byte> storage(matrix::program_size(build) + alignof(matrix::MatrixProgram));
		std::byte* at = storage.data();
		while (reinterpret_cast<std::uintptr_t>(at) % alignof(matrix::MatrixProgram) != 0) {
			++at;
		}
		setup.initial_patching.program = matrix::compile_program(build, {at, matrix::program_size(build)});
		setup.initial_patching.depths[0] = deluge::dsp::Q<30>::from_raw(-(1 << 28));
		setup.initial_patching.preset_values[params::LOCAL_ENV_1_ATTACK] = deluge::dsp::Q<31>::from_raw(kMin);
		setup.initial_patching.preset_values[params::LOCAL_ENV_1_SUSTAIN] = deluge::dsp::Q<31>::from_raw(kMax);
		RenderConfig cfg = config(SynthMode::Subtractive, OscType::Saw);
		cfg.values.local_sources_patched_to_anything = 1U << std::to_underlying(PatchSource::Envelope1);
		expect(rig->voice.note_on(setup, snapshot(SynthMode::Subtractive), note(60), rig->clock(), 1, rig->noise)).to_be_true();
		const int32_t at_note_on = rig->voice.param_final_values()[params::LOCAL_OSC_A_PITCH_ADJUST];
		render_block(*rig, setup, cfg);
		expect(rig->voice.param_final_values()[params::LOCAL_OSC_A_PITCH_ADJUST]).to_be_less_than(at_note_on);
	});

	// A sound of AHD allows no note tails, so the note-off never reaches the envelope
	it("ends a held note whose envelope turns AHD, though the sound then ignores its note-off", _{
		for (const EnvelopeMode from : {EnvelopeMode::Adsr, EnvelopeMode::Ar, EnvelopeMode::Mpe}) {
			auto rig = std::make_unique<Rig>();
			const NoteSetup setup = note_setup(OscType::Saw);
			RenderConfig cfg = config(SynthMode::Subtractive, OscType::Saw);
			cfg.sound.envelopes[0].mode = from;
			SoundConfig at_note_on = snapshot(SynthMode::Subtractive);
			at_note_on.envelopes[0].mode = from;
			expect(rig->voice.note_on(setup, at_note_on, note(60), rig->clock(), 1, rig->noise)).to_be_true();
			for (int32_t i = 0; i < 8; i++) {
				render_block(*rig, setup, cfg);
			}
			cfg.sound.envelopes[0].mode = EnvelopeMode::Ahd;
			cfg.values.note_tails_allowed = false;
			ReleaseInfo off = release(cfg);
			off.note_tails_allowed = false;
			off.envelope_has_sustain = {};
			rig->voice.note_off(off, true, rig->clock());
			expect(blocks_until_silent(*rig, setup, cfg, 400)).to_be_less_than(400);
		}
	});

	// Its parts ending fast-releases a filtered voice inside the render, after the render's stamp; a mono retrigger
	// before the next render stamps the stage it enters at the retrigger's own clock
	it("stamps a retrigger after its parts ended the note at the retrigger's clock", _{
		auto rig = std::make_unique<Rig>();
		rig->samples[0][0] = FakeSamplePort{200};
		const NoteSetup setup = note_setup(OscType::Sample);
		RenderConfig cfg = config(SynthMode::Subtractive, OscType::Sample);
		cfg.values.low_pass = {.kind = deluge::dsp::fixed::LowPassSlot::Kind::LADDER};
		expect(rig->voice.note_on(setup, snapshot(SynthMode::Subtractive), note(60), rig->clock(), 1, rig->noise)).to_be_true();
		for (int32_t i = 0; i < 8 && !rig->voice.fast_releasing(); i++) {
			expect(render_block(*rig, setup, cfg)).to_be_true();
		}
		expect(rig->voice.fast_releasing()).to_be_true();
		const uint32_t retrigger_tick = rig->clock_next;
		expect(rig->voice.note_on(setup, snapshot(SynthMode::Subtractive), note(62), rig->clock(), 1, rig->noise)).to_be_true();
		expect(rig->voice.releasing()).to_be_false();
		constexpr uint32_t kTimeBits = 0x00FF'FFFF;
		expect(rig->voice.priority_rating(deluge::plugin::VoicePriority::Medium, 1) & kTimeBits)
		    .to_equal((0U - retrigger_tick) & kTimeBits);
	});

	it("ranks a voice of a sound with more voices sooner in the cull order", _{
		auto rig = std::make_unique<Rig>();
		const NoteSetup setup = note_setup(OscType::Saw);
		expect(rig->voice.note_on(setup, snapshot(SynthMode::Subtractive), note(60), rig->clock(), 1, rig->noise)).to_be_true();
		expect(rig->voice.priority_rating(deluge::plugin::VoicePriority::Medium, 3))
		    .to_be_greater_than(rig->voice.priority_rating(deluge::plugin::VoicePriority::Medium, 1));
		expect(rig->voice.priority_rating(deluge::plugin::VoicePriority::Low, 1))
		    .to_be_greater_than(rig->voice.priority_rating(deluge::plugin::VoicePriority::High, 7));
	});
});
// clang-format on

DELUGE_SPEC(synth_voice_spec, synth_voice_spec_body)
