/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */
#include "instruments/classic/audio/voice/voice_inputs.h"
#include "modulation/params/param.h"
#include "voice_rig.h"

import deluge.instruments.classic.audio.ports;
import deluge.instruments.classic.audio.voicing;

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.instruments.classic.types;

using namespace deluge::synth;
using namespace deluge::instruments::classic::audio::voicing;
using namespace deluge::instruments::classic::audio::ports;

using namespace deluge::instruments::classic::types;
using namespace deluge::synth::test;
namespace params = deluge::modulation::params;

namespace {

/// A DX7 port that logs every call and plays a saw from the increment it is given, ending four blocks after its
/// key-up: whatever reaches it shows in its log or its sound.
class ToneDxPort final : public DxVoicePort {
public:
	std::vector<std::string> calls;

	bool note_on(void* patch, int midinote, int velocity) override {
		calls.push_back(std::format("on {} {} {}", patch != nullptr, midinote, velocity));
		live_ = true;
		blocks_since_keyup_ = -1;
		return true;
	}
	void keyup() override {
		calls.emplace_back("keyup");
		blocks_since_keyup_ = 0;
	}
	void unassign() override {
		calls.emplace_back("unassign");
		live_ = false;
	}
	std::span<const deluge::dsp::Q<24>> render(int32_t num_samples, uint32_t phase_increment, int32_t amp_mod_param,
	                                           bool patch_changed, int midinote) override {
		calls.push_back(
		    std::format("render {} {} {} {} {}", num_samples, phase_increment, amp_mod_param, patch_changed, midinote));
		if (!live_ || blocks_since_keyup_ > 4) {
			return {};
		}
		if (blocks_since_keyup_ >= 0) {
			blocks_since_keyup_++;
		}
		for (int32_t i = 0; i < num_samples; i++) {
			phase_ += phase_increment;
			// A saw in Q24: the phase's top 24 bits, centred
			buffer_[i] = deluge::dsp::Q<24>::from_raw(static_cast<int32_t>(phase_ >> 8) - (1 << 23));
		}
		return {buffer_.data(), static_cast<size_t>(num_samples)};
	}

private:
	std::array<deluge::dsp::Q<24>, kBlock * 2> buffer_{};
	uint32_t phase_{};
	bool live_{};
	int32_t blocks_since_keyup_{-1};
};

/// A rig whose every DX7 engine part plays through one logging DX7 port, declared first so it outlives the engine (its
/// destructor unassigns through it).
struct DxRig {
	ToneDxPort tone;
	std::unique_ptr<Rig> rig = std::make_unique<Rig>();
	DxRig() {
		for (int32_t u = 0; u < kMaxNumVoicesUnison; u++) {
			rig->voice.bind_dx7(u, &tone);
		}
	}
};

/// A rig whose DX7 parts each play through a port of their own, so one part's unassign silences no other; the ports
/// are declared first so they outlive the engine.
struct PartPortsRig {
	std::array<ToneDxPort, kMaxNumVoicesUnison> tones;
	std::unique_ptr<Rig> rig = std::make_unique<Rig>();
	PartPortsRig() {
		for (int32_t u = 0; u < kMaxNumVoicesUnison; u++) {
			rig->voice.bind_dx7(u, &tones[u]);
		}
	}
	/// Starts @p code at @p count unison parts and renders a block.
	void start(const NoteSetup& setup, RenderConfig& cfg, int32_t code, uint8_t count) {
		cfg.sound.voicing.unison = derive_unison(count, 20, 0);
		cfg.values.dx7_active_currently = true;
		rig->voice.randomize_osc_phases(cfg.sound, rig->noise);
		(void)rig->voice.note_on(setup, cfg.sound, note(code), rig->clock(), 1, rig->noise);
		(void)render_block(*rig, setup, cfg);
	}
	/// Whether port @p u's log ends with an unassign.
	[[nodiscard]] bool let_go(int32_t u) const {
		return !tones[u].calls.empty() && tones[u].calls.back() == "unassign";
	}
};

/// What one note left: each block's output, the port's log, and the noise stream's next word.
struct Played {
	std::vector<std::array<deluge::dsp::Q<31>, kBlock * 2>> blocks;
	std::vector<std::string> calls;
	uint32_t next_noise{};
};

int32_t dummy_patch = 0;

/// The DX7 engine's setup: the DX7's level full, its amplitude modulation and pitch adjust at their middle, as the
/// rig's oscillator A.
NoteSetup dx7_setup() {
	NoteSetup setup = note_setup(OscType::Dx7);
	setup.dx7 = {.patch = &dummy_patch, .ever_active = true};
	setup.initial_patching.preset_values[params::LOCAL_DX7_LEVEL] = deluge::dsp::Q<31>::from_raw(kMax);
	return setup;
}

/// Plays one note of @p setup in @p mode: the phase draws, the note-on, six blocks (the patch changed on the third
/// when @p patch_change; the level halved from the fourth on when @p level_change), the release, then blocks until the
/// voice ends; @p shape adjusts the config first.
Played play(SynthMode mode, const NoteSetup& setup, const std::function<void(RenderConfig&)>& shape,
            bool patch_change = false, bool level_change = false) {
	NoteSetup quieter = setup;
	quieter.initial_patching.preset_values[params::LOCAL_DX7_LEVEL] = deluge::dsp::Q<31>::from_raw(0x40000000);
	DxRig dx;
	Rig& rig = *dx.rig;
	RenderConfig cfg = config(mode, OscType::Dx7);
	shape(cfg);
	cfg.values.dx7_active_currently = cfg.values.source_active_currently[0];
	rig.voice.randomize_osc_phases(cfg.sound, rig.noise);
	(void)rig.voice.note_on(setup, cfg.sound, note(60), rig.clock(), 1, rig.noise);
	Played played;
	// A voice that ends is not rendered again (the pool frees it)
	bool alive = true;
	for (int32_t b = 0; b < 6 && alive; b++) {
		RenderConfig block_cfg = cfg;
		block_cfg.values.dx7_patch_changed = patch_change && b == 2;
		alive = render_block(rig, level_change && b >= 3 ? quieter : setup, block_cfg);
		played.blocks.push_back(rig.out);
	}
	if (alive) {
		ReleaseInfo off = release(cfg);
		off.num_unison = cfg.sound.voicing.unison.count;
		rig.voice.note_off(off, true, rig.clock());
	}
	for (int32_t b = 0; b < 64 && alive; b++) {
		alive = render_block(rig, level_change ? quieter : setup, cfg);
		played.blocks.push_back(rig.out);
	}
	played.calls = dx.tone.calls;
	played.next_noise = rig.noise.next();
	return played;
}

/// A hash of everything @p played left (FNV-1a over each block's samples, the port's log and the noise word), as hex.
std::string fingerprint(const Played& played) {
	uint64_t hash = 0xcbf29ce484222325;
	const auto mix = [&hash](uint32_t word) {
		for (int32_t i = 0; i < 4; i++) {
			hash = (hash ^ ((word >> (8 * i)) & 0xff)) * 0x100000001b3;
		}
	};
	for (const auto& block : played.blocks) {
		for (const auto sample : block) {
			mix(static_cast<uint32_t>(sample.raw()));
		}
	}
	for (const auto& call : played.calls) {
		for (const char c : call) {
			mix(static_cast<uint8_t>(c));
		}
		mix('\n');
	}
	mix(played.next_noise);
	return std::format("{:016x}", hash);
}

/// How the DX7 mode's note differs from @p pin, the answer the subtractive slot path gave before it was retired, or
/// empty when it plays the same.
std::string pinned_difference(std::string_view pin, const NoteSetup& setup,
                              const std::function<void(RenderConfig&)>& shape, bool patch_change = false,
                              bool level_change = false) {
	const Played dx7 = play(SynthMode::Dx7, setup, shape, patch_change, level_change);
	if (dx7.calls.size() <= 8) {
		return "the DX7 barely played";
	}
	if (fingerprint(dx7) != pin) {
		return std::format("plays {}, not the pinned {}", fingerprint(dx7), pin);
	}
	return {};
}

void as_is(RenderConfig& /*cfg*/) {
}

// The subtractive slot path's answers, recorded before the slot DX7 was retired (a retrigger reaches neither path's
// DX7, so the retriggered note plays as the free-running one).
constexpr std::string_view kFreeRunning = "c6f3b030c9df7c01";
constexpr std::string_view kSpreadUnison = "17ffef5b9a66d347";
constexpr std::string_view kRetriggered = "c6f3b030c9df7c01";
constexpr std::string_view kFirstBlockRamp = "e74f0772b9e50cb3";
constexpr std::string_view kPatchChange = "12d9f0478b0ad262";

/// The DX7 engine's paths, pinned as they render: name and fingerprint.
struct Pinned {
	std::string_view name;
	std::string_view fingerprint;
};
constexpr std::array kDx7Pins{
    Pinned{"not ever active", "f0f56886e8629e46"},      Pinned{"too high at its note-on", "f0f56886e8629e46"},
    Pinned{"through the filters", "8496367c2bea6f7a"},  Pinned{"in stereo, three spread parts", "835eab3b2cf23ce5"},
    Pinned{"not active currently", "b2766cffb13e4424"}, Pinned{"pitched too high to render", "144e1dd85f5a946e"},
};

/// Each pinned path's fingerprint, in kDx7Pins' order.
std::vector<std::string> dx7_fingerprints() {
	NoteSetup silent = dx7_setup();
	silent.dx7.ever_active = false;
	NoteSetup too_high = dx7_setup();
	too_high.dx7.transpose = 80;
	NoteSetup pitched = dx7_setup();
	pitched.initial_patching.preset_values[params::LOCAL_DX7_PITCH_ADJUST] = deluge::dsp::Q<31>::from_raw(kMax);
	return {
	    fingerprint(play(SynthMode::Dx7, silent, as_is)),
	    fingerprint(play(SynthMode::Dx7, too_high, as_is)),
	    fingerprint(play(SynthMode::Dx7, dx7_setup(), [](RenderConfig& cfg) { cfg.values.has_filters = true; })),
	    fingerprint(play(SynthMode::Dx7, dx7_setup(),
		                 [](RenderConfig& cfg) {
		                     cfg.sound.voicing.unison = derive_unison(3, 20, 50);
		                     cfg.sound.voicing.unison_spread = 50;
		                     cfg.stereo = true;
	                     })),
	    fingerprint(play(SynthMode::Dx7, dx7_setup(),
		                 [](RenderConfig& cfg) { cfg.values.source_active_currently = {false, false}; })),
	    fingerprint(play(SynthMode::Dx7, pitched, as_is)),
	};
}

} // namespace

