/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 * Licensed under the GNU General Public License v3 or later; see LICENSE.
 */

// The L1 engines on the host: each engine family through a voice, a source and an engine written against the
// contracts alone, and a voice whose sound changes mode while it sounds.

import deluge.instruments.classic.audio.backend;
#include "instruments/classic/audio/voice/voice_inputs.h"
#include "modulation/params/param.h"
#include "voice_rig.h"

import deluge.instruments.classic.audio.engines;
import deluge.instruments.classic.audio.sources;

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <span>
#include <string_view>
#include <utility>

#include "support/printers/fixed_point_printer.h"

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.synth.engine;
import deluge.synth.source;
import deluge.instruments.classic.types;

using namespace deluge::synth;
using namespace deluge::instruments::classic::audio::voicing;
using namespace deluge::instruments::classic::audio::backend;
using namespace deluge::instruments::classic::audio::sources;

using namespace deluge::instruments::classic::types;
using namespace deluge::synth::test;
namespace params = deluge::modulation::params;
using deluge::instruments::classic::audio::engines::mark_active;
using deluge::instruments::classic::audio::engines::retire_slot_parts;
using deluge::instruments::classic::audio::engines::Silence;
using deluge::instruments::classic::audio::engines::SlotEngine;

namespace {

/// A source no voice knows: it adds a constant level.
class DroneSource final : public Source {
public:
	explicit DroneSource(int32_t level) : level_{deluge::dsp::Q<31>::from_raw(level)} {}
	SourceRenderResult render(const SourceBlock& block) override {
		for (int32_t i = 0; i < block.num_samples; i++) {
			block.osc_buffer[i] = add_wrap(block.osc_buffer[i], level_);
		}
		renders++;
		return SourceRenderResult::Active;
	}
	int32_t renders = 0;

private:
	deluge::dsp::Q<31> level_;
};

/// An engine no voice knows, over the voice's slots: each active slot of each part plays its drone.
class DroneEngine final : public SlotEngine {
public:
	EngineRenderResult render(const EngineBlock& block) override {
		for (int32_t u = 0; u < block.config->voicing.unison.count; u++) {
			for (int32_t s = 0; s < kNumSources; s++) {
				if (block.parts[u].slots[s].active) {
					drones[s].render({.osc_buffer = block.osc_buffer, .num_samples = block.num_samples});
				}
			}
		}
		return {};
	}
	std::array<DroneSource, kNumSources> drones{DroneSource{1000}, DroneSource{20}};
};

/// An oscillator whose block is a constant: what it renders, and where, is plain to see.
class ConstantOscillator final : public OscillatorSource {
protected:
	void render_osc_block(const BlockControls& /*controls*/, const SourceBlock& /*block*/,
	                      std::span<deluge::dsp::Q<31>> out) override {
		for (deluge::dsp::Q<31>& sample : out) {
			sample = add_wrap(sample, deluge::dsp::Q<31>::from_raw(7));
		}
	}
};

/// The noise volume and osc 2's level for a two-source sound with noise.
NoteSetup two_sources_and_noise() {
	NoteSetup setup = note_setup(OscType::Saw);
	setup.sources[1] = {.osc_type = OscType::Square, .ever_active = true};
	setup.initial_patching.preset_values[params::LOCAL_OSC_B_VOLUME] = deluge::dsp::Q<31>::from_raw(0x40000000);
	setup.initial_patching.preset_values[params::LOCAL_NOISE_VOLUME] = deluge::dsp::Q<31>::from_raw(0x20000000);
	return setup;
}

RenderConfig two_source_config(SynthMode mode) {
	RenderConfig cfg = config(mode, OscType::Saw);
	cfg.sound.sources[0].osc_type = OscType::Saw;
	cfg.sound.sources[1].osc_type = OscType::Square;
	cfg.values.source_ever_active = {true, true};
	cfg.values.source_active_currently = {true, true};
	cfg.values.noise_volume_contains_something = true;
	return cfg;
}

/// Plays @p blocks blocks of a two-source note; @return the last block.
std::array<deluge::dsp::Q<31>, kBlock * 2> play(SynthMode mode, bool osc_sync, int32_t blocks) {
	auto rig = std::make_unique<Rig>();
	const NoteSetup setup = two_sources_and_noise();
	RenderConfig cfg = two_source_config(mode);
	cfg.values.doing_osc_sync = osc_sync;
	rig->voice.note_on(setup, snapshot(mode), note(60), rig->clock(), 1, rig->noise);
	for (int32_t i = 0; i < blocks; i++) {
		render_block(*rig, setup, cfg);
	}
	return rig->out;
}

bool any_sound(const std::array<deluge::dsp::Q<31>, kBlock * 2>& out) {
	for (int32_t i = 0; i < kBlock; i++) {
		if (out[i] != deluge::dsp::Q<31>{}) {
			return true;
		}
	}
	return false;
}

/// FNV-1a over every part's slots: each one's stored increment and whether it is active, all eight parts (so parts at
/// or above the count are pinned as left alone too).
uint64_t parts_digest(std::span<const UnisonPart> parts) {
	uint64_t hash = 0xcbf29ce484222325;
	const auto mix = [&hash](uint32_t word) {
		for (int32_t i = 0; i < 4; i++) {
			hash = (hash ^ ((word >> (8 * i)) & 0xff)) * 0x100000001b3;
		}
	};
	for (const UnisonPart& part : parts) {
		for (const SourceSlot& slot : part.slots) {
			mix(slot.phase_increment_stored_value.raw());
			mix(slot.active ? 1 : 0);
		}
	}
	return hash;
}

/// A note-on of @p setup at @p code through a slot engine, and the parts it left; then, given @p retune, the parts a
/// recalculation after it left.
uint64_t slot_note(const NoteSetup& setup, const SoundConfig& snap, int32_t code,
                   const std::function<void(NoteSetup&, SoundConfig&)>& retune = {}) {
	auto rig = std::make_unique<Rig>();
	DroneEngine engine;
	const EngineNote on{.parts = rig->voice.unison_parts,
	                    .setup = &setup,
	                    .config = &snap,
	                    .note_code = code,
	                    .velocity = 100,
	                    .reset = true,
	                    .noise = &rig->noise};
	(void)engine.note_on(on);
	if (!retune) {
		return parts_digest(rig->voice.unison_parts);
	}
	NoteSetup changed_setup = setup;
	SoundConfig changed = snap;
	retune(changed_setup, changed);
	engine.calculate_phase_increments({.parts = rig->voice.unison_parts,
	                                   .setup = &changed_setup,
	                                   .config = &changed,
	                                   .note_code = code,
	                                   .noise = &rig->noise});
	return parts_digest(rig->voice.unison_parts);
}

/// A source 0 that plays at its own rate: a sample at its root's increment (2^24), transposed by @p transpose.
NoteSetup own_rate(int32_t transpose, OscType type = OscType::Sample) {
	NoteSetup setup = note_setup(type);
	setup.sources[0].transpose = transpose;
	setup.sources[0].neutral_phase_increment = 1 << 24;
	return setup;
}

/// Part 0's stored increment after a slot engine's note-on of a sample (its root at 2^24) at transposed code @p code;
/// 0 when the slot went inactive.
uint32_t own_rate_word(int32_t code) {
	auto rig = std::make_unique<Rig>();
	DroneEngine engine;
	const NoteSetup setup = own_rate(code - 60);
	const SoundConfig snap = snapshot(SynthMode::Subtractive);
	(void)engine.note_on({.parts = rig->voice.unison_parts,
	                      .setup = &setup,
	                      .config = &snap,
	                      .note_code = 60,
	                      .velocity = 100,
	                      .reset = true,
	                      .noise = &rig->noise});
	const SourceSlot& slot = rig->voice.unison_parts[0].slots[0];
	return slot.active ? slot.phase_increment_stored_value.raw() : 0;
}

/// The slot engine's paths, pinned as they render: name and digest.
struct Pinned {
	std::string_view name;
	uint64_t digest;
};
constexpr std::array kSlotPins{
    Pinned{"own rate, shifted right (code 30)", 0x10e8c2e946213d7a},
    Pinned{"own rate, shifted left (code 60)", 0xabb3fd75e2064193},
    Pinned{"own rate, above the top semitone's limit (code 150)", 0x8421ae126c7ced25},
    Pinned{"live input at its own rate (code 50)", 0x0d54292d1917f173},
    Pinned{"a sample that cannot play (not playable)", 0x721e718444cd5b22},
    Pinned{"three detuned unison parts", 0x18bc25020674b384},
    Pinned{"recalculated after a transpose on a held note", 0x607b7f41b9b11702},
    Pinned{"recalculated at a lower unison count", 0x9c52be08d0d89032},
    Pinned{"a wave too high to render", 0x8421ae126c7ced25},
};

/// The digest of each pinned slot path, in kSlotPins' order.
std::array<uint64_t, kSlotPins.size()> slot_digests() {
	SoundConfig unison = snapshot(SynthMode::Subtractive);
	unison.voicing.unison = derive_unison(3, 30, 0);
	NoteSetup not_playable = own_rate(0);
	not_playable.sources[0].playable = false;
	NoteSetup too_high = note_setup(OscType::Saw);
	too_high.sources[0].transpose = 60;
	return {
	    slot_note(own_rate(-30), snapshot(SynthMode::Subtractive), 60),
	    slot_note(own_rate(0), snapshot(SynthMode::Subtractive), 60),
	    slot_note(own_rate(90), snapshot(SynthMode::Subtractive), 60),
	    slot_note(own_rate(-10, OscType::InputL), snapshot(SynthMode::Subtractive), 60),
	    slot_note(not_playable, snapshot(SynthMode::Subtractive), 60),
	    slot_note(note_setup(OscType::Saw), unison, 60),
	    slot_note(note_setup(OscType::Saw), unison, 60, [](NoteSetup& s, SoundConfig&) { s.sources[0].transpose = 7; }),
	    slot_note(note_setup(OscType::Saw), unison, 60,
		          [](NoteSetup&, SoundConfig& c) { c.voicing.unison = derive_unison(2, 30, 0); }),
	    slot_note(too_high, snapshot(SynthMode::Subtractive), 127),
	};
}

} // namespace