// clang-format off
describe dx7_engine_spec_body("the DX7 engine", ${
	it("plays a free-running DX7 as the subtractive engine plays it on osc 1", _{
		expect(pinned_difference(kFreeRunning, dx7_setup(), as_is)).to_equal(std::string{});
	});

	it("plays three spread unison parts, each its own DX7, the same", _{
		const auto spread = [](RenderConfig& cfg) {
			cfg.sound.voicing.unison = derive_unison(3, 20, 50);
			cfg.sound.voicing.unison_spread = 50;
		};
		expect(pinned_difference(kSpreadUnison, dx7_setup(), spread)).to_equal(std::string{});
	});

	it("plays a retriggered DX7 the same", _{
		expect(pinned_difference(kRetriggered, dx7_setup(), [](RenderConfig& cfg) { cfg.sound.engine.osc_retrigger_phase[0] = 0x40000000; }))
		    .to_equal(std::string{});
	});

	it("ramps the first block's level from silence the same", _{
		NoteSetup ramped = dx7_setup();
		ramped.initial_patching.preset_values[params::LOCAL_ENV_0_ATTACK] = deluge::dsp::Q<31>::from_raw(kMax);
		expect(pinned_difference(kFirstBlockRamp, ramped, as_is)).to_equal(std::string{});
	});

	it("passes a patch change on to the DX7 the same", _{
		expect(pinned_difference(kPatchChange, dx7_setup(), as_is, /*patch_change=*/true)).to_equal(std::string{});
	});

	it("plays no noise source: a DX7 with the noise up plays as the subtractive DX7 without it", _{
		NoteSetup noisy = dx7_setup();
		noisy.initial_patching.preset_values[params::LOCAL_NOISE_VOLUME] = deluge::dsp::Q<31>::from_raw(0x20000000);
		const Played dx7 = play(SynthMode::Dx7, noisy,
		                        [](RenderConfig& cfg) { cfg.values.noise_volume_contains_something = true; });
		expect(fingerprint(dx7)).to_equal(std::string{kFreeRunning});
	});

	it("reads its pitch from its own setup, not osc 1's", _{
		NoteSetup up = dx7_setup();
		up.dx7.transpose = 7;
		const Played transposed = play(SynthMode::Dx7, up, as_is);
		const Played plain = play(SynthMode::Dx7, dx7_setup(), as_is);
		expect(transposed.calls == plain.calls).to_equal(false);
	});

	it("plays at its own level, whatever oscillator A's volume", _{
		NoteSetup osc_a_silent = dx7_setup();
		osc_a_silent.initial_patching.preset_values[params::LOCAL_OSC_A_VOLUME] = deluge::dsp::Q<31>::from_raw(kMin);
		expect(fingerprint(play(SynthMode::Dx7, osc_a_silent, as_is))).to_equal(std::string{kFreeRunning});
	});

	it("never sounds osc 2, whatever its setup", _{
		NoteSetup with_osc2 = dx7_setup();
		with_osc2.sources[1].ever_active = true;
		with_osc2.initial_patching.preset_values[params::LOCAL_OSC_B_VOLUME] = deluge::dsp::Q<31>::from_raw(0x40000000);
		const auto osc2_on = [](RenderConfig& cfg) {
			cfg.values.source_ever_active = {true, true};
			cfg.values.source_active_currently = {true, true};
		};
		const Played dx7 = play(SynthMode::Dx7, with_osc2, osc2_on);
		expect(fingerprint(dx7)).to_equal(std::string{kFreeRunning});
	});

	context("a part it stops playing", _{
		it("hands its DX7 back when a retune takes it too high", _{
			PartPortsRig dx;
			NoteSetup setup = dx7_setup();
			RenderConfig cfg = config(SynthMode::Dx7, OscType::Dx7);
			dx.start(setup, cfg, 127, 1);
			setup.dx7.transpose = 9;
			dx.rig->voice.calculate_phase_increments(setup, cfg.sound);
			expect(dx.let_go(0)).to_be_true();
		});

		it("hands back the parts above a lowered unison count, which a raised count does not play again", _{
			PartPortsRig dx;
			const NoteSetup setup = dx7_setup();
			RenderConfig cfg = config(SynthMode::Dx7, OscType::Dx7);
			dx.start(setup, cfg, 60, 4);
			RenderConfig fewer = cfg;
			fewer.sound.voicing.unison = derive_unison(2, 20, 0);
			dx.rig->voice.calculate_phase_increments(setup, fewer.sound);
			expect(std::pair{dx.let_go(2), dx.let_go(3)}).to_equal(std::pair{true, true});
			expect(std::pair{dx.let_go(0), dx.let_go(1)}).to_equal(std::pair{false, false});
			const size_t heard = dx.tones[2].calls.size();
			dx.rig->voice.calculate_phase_increments(setup, cfg.sound);
			(void)render_block(*dx.rig, setup, cfg);
			expect(dx.tones[2].calls.size()).to_equal(heard);
		});

		it("hands back the parts above the count a retriggered note plays at", _{
			PartPortsRig dx;
			const NoteSetup setup = dx7_setup();
			RenderConfig cfg = config(SynthMode::Dx7, OscType::Dx7);
			dx.start(setup, cfg, 60, 4);
			RenderConfig fewer = cfg;
			dx.start(setup, fewer, 62, 2);
			expect(std::pair{dx.let_go(2), dx.let_go(3)}).to_equal(std::pair{true, true});
		});

		it("hands its DX7 back when a note retriggered on its voice is too high for it", _{
			PartPortsRig dx;
			NoteSetup setup = dx7_setup();
			RenderConfig cfg = config(SynthMode::Dx7, OscType::Dx7);
			dx.start(setup, cfg, 127, 1);
			setup.dx7.transpose = 9;
			dx.start(setup, cfg, 127, 1);
			expect(dx.let_go(0)).to_be_true();
		});

		it("hands its DX7 back when a note retriggered on its voice has a DX7 that cannot sound", _{
			PartPortsRig dx;
			NoteSetup setup = dx7_setup();
			RenderConfig cfg = config(SynthMode::Dx7, OscType::Dx7);
			dx.start(setup, cfg, 60, 2);
			setup.dx7.ever_active = false;
			dx.start(setup, cfg, 62, 2);
			expect(std::pair{dx.let_go(0), dx.let_go(1)}).to_equal(std::pair{true, true});
		});

		it("touches no part that was not playing", _{
			PartPortsRig dx;
			const NoteSetup setup = dx7_setup();
			RenderConfig cfg = config(SynthMode::Dx7, OscType::Dx7);
			dx.start(setup, cfg, 60, 1);
			dx.rig->voice.calculate_phase_increments(setup, cfg.sound);
			expect(dx.let_go(0)).to_be_false();
			for (int32_t u = 1; u < kMaxNumVoicesUnison; u++) {
				expect(dx.tones[u].calls.empty()).to_be_true();
			}
		});
	});

	it("plays its other paths as pinned", _{
		const std::vector<std::string> prints = dx7_fingerprints();
		for (size_t i = 0; i < kDx7Pins.size(); i++) {
			expect(std::pair{kDx7Pins[i].name, prints[i]})
			    .to_equal(std::pair{kDx7Pins[i].name, std::string{kDx7Pins[i].fingerprint}});
		}
	});
});
// clang-format on

DELUGE_SPEC(dx7_engine_spec, dx7_engine_spec_body)