// clang-format off
describe synth_engine_spec_body("synth engines", ${
	context("the contracts", _{
		it("start the voice's slots for an engine and a source the voice does not know, and render them", _{
			auto rig = std::make_unique<Rig>();
			DroneEngine engine;
			const NoteSetup setup = note_setup(OscType::Saw);
			const SoundConfig snap = snapshot(SynthMode::Subtractive);
			const RenderConfig cfg = config(SynthMode::Subtractive, OscType::Saw);
			expect(engine.note_on({.parts = rig->voice.unison_parts, .setup = &setup, .config = &snap,
			                       .note_code = 60, .velocity = 100, .reset = true, .noise = &rig->noise}))
			    .to_be_true();
			expect(rig->voice.unison_parts[0].slots[0].active).to_be_true();
			expect(rig->voice.unison_parts[0].slots[1].active).to_be_false();

			std::array<deluge::dsp::Q<31>, kBlock> out{};
			engine.render({.osc_buffer = out.data(), .num_samples = kBlock, .parts = rig->voice.unison_parts, .config = &cfg.sound, .values = &cfg.values});
			expect(engine.drones[0].renders).to_equal(1);
			expect(engine.drones[1].renders).to_equal(0);
			expect(out[0].raw()).to_equal(1000);
		});

		it("render a stereo oscillator through the scratch it is given, a block's worth", _{
			constexpr int32_t kFrames = 64;
			const deluge::dsp::Q<31> sentinel = deluge::dsp::Q<31>::from_raw(0x5A5A5A5A);
			std::array<deluge::dsp::Q<31>, kBlock * 2> scratch{};
			scratch.fill(sentinel);
			std::array<deluge::dsp::Q<31>, kBlock * 2> out{};
			ConstantOscillator source;
			source.render({.osc_buffer = out.data(), .num_samples = kFrames, .stereo_buffer = true,
			               .stereo_scratch = scratch});

			std::array<deluge::dsp::Q<31>, kBlock * 2> expected{};
			expected.fill(sentinel);
			std::fill_n(expected.begin(), kFrames, deluge::dsp::Q<31>::from_raw(7));
			expect(scratch).to_equal(expected);
		});

		it("declare the hooks later engines need, and no engine here uses them", _{
			DroneEngine engine;
			DroneSource source{0};
			expect(engine.owns_envelope()).to_be_false();
			expect(engine.sound_stage()).to_be_null();
			expect(source.takes_input()).to_be_false();
		});
	});

	context("the slot events", _{
		it("mark each source that can sound active, and refuse a note when asked, the sources before marked", _{
			auto rig = std::make_unique<Rig>();
			NoteSetup setup = note_setup(OscType::Saw);
			setup.sources[1] = {.osc_type = OscType::Square, .ever_active = true, .playable = false};
			SoundConfig snap = snapshot(SynthMode::Subtractive);
			snap.voicing.unison = derive_unison(2, 20, 0);
			const EngineNote on{.parts = rig->voice.unison_parts, .setup = &setup, .config = &snap, .note_code = 60,
			                    .velocity = 100, .reset = true, .noise = &rig->noise};
			rig->voice.unison_parts[0].slots[1].active = true;
			expect(mark_active(on, Silence::Refused)).to_be_false();
			expect(std::pair{rig->voice.unison_parts[0].slots[0].active, rig->voice.unison_parts[1].slots[0].active})
			    .to_equal(std::pair{true, true});
			expect(rig->voice.unison_parts[0].slots[1].active).to_be_true();
			expect(mark_active(on, Silence::Allowed)).to_be_true();
			expect(rig->voice.unison_parts[0].slots[1].active).to_be_false();
		});

		it("retire every slot of the parts from a count up, and no other", _{
			auto rig = std::make_unique<Rig>();
			for (UnisonPart& part : rig->voice.unison_parts) {
				for (SourceSlot& slot : part.slots) {
					slot.active = true;
				}
			}
			SlotEngine::retire_parts(rig->voice.unison_parts, 2);
			for (int32_t u = 0; u < kMaxNumVoicesUnison; u++) {
				for (const SourceSlot& slot : rig->voice.unison_parts[u].slots) {
					expect(std::pair{u, slot.active}).to_equal(std::pair{u, u < 2});
				}
			}
			retire_slot_parts(rig->voice.unison_parts, 0, /*deleting_song=*/true);
			expect(rig->voice.unison_parts[0].slots[0].active).to_be_false();
		});
	});

	context("a source at its own rate", _{
		it("plays an octave down at half the increment, however far below its root", _{
			// Within 2: a fine tune keeps its product's word to a multiple of 4, before or after the halving
			for (int32_t code = -170; code <= 100; code++) {
				expect(int64_t{own_rate_word(code - 12)})
				    .to_be_within(int64_t{2}, std::format("at code {}", code))
				    .of(int64_t{own_rate_word(code) >> 1});
			}
		});

		it("plays up to the top semitone's limit, code 142 at its neutral rate, and refuses the semitone above it", _{
			expect(std::pair{own_rate_word(142) != 0, own_rate_word(143) != 0}).to_equal(std::pair{true, false});
		});
	});

	context("the slot engine's paths, as pinned", _{
		it("leave each part's increments and activity as they did", _{
			const auto digests = slot_digests();
			for (size_t i = 0; i < kSlotPins.size(); i++) {
				expect(std::pair{kSlotPins[i].name, digests[i]}).to_equal(std::pair{kSlotPins[i].name, kSlotPins[i].digest});
			}
		});
	});

	context("subtractive", _{
		it("mixes both sources and noise, the same each time", _{
			const auto first = play(SynthMode::Subtractive, false, 4);
			const auto second = play(SynthMode::Subtractive, false, 4);
			expect(any_sound(first)).to_be_true();
			expect(first).to_equal(second);
		});

		it("hard-syncs osc 2 to osc 1", _{
			expect(play(SynthMode::Subtractive, true, 4)).not_().to_equal(play(SynthMode::Subtractive, false, 4));
		});
	});

	context("ring-mod", _{
		it("multiplies the sources rather than mixing them", _{
			const auto ring_mod = play(SynthMode::Ringmod, false, 4);
			expect(any_sound(ring_mod)).to_be_true();
			expect(ring_mod).not_().to_equal(play(SynthMode::Subtractive, false, 4));
		});
	});

	context("FM", _{
		it("modulates its carriers with an audible modulator", _{
			auto modulated = std::make_unique<Rig>();
			auto plain = std::make_unique<Rig>();
			const NoteSetup with_modulator = note_setup(OscType::Sine);
			NoteSetup without = note_setup(OscType::Sine);
			without.initial_patching.preset_values[params::LOCAL_MODULATOR_0_VOLUME] = deluge::dsp::Q<31>::from_raw(kMin);
			without.modulator_audible = {false, false};
			const RenderConfig cfg = config(SynthMode::Fm, OscType::Sine);
			modulated->voice.note_on(with_modulator, snapshot(SynthMode::Fm), note(60), modulated->clock(), 1, modulated->noise);
			plain->voice.note_on(without, snapshot(SynthMode::Fm), note(60), plain->clock(), 1, plain->noise);
			for (int32_t i = 0; i < 4; i++) {
				render_block(*modulated, with_modulator, cfg);
				render_block(*plain, without, cfg);
			}
			expect(any_sound(plain->out)).to_be_true();
			expect(modulated->out).not_().to_equal(plain->out);
		});
	});

	context("a voice whose sound changes mode while it sounds", _{
		it("keeps sounding from subtractive to FM and back", _{
			auto rig = std::make_unique<Rig>();
			const NoteSetup setup = note_setup(OscType::Sine);
			rig->voice.note_on(setup, snapshot(SynthMode::Subtractive), note(60), rig->clock(), 1, rig->noise);
			int64_t peak = 0;
			render_block(*rig, setup, config(SynthMode::Subtractive, OscType::Sine));
			render_block(*rig, setup, config(SynthMode::Fm, OscType::Sine), &peak);
			expect(peak).to_be_greater_than(int64_t{0});
			render_block(*rig, setup, config(SynthMode::Subtractive, OscType::Sine), &peak);
			expect(peak).to_be_greater_than(int64_t{1} << 16);
		});

		it("renders a held FM voice turned subtractive without an oscillator, as silence", _{
			auto rig = std::make_unique<Rig>();
			const NoteSetup setup = note_setup(OscType::Saw);
			rig->voice.note_on(setup, snapshot(SynthMode::Fm), note(60), rig->clock(), 1, rig->noise);
			render_block(*rig, setup, config(SynthMode::Fm, OscType::Saw));
			int64_t peak = -1;
			expect(render_block(*rig, setup, config(SynthMode::Subtractive, OscType::Saw), &peak)).to_be_true();
			expect(peak).to_equal(int64_t{0});
		});
	});
});
// clang-format on

DELUGE_SPEC(synth_engine_spec, synth_engine_spec_body)
