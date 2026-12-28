// The modern instrument shell, played directly and through CLAP's ABI (the two the same bit for bit): notes sound and
// end, a centred note is the bare pool's output, params land on the next block, a state lands at a block edge (the
// pool it replaces fading for one block), layers split notes by key, memory comes and goes through the host.

#include "plugin/events.h"
#include "plugin/instrument.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "plugin/types/placement.h"
#include "serialization/tree.h"

#include "test_host.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <cppspec.hpp>
import deluge.dsp.fp.warp;
import deluge.instruments.modern.audio.layers;
import deluge.instruments.modern.audio.matrix;
import deluge.instruments.modern.audio.pool;
import deluge.instruments.modern.audio.rows;
import deluge.instruments.modern.codec;
import deluge.instruments.modern.instrument;
import deluge.instruments.modern.state;

namespace {

using namespace spec_modern;
namespace pool = deluge::instruments::modern::audio::pool;
namespace warp = deluge::dsp::fp::warp;

[[nodiscard]] pool::WarpSound routed_sound() {
	pool::WarpSound s;
	s.osc[0] = {.shape = warp::Shape::SAW,
	            .slots = {pool::WarpSlotSound{.mode = warp::Mode::FM_PHASE, .modulator = pool::Modulator::OtherOsc},
	                      pool::WarpSlotSound{.mode = warp::Mode::FOLD}}};
	s.osc[1] = {.shape = warp::Shape::TRIANGLE,
	            .slots = {pool::WarpSlotSound{.mode = warp::Mode::RING, .modulator = pool::Modulator::Noise},
	                      pool::WarpSlotSound{}}};
	return s;
}

[[nodiscard]] Direct::State state_of(const pool::WarpSound& sound, uint8_t polyphony = 8) {
	Direct::State s;
	s.layers[0].engine = sound;
	s.layers[0].polyphony = polyphony;
	return s;
}

[[nodiscard]] plugin::Event note_on(uint32_t at, plugin::NoteId id, int16_t key, float velocity = 1.f) {
	return {.offset = at, .body = plugin::NoteOn{.note_id = id, .key = key, .velocity = velocity}};
}
[[nodiscard]] plugin::Event note_off(uint32_t at, plugin::NoteId id, int16_t key = plugin::kAnyKey) {
	return {.offset = at, .body = plugin::NoteOff{.note_id = id, .key = key}};
}
[[nodiscard]] plugin::Event param(WarpParam p, float value, uint32_t layer = 0) {
	return {.offset = 0,
	        .body = plugin::ParamValue{.id = plugin::ParamId{static_cast<uint32_t>(p) + (layer << kLayerShift)},
	                                   .value = value}};
}

/// Runs @p script on both paths and checks they agree; returns the direct run.
Run both(const Direct::State& state, const Script& script, std::size_t blocks) {
	DirectRig direct{state};
	ClapRig clap{state};
	Run a = run(direct, script, blocks);
	const Run b = run(clap, script, blocks);
	for (std::size_t i = 0; i < a.left.size(); ++i) {
		a.paths_differ += (a.left[i] != b.left[i] || a.right[i] != b.right[i]) ? 1 : 0;
	}
	a.paths_differ += a.ends.size() != b.ends.size() ? 1 : 0;
	return a;
}

[[nodiscard]] std::vector<float> defaults() {
	std::vector<float> v;
	for (const auto& p : WarpRow::params()) {
		v.push_back(p.default_value);
	}
	return v;
}

/// The bare warp pool fed one note on and then @p edit before block @p at: the instrument's centred mix (gain 1 on
/// both sides), @p blocks blocks.
template <class Edit>
std::vector<float> pool_mix(uint32_t offset, std::size_t at, const Edit& edit, std::size_t blocks) {
	const auto values = defaults();
	const RowContext rc{.sample_rate = 44100.f, .max_block = kBlock};
	pool::OwnedPool<WarpRow::Chain, 8, kBlock> pool{WarpRow::costs_for(routed_sound())};
	const WarpRow::Shared shared = WarpRow::shared_for(routed_sound(), values, rc);
	pool.set_shared(shared);
	pool.set_settings(WarpRow::settings_for(routed_sound(), default_amp(), rc));
	const uint32_t voice = pool.note_on({.note = 60.f, .velocity = 1.f, .offset = offset}, 1);
	std::vector<float> left(blocks * kBlock, 0.f);
	std::vector<float> right(blocks * kBlock, 0.f);
	for (std::size_t b = 0; b < blocks; ++b) {
		if (b == at) {
			edit(pool, voice);
		}
		pool.render_into(
		    kBlock,
		    [&](const auto& part, auto& blocks_of) {
			    const PartInput input{.on = part.on};
			    WarpRow::controls<float>(shared, values, std::span<const PartInput, 1>{&input, 1}, rc, blocks_of);
		    },
		    [](const auto&) { return pool::StereoGain{.left = 1.f, .right = 1.f}; },
		    std::span{left}.subspan(b * kBlock, kBlock), std::span{right}.subspan(b * kBlock, kBlock));
	}
	return left;
}
/// A layer's own param @p local of layer 0 set to @p value.
[[nodiscard]] plugin::Event own(uint32_t local, float value) {
	return {.offset = 0, .body = plugin::ParamValue{.id = plugin::ParamId{local}, .value = value}};
}

/// The routed sound with @p cables after its default (velocity onto level), and @p lfos.
[[nodiscard]] Direct::State
with_cables(std::initializer_list<deluge::instruments::modern::audio::matrix::Cable> cables,
            std::array<deluge::instruments::modern::audio::matrix::LfoSettings, 4> lfos = kDefaultLfos) {
	Direct::State st = state_of(routed_sound());
	for (const auto& c : cables) {
		st.layers[0].cables[st.layers[0].cable_count++] = c;
	}
	st.layers[0].lfos = lfos;
	return st;
}

/// The bare warp pool playing note 60 at @p velocity with row @p values, mixed at @p gain on both sides.
std::vector<float> bare(const std::vector<float>& values, float velocity, float gain, std::size_t blocks) {
	const RowContext rc{.sample_rate = 44100.f, .max_block = kBlock};
	pool::OwnedPool<WarpRow::Chain, 8, kBlock> pool{WarpRow::costs_for(routed_sound())};
	const WarpRow::Shared shared = WarpRow::shared_for(routed_sound(), values, rc);
	pool.set_shared(shared);
	pool.set_settings(WarpRow::settings_for(routed_sound(), default_amp(), rc));
	pool.set_fade_samples(static_cast<float>(kBlock));
	std::ignore = pool.note_on({.note = 60.f, .velocity = velocity}, 1);
	std::vector<float> left(blocks * kBlock, 0.f);
	std::vector<float> right(blocks * kBlock, 0.f);
	for (std::size_t b = 0; b < blocks; ++b) {
		pool.render_into(
		    kBlock,
		    [&](const auto& part, auto& blocks_of) {
			    const PartInput input{.on = part.on};
			    WarpRow::controls<float>(shared, values, std::span<const PartInput, 1>{&input, 1}, rc, blocks_of);
		    },
		    [&](const auto&) { return pool::StereoGain{.left = gain, .right = gain}; },
		    std::span{left}.subspan(b * kBlock, kBlock), std::span{right}.subspan(b * kBlock, kBlock));
	}
	return left;
}

/// Block @p b 's peak in @p a over its peak in @p plain: the gain a cable gave that block.
[[nodiscard]] float ratio_at(const std::vector<float>& a, const std::vector<float>& plain, std::size_t b) {
	float top_a = 0.f;
	float top_p = 0.f;
	for (std::size_t i = b * kBlock; i < (b + 1) * kBlock; ++i) {
		top_a = std::max(top_a, std::abs(a[i]));
		top_p = std::max(top_p, std::abs(plain[i]));
	}
	return top_p > 0.f ? top_a / top_p : 0.f;
}

/// The largest |a − b| over the first @p n samples, against the larger peak.
[[nodiscard]] float relative_gap(const std::vector<float>& a, const std::vector<float>& b, std::size_t n) {
	float gap = 0.f;
	float top = 0.f;
	for (std::size_t i = 0; i < n; ++i) {
		gap = std::max(gap, std::abs(a[i] - b[i]));
		top = std::max({top, std::abs(a[i]), std::abs(b[i])});
	}
	return top > 0.f ? gap / top : gap;
}

/// Samples where @p r's left differs from @p want.
std::size_t differing(const Run& r, const std::vector<float>& want) {
	std::size_t n = 0;
	for (std::size_t i = 0; i < want.size(); ++i) {
		n += r.left[i] != want[i] ? 1 : 0;
	}
	return n;
}

} // namespace

// clang-format off
describe modern_instrument("the modern instrument", ${
	it("is an instrument", _ {
		expect(plugin::instrument<Direct, TestHost>).to_equal(true);
	});

	it("is silent and asleep with no notes", _ {
		const Run r = both(state_of(routed_sound()), {}, 2);
		expect(r.paths_differ).to_equal(std::size_t{0});
		expect(peak(r.left, 0, r.left.size())).to_equal(0.f);
		expect(r.status.back()).to_equal(plugin::Status::Sleep);
	});

	it("sounds a note and ends it after its release", _ {
		Script s;
		s[0] = {note_on(0, 7, 60)};
		s[2] = {note_off(0, 7)};
		const Run r = both(state_of(routed_sound()), s, 200);
		expect(r.paths_differ).to_equal(std::size_t{0});
		expect(peak(r.left, kBlock, 2 * kBlock)).to_be_greater_than(0.f);
		expect(r.ends.size()).to_equal(std::size_t{1});
		expect(r.ends[0].note_id).to_equal(7);
		expect(r.ends[0].key).to_equal(int16_t{60});
		expect(r.status.back()).to_equal(plugin::Status::Sleep);
	});

	it("releases by key when the note id is a wildcard", _ {
		Script s;
		s[0] = {note_on(0, 3, 62)};
		s[1] = {note_off(0, plugin::kAnyNote, 62)};
		const Run r = both(state_of(routed_sound()), s, 200);
		expect(r.paths_differ).to_equal(std::size_t{0});
		expect(r.ends.size()).to_equal(std::size_t{1});
		expect(r.ends[0].note_id).to_equal(3);
	});

	it("plays a centred note as the pool alone, bit for bit", _ {
		auto values = defaults();
		values[static_cast<uint32_t>(WarpParam::Osc2Level)] = 0.4f;
		Script s;
		s[0] = {param(WarpParam::Osc2Level, 0.4f), note_on(0, 1, 60)};
		const Run r = both(state_of(routed_sound()), s, 8);
		expect(r.paths_differ).to_equal(std::size_t{0});

		const RowContext rc{.sample_rate = 44100.f, .max_block = kBlock};
		pool::OwnedPool<WarpRow::Chain, 8, kBlock> pool{WarpRow::costs_for(routed_sound())};
		const WarpRow::Shared shared = WarpRow::shared_for(routed_sound(), values, rc);
		pool.set_shared(shared);
		pool.set_settings(WarpRow::settings_for(routed_sound(), default_amp(), rc));
		std::ignore = pool.note_on({.note = 60.f, .velocity = 1.f}, 1);
		std::size_t differ = 0;
		for (std::size_t b = 0; b < 8; ++b) {
			pool.render(kBlock, [&](const auto& part, auto& blocks) {
				const PartInput input{.on = part.on};
				WarpRow::controls<float>(shared, values, std::span<const PartInput, 1>{&input, 1}, rc, blocks);
			});
			pool.for_each_part([&](std::size_t slot, const auto& /*part*/) {
				for (std::size_t i = 0; i < kBlock; ++i) {
					const float want = pool.output(slot, i);
					differ += (r.left[(b * kBlock) + i] != want || r.right[(b * kBlock) + i] != want) ? 1 : 0;
				}
			});
		}
		expect(differ).to_equal(std::size_t{0});
		expect(peak(r.left, 0, r.left.size())).to_be_greater_than(0.f);
	});

	it("applies a param on the next block", _ {
		Script s;
		s[0] = {note_on(0, 1, 60)};
		s[4] = {param(WarpParam::Osc1Level, 0.f), param(WarpParam::Osc2Level, 0.f), param(WarpParam::NoiseLevel, 0.f)};
		const Run r = both(state_of(routed_sound()), s, 10);
		expect(r.paths_differ).to_equal(std::size_t{0});
		expect(peak(r.left, 3 * kBlock, 4 * kBlock)).to_be_greater_than(0.01f);
		expect(peak(r.left, 6 * kBlock, 10 * kBlock)).to_be_less_than(1e-6f);
	});

	it("rebuilds the envelope when its params change", _ {
		Script slow;
		slow[0] = {own(kEnvParam, 1.f), note_on(0, 1, 60)};
		const Run r = both(state_of(routed_sound()), slow, 1);
		expect(r.paths_differ).to_equal(std::size_t{0});
		Script quick;
		quick[0] = {note_on(0, 1, 60)};
		const Run q = both(state_of(routed_sound()), quick, 1);
		expect(q.paths_differ).to_equal(std::size_t{0});
		expect(peak(r.left, 0, kBlock)).to_be_less_than(0.05f);
		expect(peak(q.left, 0, kBlock)).to_be_greater_than(0.3f);
	});

	it("crosses held notes over when a new state changes only the sound", _ {
		DirectRig rig{state_of(routed_sound())};
		Script s;
		s[0] = {note_on(0, 1, 60)};
		const Run before = run(rig, s, 4);
		pool::WarpSound other = routed_sound();
		other.osc[0].shape = warp::Shape::TRIANGLE;
		const std::size_t allocated = rig.host.allocations.size();
		expect(rig.inst.set_state(state_of(other))).to_equal(true);
		expect(rig.host.allocations.size()).to_equal(allocated); // the pool is kept
		const Run after = run(rig, {}, 2);
		Run got = before;
		got.left.insert(got.left.end(), after.left.begin(), after.left.end());
		const auto edit = [&](pool::Change change) {
			return [&, change](auto& pool, uint32_t /*voice*/) {
				pool.set_shared(WarpRow::shared_for(other, defaults(), {.sample_rate = 44100.f, .max_block = kBlock}), change);
			};
		};
		expect(differing(got, pool_mix(0, 4, edit(pool::Change::Crossfade), 6))).to_equal(std::size_t{0});
		expect(differing(got, pool_mix(0, 4, edit(pool::Change::InPlace), 6))).to_be_greater_than(kBlock / 2);
	});

	it("applies an attack edit to a new note's attack, a held note in its sustain playing on", _ {
		Script held;
		held[0] = {note_on(0, 1, 60)};
		Script edited = held;
		edited[4] = {own(kEnvParam, 1.f)};
		const Run plain = both(state_of(routed_sound()), held, 6);
		const Run slow = both(state_of(routed_sound()), edited, 6);
		expect(slow.paths_differ).to_equal(std::size_t{0});
		expect(differing(slow, plain.left)).to_equal(std::size_t{0});
		Script with_second = held;
		with_second[4] = {note_on(0, 2, 67)};
		Script slow_second = held;
		slow_second[4] = {own(kEnvParam, 1.f), note_on(0, 2, 67)};
		const Run quick_b = both(state_of(routed_sound()), with_second, 5);
		const Run slow_b = both(state_of(routed_sound()), slow_second, 5);
		float quick_peak = 0.f;
		float slow_peak = 0.f;
		for (std::size_t i = 4 * kBlock; i < 5 * kBlock; ++i) {
			quick_peak = std::max(quick_peak, std::abs(quick_b.left[i] - plain.left[i]));
			slow_peak = std::max(slow_peak, std::abs(slow_b.left[i] - plain.left[i]));
		}
		expect(quick_peak).to_be_greater_than(0.1f);
		expect(slow_peak).to_be_less_than(0.05f);
	});

	it("ends at once a note every pool refuses, and the rest as their voices go", _ {
		Script s;
		for (int16_t k = 0; k < 12; ++k) { // a twelve-note chord into a one-voice layer, in one block
			s[0].push_back(note_on(0, static_cast<plugin::NoteId>(k + 1), static_cast<int16_t>(48 + k)));
		}
		DirectRig rig{state_of(routed_sound(), 1)};
		const Run r = run(rig, s, 3);
		expect(r.ends.size()).to_equal(std::size_t{11}); // two refused, nine dropped; the last plays on
	});

	it("lands a state at a block edge, fading the pool it replaces", _ {
		DirectRig rig{state_of(routed_sound(), 8)};
		Script s;
		s[0] = {note_on(0, 1, 60)};
		Run before = run(rig, s, 4);
		const std::size_t allocated = rig.host.allocations.size();
		expect(rig.inst.set_state(state_of(routed_sound(), 4))).to_equal(true);
		expect(rig.host.allocations.size()).to_equal(allocated + 1); // the new pool
		Run after = run(rig, {}, 2);
		const float held = peak(before.left, 3 * kBlock, 4 * kBlock);
		// A linear fade over the block: its last sample at 1/kBlock of full gain
		expect(std::abs(after.left[kBlock - 1])).to_be_less_than(held * 2.f / static_cast<float>(kBlock));
		expect(peak(after.left, kBlock, 2 * kBlock)).to_equal(0.f);              // the note was the old pool's
		expect(after.ends.size()).to_equal(std::size_t{1});
		expect(rig.inst.set_state(state_of(routed_sound(), 4))).to_equal(true); // frees the retired generation
		expect(rig.host.allocations.size()).to_equal(allocated);
	});

	it("keeps a pool across a state that changes only its sound", _ {
		DirectRig rig{state_of(routed_sound(), 8)};
		Script s;
		s[0] = {note_on(0, 1, 60)};
		std::ignore = run(rig, s, 2);
		const std::size_t allocated = rig.host.allocations.size();
		pool::WarpSound triangle = routed_sound();
		triangle.osc[0].shape = warp::Shape::TRIANGLE;
		expect(rig.inst.set_state(state_of(triangle, 8))).to_equal(true);
		expect(rig.host.allocations.size()).to_equal(allocated); // no new pool
		const Run after = run(rig, {}, 2);
		expect(peak(after.left, kBlock, 2 * kBlock)).to_be_greater_than(0.01f); // the note plays on
		expect(after.ends.size()).to_equal(std::size_t{0});
	});

	it("routes notes to layers by key range", _ {
		Direct::State st = state_of(routed_sound());
		st.layer_count = 2;
		st.layers[0].keys = {.low = 0, .high = 59};
		st.layers[1].engine = routed_sound();
		st.layers[1].keys = {.low = 60, .high = 127};
		DirectRig rig{st};
		Script s;
		s[0] = {note_on(0, 1, 48)};
		std::ignore = run(rig, s, 1);
		expect(rig.inst.voice_count()).to_equal(1U);
		Script t;
		t[0] = {note_on(0, 2, 72)};
		std::ignore = run(rig, t, 1);
		expect(rig.inst.voice_count()).to_equal(2U);
		Script mute;
		mute[0] = {{.offset = 0, .body = plugin::ParamValue{.id = plugin::ParamId{kLevelParam + (1U << kLayerShift)},
		                                                     .value = 0.f}}};
		const Run quiet = run(rig, mute, 2);
		// layer 1 muted: only key 48 sounds; muting layer 0 too silences it all
		Script both_mute;
		both_mute[0] = {{.offset = 0, .body = plugin::ParamValue{.id = plugin::ParamId{kLevelParam}, .value = 0.f}}};
		const Run silent = run(rig, both_mute, 2);
		expect(peak(quiet.left, kBlock, 2 * kBlock)).to_be_greater_than(0.f);
		expect(peak(silent.left, kBlock, 2 * kBlock)).to_equal(0.f);
	});

	it("frees all it allocated, and asked for fast memory", _ {
		auto rig = std::make_unique<DirectRig>(state_of(routed_sound()));
		expect(rig->host.allocations.size()).to_equal(std::size_t{1});
		expect(rig->host.allocations.begin()->second.placement).to_equal(plugin::Placement::Fast);
		TestHost& host = rig->host;
		rig->inst.deactivate();
		expect(host.allocations.size()).to_equal(std::size_t{0});
	});

	it("keeps a playing pool when a second state replaces one not yet taken", _ {
		DirectRig rig{state_of(routed_sound(), 8)};
		Script s;
		s[0] = {note_on(0, 1, 60)};
		std::ignore = run(rig, s, 1);
		pool::WarpSound triangle = routed_sound();
		triangle.osc[0].shape = warp::Shape::TRIANGLE;
		expect(rig.inst.set_state(state_of(triangle, 8))).to_equal(true); // keeps the playing pool
		expect(rig.inst.set_state(state_of(routed_sound(), 4))).to_equal(true); // undoes that, a new pool
		expect(rig.host.allocations.size()).to_equal(std::size_t{2}); // the playing pool is still held
		const Run after = run(rig, {}, 4);
		expect(after.ends.size()).to_equal(std::size_t{1}); // the old pool's note faded and ended
		rig.inst.on_main_thread();
		expect(rig.host.allocations.size()).to_equal(std::size_t{1});
	});

	it("lets a second state wait while the first's fade runs, and frees both", _ {
		DirectRig rig{state_of(routed_sound(), 8)};
		Script s;
		s[0] = {note_on(0, 1, 60)};
		std::ignore = run(rig, s, 1);
		expect(rig.inst.set_state(state_of(routed_sound(), 4))).to_equal(true);
		std::ignore = run(rig, {}, 1); // the switch: the old pool fades
		expect(rig.inst.set_state(state_of(routed_sound(), 2))).to_equal(true);
		const Run after = run(rig, {}, 4);
		expect(after.ends.size()).to_equal(std::size_t{1});
		expect(rig.host.main_requests).to_be_greater_than(0U);
		rig.inst.on_main_thread();
		expect(rig.host.allocations.size()).to_equal(std::size_t{1});
	});

	it("keeps row params set before activation", _ {
		TestHost host;
		Direct inst;
		std::ignore = inst.set_state(state_of(routed_sound()));
		plugin::ProcessOut none{};
		const std::array<plugin::Event, 1> early{param(WarpParam::Osc1Level, 0.2f)};
		std::ignore = inst.process({.frames = 0, .events = early}, none);
		std::ignore = inst.activate({.sample_rate = 44100.f, .max_block = kBlock}, host);
		expect(inst.value(plugin::ParamId{static_cast<uint32_t>(WarpParam::Osc1Level)})).to_equal(0.2f);
		inst.deactivate();
	});

	it("clamps a row param to its range", _ {
		DirectRig rig{state_of(routed_sound())};
		Script s;
		s[0] = {param(WarpParam::Resonance, 0.f)};
		std::ignore = run(rig, s, 1);
		expect(rig.inst.value(plugin::ParamId{static_cast<uint32_t>(WarpParam::Resonance)})).to_equal(0.5f);
	});

	it("ends a note no layer plays at once, booking nothing", _ {
		Direct::State st = state_of(routed_sound());
		st.layers[0].keys = {.low = 0, .high = 59};
		DirectRig rig{st};
		Script s;
		s[0] = {note_on(0, 4, 72)};
		const Run r = run(rig, s, 1);
		expect(r.ends.size()).to_equal(std::size_t{1});
		expect(r.ends[0].note_id).to_equal(4);
		expect(rig.host.admitted.size()).to_equal(std::size_t{0});
	});

	it("starts a note on its sample, as the pool alone", _ {
		Script s;
		s[0] = {note_on(37, 1, 60)};
		const Run r = both(state_of(routed_sound()), s, 6);
		expect(r.paths_differ).to_equal(std::size_t{0});
		expect(peak(r.left, 0, 37)).to_equal(0.f);
		expect(peak(r.left, 37, 64)).to_be_greater_than(0.f);
		expect(differing(r, pool_mix(37, 99, [](auto&, uint32_t) {}, 6))).to_equal(std::size_t{0});
	});
	it("releases and chokes a note on its sample, as the pool alone", _ {
		Script off;
		off[0] = {note_on(0, 1, 60)};
		off[3] = {note_off(50, 1)};
		const Run released = both(state_of(routed_sound()), off, 8);
		expect(released.paths_differ).to_equal(std::size_t{0});
		expect(differing(released, pool_mix(0, 3, [](auto& pool, uint32_t v) { pool.release(v, 50); }, 8)))
		    .to_equal(std::size_t{0});
		Script choke;
		choke[0] = {note_on(0, 1, 60)};
		choke[3] = {{.offset = 50, .body = plugin::NoteChoke{.note_id = 1}}};
		const Run choked = both(state_of(routed_sound()), choke, 8);
		expect(choked.paths_differ).to_equal(std::size_t{0});
		expect(differing(choked, pool_mix(0, 3, [](auto& pool, uint32_t v) { pool.fade(v, 50); }, 8)))
		    .to_equal(std::size_t{0});
		expect(choked.left[(3 * kBlock) + 49]).not_().to_equal(0.f); // still sounding just before the choke
	});

	it("ends a note choked in its own block", _ {
		DirectRig rig{state_of(routed_sound())};
		Script s;
		s[0] = {note_on(0, 5, 60), {.offset = 0, .body = plugin::NoteChoke{.note_id = 5}}};
		const Run r = run(rig, s, 4);
		expect(r.ends.size()).to_equal(std::size_t{1});
		expect(r.ends[0].note_id).to_equal(5);
	});

	it("ends both notes when two start in one block on one voice", _ {
		DirectRig rig{state_of(routed_sound(), 1)};
		Script s;
		s[0] = {note_on(0, 1, 60), note_on(0, 2, 62)};
		s[1] = {note_off(0, 2)};
		const Run r = run(rig, s, 200);
		expect(r.ends.size()).to_equal(std::size_t{2});
	});

	it("fades a choke whole over blocks shorter than the fade", _ {
		DirectRig rig{state_of(routed_sound())}; // fades last one 64-sample block
		constexpr uint32_t kShort = 16;
		std::vector<float> left(kShort);
		std::vector<float> right(kShort);
		plugin::NoteEnds<64> ends;
		const std::array<plugin::Event, 1> on{note_on(0, 1, 60)};
		const std::array<plugin::Event, 1> choke{{{.offset = 0, .body = plugin::NoteChoke{.note_id = 1}}}};
		plugin::ProcessOut out{.left = left, .right = right, .note_ends = &ends};
		std::ignore = rig.inst.process({.frames = kShort, .events = on}, out);
		for (int b = 0; b < 16; ++b) {
			std::ignore = rig.inst.process({.frames = kShort}, out);
		}
		std::ignore = rig.inst.process({.frames = kShort, .events = choke}, out);
		std::size_t blocks = 0;
		float last = 0.f;
		while (ends.ends().empty() && blocks < 32) {
			last = std::abs(left[kShort - 1]);
			std::ignore = rig.inst.process({.frames = kShort}, out);
			++blocks;
		}
		expect(ends.ends().size()).to_equal(std::size_t{1});
		expect(blocks).to_be_greater_than(std::size_t{2}); // still sounding after the choke's own short block
		expect(last).to_be_less_than(0.01f);              // and faded out before it ended
	});

	it("books a kept pool at its new sound's cost", _ {
		DirectRig rig{state_of(routed_sound())};
		pool::WarpSound super = routed_sound();
		super.osc[0].slots[0] = pool::WarpSlotSound{.mode = warp::Mode::SUPER};
		expect(rig.inst.set_state(state_of(super))).to_equal(true);
		std::ignore = run(rig, {}, 1);
		Script s;
		s[0] = {note_on(0, 1, 60)};
		std::ignore = run(rig, s, 1);
		const pool::CostTable c = WarpRow::costs_for(super);
		expect(rig.host.admitted.back())
		    .to_equal(static_cast<uint32_t>((c.mono * static_cast<float>(kBlock)) + 3200.f));
	});

	it("round-trips its state through the codec", _ {
		Direct::State st = state_of(routed_sound(), 5);
		st.layers[0].keys = {.low = 12, .high = 96};
		st.layers[0].velocities = {.low = 0.25f, .high = 0.75f};
		st.layers[0].wavetables[1].set("WT/BASIC.wav");
		std::get<pool::WarpSound>(st.layers[0].engine).osc[0].super_count = 5;
		const auto value = Direct::encode(st, {});
		Direct::State back;
		expect(Direct::decode(value, back, {}).has_value()).to_equal(true);
		expect(deluge::serialization::first_difference(Direct::encode(back, {}), value)).to_equal(std::string{});
		expect(back.layers[0].polyphony).to_equal(uint8_t{5});
		expect(back.layers[0].keys == st.layers[0].keys).to_equal(true);
		expect(back.layers[0].velocities == st.layers[0].velocities).to_equal(true);
		expect(back.layers[0].wavetables[1].view()).to_equal(std::string_view{"WT/BASIC.wav"});
	});

	it("saves a warp layer's two table paths as two entries", _ {
		Direct::State st = state_of(routed_sound());
		st.layers[0].wavetables = {}; // the new layer's built-in defaults cleared: this pins the codec's list
		st.layers[0].wavetables[0].set("A");
		const auto value = Direct::encode(st, {});
		const auto& tables = *value.find("layers")->items()[0].find("wavetables");
		expect(tables.items().size()).to_equal(std::size_t{2});
		expect(*deluge::serialization::text_of(&tables.items()[0])).to_equal(std::string{"A"});
		expect(*deluge::serialization::text_of(&tables.items()[1])).to_equal(std::string{});
	});

	it("saves and reads six table paths", _ {
		Direct::State st = state_of(routed_sound());
		for (std::size_t k = 0; k < kMaxRowTables; ++k) {
			st.layers[0].wavetables[k].set("t" + std::to_string(k));
		}
		const auto value = Direct::encode(st, {});
		expect(value.find("layers")->items()[0].find("wavetables")->items().size()).to_equal(std::size_t{6});
		Direct::State back;
		expect(Direct::decode(value, back, {}).has_value()).to_equal(true);
		for (std::size_t k = 0; k < kMaxRowTables; ++k) {
			expect(std::string{back.layers[0].wavetables[k].view()}).to_equal("t" + std::to_string(k));
		}
	});

	it("saves a fourth path with the empty ones before it", _ {
		Direct::State st = state_of(routed_sound());
		st.layers[0].wavetables = {};
		st.layers[0].wavetables[3].set("x");
		const auto value = Direct::encode(st, {});
		const auto& tables = *value.find("layers")->items()[0].find("wavetables");
		expect(tables.items().size()).to_equal(std::size_t{4});
		expect(*deluge::serialization::text_of(&tables.items()[0])).to_equal(std::string{});
		expect(*deluge::serialization::text_of(&tables.items()[3])).to_equal(std::string{"x"});
	});

	it("reads a two-entry array into the first two slots and leaves the rest empty", _ {
		Direct::State st = state_of(routed_sound());
		st.layers[0].wavetables[1].set("B");
		const auto value = Direct::encode(st, {});
		Direct::State back;
		back.layers[0].wavetables[4].set("stale");
		expect(Direct::decode(value, back, {}).has_value()).to_equal(true);
		expect(back.layers[0].wavetables[1].view()).to_equal(std::string_view{"B"});
		for (std::size_t k = 2; k < kMaxRowTables; ++k) {
			expect(back.layers[0].wavetables[k].empty()).to_equal(true);
		}
	});

	it("makes a harder note louder by its default cable: a gain of velocity², times the level at any level", _ {
		Script s;
		s[0] = {note_on(0, 1, 60, 0.5f)};
		const Run r = both(state_of(routed_sound()), s, 6);
		expect(r.paths_differ).to_equal(std::size_t{0});
		expect(differing(r, bare(defaults(), 0.5f, 0.25f, 6))).to_equal(std::size_t{0});
		expect(peak(r.left, 0, r.left.size())).to_be_greater_than(0.f);
		// A layer turned down scales a soft note, never silences it
		Script quiet;
		quiet[0] = {own(kLevelParam, 0.25f), note_on(0, 1, 60, 0.5f)};
		const Run q = both(state_of(routed_sound()), quiet, 6);
		expect(q.paths_differ).to_equal(std::size_t{0});
		expect(differing(q, bare(defaults(), 0.5f, 0.25f * 0.25f, 6))).to_equal(std::size_t{0});
	});

	it("sounds a default patch as before loudness multiplied, within a rounding", _ {
		for (const float v : {0.3f, 0.7f, 1.f}) {
			Script s;
			s[0] = {note_on(0, 1, 60, v)};
			const Run r = both(state_of(routed_sound()), s, 6);
			expect(r.paths_differ).to_equal(std::size_t{0});
			const float was = 1.f - (1.f - v); // the root-space arithmetic it replaced
			const std::vector<float> want = bare(defaults(), v, was * was, 6);
			expect(relative_gap(r.left, want, want.size())).to_be_less_than(1e-6f);
		}
	});

	it("lets a layer-wide LFO on level shape it, the knob its peak", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		const auto st =
		    with_cables({{.source = matrix::Source::Lfo1,
		                  .target = static_cast<uint16_t>(kLevelParam),
		                  .slot = 1,
		                  .polarity = matrix::Polarity::Unipolar}});
		Script s;
		s[0] = {own(kLevelParam, 0.5f), own(kDepthParam + 1, 1.f), own(kLfoRateParam, 20.f), note_on(0, 1, 60)};
		Script plain;
		plain[0] = {own(kLevelParam, 0.5f), note_on(0, 1, 60)};
		const Run r = both(st, s, 80);
		const Run base = both(st, plain, 80);
		expect(r.paths_differ).to_equal(std::size_t{0});
		expect(peak(r.left, 0, r.left.size())).to_be_less_than(peak(base.left, 0, base.left.size()) * 1.0001f);
		float quietest = 1.f;
		for (std::size_t b = 10; b < 80; ++b) {
			const float there = peak(base.left, b * kBlock, (b + 1) * kBlock);
			if (there > 0.f) {
				quietest = std::min(quietest, peak(r.left, b * kBlock, (b + 1) * kBlock) / there);
			}
		}
		expect(quietest).to_be_less_than(0.5f);
	});

	it("opens the cutoff by velocity in octaves, exactly as the param set there", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		const uint16_t cutoff = static_cast<uint16_t>(WarpParam::Cutoff);
		Script s;
		s[0] = {param(WarpParam::Cutoff, 200.f), own(kDepthParam + 1, 0.5f), note_on(0, 1, 60)};
		const Run r = both(with_cables({{.source = matrix::Source::Velocity, .target = cutoff, .slot = 1}}), s, 6);
		expect(r.paths_differ).to_equal(std::size_t{0});
		const matrix::Space space{.kind = deluge::plugin::ModSpace::Log, .min = 20.f, .max = 20000.f};
		auto opened = defaults();
		opened[cutoff] = space.to_value(space.to_mod(200.f) + ((0.5f * space.span()) * 1.f));
		auto closed = defaults();
		closed[cutoff] = 200.f;
		expect(differing(r, bare(opened, 1.f, 1.f, 6))).to_equal(std::size_t{0});
		expect(differing(r, bare(closed, 1.f, 1.f, 6))).to_be_greater_than(kBlock);
	});

	it("moves a macro's destination from the block its value arrives", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		const auto st = with_cables({{.source = matrix::Source::Macro1, .target = static_cast<uint16_t>(WarpParam::Cutoff), .slot = 1}});
		Script still;
		still[0] = {param(WarpParam::Cutoff, 200.f), own(kDepthParam + 1, 0.5f), note_on(0, 1, 60)};
		Script moved = still;
		moved[3] = {own(kMacroParam, 1.f)};
		const Run a = both(st, still, 6);
		const Run b = both(st, moved, 6);
		expect(b.paths_differ).to_equal(std::size_t{0});
		std::size_t before = 0;
		for (std::size_t i = 0; i < 3 * kBlock; ++i) {
			before += a.left[i] != b.left[i] ? 1 : 0;
		}
		expect(before).to_equal(std::size_t{0});
		expect(differing(b, std::vector<float>(a.left.begin(), a.left.begin() + (6 * kBlock)))).to_be_greater_than(kBlock);
	});

	it("runs a layer LFO at its rate, which a macro can raise an octave", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		const uint16_t cutoff = static_cast<uint16_t>(WarpParam::Cutoff);
		const matrix::Cable lfo{.source = matrix::Source::Lfo1, .target = cutoff, .slot = 1};
		const float octave = 1.f / (matrix::log2(50.f) - matrix::log2(0.01f));
		Script fast;
		fast[0] = {param(WarpParam::Cutoff, 800.f), own(kDepthParam + 1, 0.2f), own(kLfoRateParam, 8.f), note_on(0, 1, 60)};
		Script raised;
		raised[0] = {param(WarpParam::Cutoff, 800.f), own(kDepthParam + 1, 0.2f), own(kLfoRateParam, 4.f),
		             own(kDepthParam + 2, octave), own(kMacroParam, 1.f), note_on(0, 1, 60)};
		Script slow;
		slow[0] = {param(WarpParam::Cutoff, 800.f), own(kDepthParam + 1, 0.2f), own(kLfoRateParam, 4.f), note_on(0, 1, 60)};
		const Run a = both(with_cables({lfo}), fast, 60);
		const Run b = both(with_cables({lfo, {.source = matrix::Source::Macro1,
		                                      .target = static_cast<uint16_t>(kLfoRateParam), .slot = 2}}),
		                   raised, 60);
		const Run c = both(with_cables({lfo}), slow, 60);
		expect(b.paths_differ).to_equal(std::size_t{0});
		expect(relative_gap(a.left, b.left, a.left.size())).to_be_less_than(1e-3f);
		expect(relative_gap(a.left, c.left, a.left.size())).to_be_greater_than(1e-2f);
	});

	it("syncs an LFO to the host's tempo and beat", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		const uint16_t cutoff = static_cast<uint16_t>(WarpParam::Cutoff);
		auto synced_lfos = kDefaultLfos;
		synced_lfos[0].sync = matrix::LfoSync::D4;
		Script s;
		s[0] = {param(WarpParam::Cutoff, 800.f), own(kDepthParam + 1, 0.2f), note_on(0, 1, 60)};
		DirectRig synced{with_cables({{.source = matrix::Source::Lfo1, .target = cutoff, .slot = 1}}, synced_lfos)};
		// Half a beat in: a quarter-note LFO locked to the beat is half a cycle on
		synced.transport = {.tempo = 60.f, .beat = 0.5, .playing = true, .valid = true, .beat_valid = true};
		auto half_lfos = kDefaultLfos;
		half_lfos[0].phase = 0.5f;
		Script free = s;
		free[0].push_back(own(kLfoRateParam, 1.f));
		DirectRig half{with_cables({{.source = matrix::Source::Lfo1, .target = cutoff, .slot = 1}}, half_lfos)};
		DirectRig from_zero{with_cables({{.source = matrix::Source::Lfo1, .target = cutoff, .slot = 1}})};
		Script faster = s;
		faster[0].push_back(own(kLfoRateParam, 2.f));
		auto half_two_hz = half_lfos;
		DirectRig two_hz{with_cables({{.source = matrix::Source::Lfo1, .target = cutoff, .slot = 1}}, half_two_hz)};
		const Run a = run(synced, s, 80);
		const Run b = run(half, free, 80);
		const Run z = run(from_zero, free, 80);
		const Run c = run(two_hz, faster, 80);
		expect(relative_gap(a.left, b.left, a.left.size())).to_be_less_than(1e-3f); // 1 Hz, from the beat's phase
		expect(relative_gap(a.left, z.left, a.left.size())).to_be_greater_than(1e-2f); // not from 0: it locked
		expect(relative_gap(a.left, c.left, a.left.size())).to_be_greater_than(1e-2f);
	});

	it("restarts a part LFO with each note", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		const matrix::Cable lfo{.source = matrix::Source::Lfo2, .target = static_cast<uint16_t>(WarpParam::Cutoff), .slot = 1};
		Script first;
		first[0] = {param(WarpParam::Cutoff, 800.f), own(kEnvParam + 4, 0.005f), own(kDepthParam + 1, 0.3f),
		            note_on(0, 1, 60)};
		Script later = first;
		later[0].back() = note_on(0, 2, 48);
		later[1] = {note_off(0, 2)};
		later[20] = {note_on(0, 1, 60)};
		const Run a = run(*std::make_unique<DirectRig>(with_cables({lfo})), first, 20);
		const Run b = run(*std::make_unique<DirectRig>(with_cables({lfo})), later, 40);
		std::size_t differ = 0;
		for (std::size_t i = 0; i < 20 * kBlock; ++i) {
			differ += b.left[(20 * kBlock) + i] != a.left[i] ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
	});

	it("restarts a layer LFO triggered by notes at each new note", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		auto lfos = kDefaultLfos;
		lfos[0].trigger = matrix::LfoTrigger::Note;
		const matrix::Cable lfo{.source = matrix::Source::Lfo1, .target = static_cast<uint16_t>(WarpParam::Cutoff), .slot = 1};
		Script first;
		first[0] = {param(WarpParam::Cutoff, 800.f), own(kEnvParam + 4, 0.005f), own(kDepthParam + 1, 0.3f),
		            own(kLfoRateParam, 3.f), note_on(0, 1, 60)};
		Script later = first;
		later[0].back() = note_on(0, 2, 48);
		later[1] = {note_off(0, 2)};
		later[20] = {note_on(0, 1, 60)};
		const Run a = run(*std::make_unique<DirectRig>(with_cables({lfo}, lfos)), first, 20);
		const Run b = run(*std::make_unique<DirectRig>(with_cables({lfo}, lfos)), later, 40);
		std::size_t differ = 0;
		for (std::size_t i = 0; i < 20 * kBlock; ++i) {
			differ += b.left[(20 * kBlock) + i] != a.left[i] ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
	});

	it("opens and closes a note's loudness by an envelope on its gain", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		const auto st =
		    with_cables({{.source = matrix::Source::Env2, .target = static_cast<uint16_t>(kGainParam), .slot = 1}});
		Script s;
		s[0] = {own(kEnvParam + 4, 2.f), own(kDepthParam + 1, 1.f), own(kEnvParam + 5, 0.01f),
		        own(kEnvParam + 7, 0.05f), own(kEnvParam + 8, 0.3f), own(kEnvParam + 9, 0.02f), note_on(0, 1, 60)};
		s[40] = {note_off(0, 1)};
		Script plain = s;
		plain[0] = {own(kEnvParam + 4, 2.f), note_on(0, 1, 60)};
		const Run r = both(st, s, 70);
		const Run base = both(st, plain, 70);
		expect(r.paths_differ).to_equal(std::size_t{0});
		expect(ratio_at(r.left, base.left, 3)).to_be_greater_than(0.5f);          // through its attack
		expect(std::abs(ratio_at(r.left, base.left, 35) - 0.3f)).to_be_less_than(0.02f); // at its sustain
		expect(ratio_at(r.left, base.left, 60)).to_be_less_than(0.02f);           // released
	});

	it("reaches a fast attack's peak within its first block", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		const auto st =
		    with_cables({{.source = matrix::Source::Env2, .target = static_cast<uint16_t>(kGainParam), .slot = 1}});
		Script s;
		s[0] = {own(kDepthParam + 1, 1.f), own(kEnvParam + 5, 0.0005f), note_on(0, 1, 60)};
		Script plain;
		plain[0] = {note_on(0, 1, 60)};
		const Run r = both(st, s, 4);
		const Run base = both(st, plain, 4);
		expect(ratio_at(r.left, base.left, 0)).to_be_greater_than(0.95f);
	});

	it("opens a layer-wide envelope on the first note and releases it on the last, legato or not", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		for (const bool legato : {false, true}) {
			auto st = with_cables({{.source = matrix::Source::Env2, .target = static_cast<uint16_t>(kLevelParam), .slot = 1}});
			st.layers[0].envelopes[1] = {.scope = deluge::plugin::ModScope::Layer, .legato = legato};
			Script s;
			s[0] = {own(kEnvParam + 4, 2.f), own(kDepthParam + 1, 1.f), own(kEnvParam + 5, 0.005f),
			        own(kEnvParam + 7, 0.05f), own(kEnvParam + 8, 0.3f), own(kEnvParam + 9, 0.02f), note_on(0, 1, 60)};
			s[40] = {note_on(0, 2, 64)};
			s[50] = {note_off(0, 1)};
			s[70] = {note_off(0, 2)};
			Script plain = s;
			plain[0] = {own(kEnvParam + 4, 2.f), note_on(0, 1, 60)};
			const Run r = both(st, s, 95);
			const Run base = both(st, plain, 95);
			expect(r.paths_differ).to_equal(std::size_t{0});
			expect(std::abs(ratio_at(r.left, base.left, 38) - 0.3f)).to_be_less_than(0.02f);
			// A second note restarts it, unless legato
			const float after_b = ratio_at(r.left, base.left, 41);
			if (legato) {
				expect(std::abs(after_b - 0.3f)).to_be_less_than(0.02f);
			}
			else {
				expect(after_b).to_be_greater_than(0.5f);
			}
			expect(std::abs(ratio_at(r.left, base.left, 65) - 0.3f)).to_be_less_than(0.02f); // B still held
			expect(ratio_at(r.left, base.left, 90)).to_be_less_than(0.02f);                 // both released
		}
	});

	it("keeps an envelope running through a new state that keeps its pool", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		const auto st =
		    with_cables({{.source = matrix::Source::Env2, .target = static_cast<uint16_t>(kGainParam), .slot = 1}});
		Script s;
		s[0] = {own(kDepthParam + 1, 1.f), own(kEnvParam + 5, 0.02f), own(kEnvParam + 7, 0.1f), own(kEnvParam + 8, 0.2f),
		        note_on(0, 1, 60)};
		DirectRig plain{st};
		DirectRig edited{st};
		const Run a = run(plain, s, 30);
		Run b = run(edited, s, 10);
		expect(edited.inst.set_state(st)).to_equal(true);
		const Run rest = run(edited, {}, 20);
		b.left.insert(b.left.end(), rest.left.begin(), rest.left.end());
		expect(differing(b, a.left)).to_equal(std::size_t{0});
	});

	it("moves a held note's sustain when the knob turns", _ {
		Script held;
		held[0] = {own(kEnvParam + 2, 0.01f), note_on(0, 1, 60)}; // a short decay: in its sustain by block 20
		Script turned = held;
		turned[20] = {own(kEnvParam + 3, 0.2f)};
		const Run plain = both(state_of(routed_sound()), held, 40);
		const Run lower = both(state_of(routed_sound()), turned, 40);
		expect(lower.paths_differ).to_equal(std::size_t{0});
		std::size_t differ_before = 0;
		for (std::size_t i = 0; i < 20 * kBlock; ++i) {
			differ_before += lower.left[i] != plain.left[i] ? 1 : 0;
		}
		expect(differ_before).to_equal(std::size_t{0});
		// The held note's sustain moves to 0.2 of 1
		expect(ratio_at(lower.left, plain.left, 38)).to_be_within(0.02f).of(0.2f);
	});

	it("lets velocity lengthen a note's attack from its start", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		const auto st = with_cables({{.source = matrix::Source::Velocity, .target = static_cast<uint16_t>(kEnvParam), .slot = 1}});
		const auto peak_block = [&](float velocity) {
			Script s;
			s[0] = {own(kDepthParam + 1, 0.1f), note_on(0, 1, 60, velocity)};
			const Run r = both(st, s, 60);
			float top = 0.f;
			for (std::size_t b = 0; b < 60; ++b) {
				top = std::max(top, peak(r.left, b * kBlock, (b + 1) * kBlock));
			}
			for (std::size_t b = 0; b < 60; ++b) {
				if (peak(r.left, b * kBlock, (b + 1) * kBlock) >= 0.9f * top) {
					return b;
				}
			}
			return std::size_t{60};
		};
		expect(peak_block(1.f)).to_be_greater_than(peak_block(0.1f) + 2);
	});

	it("falls back to the block for a shaped ENV 1 cable, its note ending as the envelope rests", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		Direct::State shaped = state_of(routed_sound());
		shaped.layers[0].cables[1].curve = 0.001f; // all but straight: no longer the pool's to apply
		Script s;
		s[0] = {note_on(0, 1, 60)};
		s[20] = {note_off(0, 1)};
		const Run plain = both(state_of(routed_sound()), s, 100);
		const Run r = both(shaped, s, 100);
		expect(r.paths_differ).to_equal(std::size_t{0});
		// Past the attack, which a block cannot follow inside its first block
		const std::vector<float> late(r.left.begin() + (4 * kBlock), r.left.end());
		const std::vector<float> late_plain(plain.left.begin() + (4 * kBlock), plain.left.end());
		expect(relative_gap(late, late_plain, late.size())).to_be_less_than(0.03f);
		expect(differing(r, plain.left)).to_be_greater_than(std::size_t{0});
		expect(r.ends.size()).to_equal(std::size_t{1});
		const std::size_t ended = r.end_blocks.empty() ? 0 : r.end_blocks[0];
		expect(ended).to_be_less_than(std::size_t{20 + 4 + 69}); // its 0.1 s release is 69 blocks
		expect(ended).to_be_greater_than(std::size_t{20 + 30});
	});

	it("ends a note when the block-rate envelope on its gain rests, or at note-off with none", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		Direct::State env2 = state_of(routed_sound());
		env2.layers[0].cables[1] = {.source = matrix::Source::Env2, .target = static_cast<uint16_t>(kGainParam), .slot = 15};
		Direct::State none = state_of(routed_sound());
		none.layers[0].cable_count = 1;
		Script s;
		s[0] = {own(kEnvParam + 9, 0.05f), note_on(0, 1, 60)};
		s[10] = {note_off(0, 1)};
		const Run r = both(env2, s, 60);
		expect(r.paths_differ).to_equal(std::size_t{0});
		expect(r.ends.size()).to_equal(std::size_t{1});
		const std::size_t ended = r.end_blocks.empty() ? 0 : r.end_blocks[0];
		expect(ended).to_be_greater_than(std::size_t{10 + 30}); // 0.05 s is 34 blocks
		expect(ended).to_be_less_than(std::size_t{10 + 40});
		const Run n = both(none, s, 20);
		expect(n.ends.size()).to_equal(std::size_t{1});
		expect(n.end_blocks.empty() ? std::size_t{99} : n.end_blocks[0]).to_be_less_than(std::size_t{10 + 3});
		expect(peak(n.left, 2 * kBlock, 8 * kBlock)).to_be_greater_than(0.f);
	});

	it("keeps a layer-wide envelope running, at its params, through a new state that keeps its pool", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		auto st = with_cables({{.source = matrix::Source::Env2, .target = static_cast<uint16_t>(kLevelParam), .slot = 1}});
		st.layers[0].envelopes[1].scope = deluge::plugin::ModScope::Layer;
		Script s;
		s[0] = {own(kDepthParam + 1, 1.f), own(kEnvParam + 5, 0.02f), own(kEnvParam + 7, 0.05f), own(kEnvParam + 8, 0.4f),
		        note_on(0, 1, 60)};
		DirectRig plain{st};
		DirectRig edited{st};
		const Run a = run(plain, s, 60);
		Run b = run(edited, s, 30);
		expect(edited.inst.set_state(st)).to_equal(true); // in its sustain: kept there, not dropped for a block
		const Run rest = run(edited, {}, 30);
		b.left.insert(b.left.end(), rest.left.begin(), rest.left.end());
		expect(differing(b, a.left)).to_equal(std::size_t{0});
	});

	it("takes ENV 1's new kind into a held note from its stage: an AD has no sustain, so the note ends", _ {
		DirectRig rig{state_of(routed_sound())};
		Script s;
		s[0] = {own(kEnvParam + 2, 0.01f), note_on(0, 1, 60)};
		const Run before = run(rig, s, 20);
		expect(before.ends.size()).to_equal(std::size_t{0});
		Direct::State ad = state_of(routed_sound());
		ad.layers[0].envelopes[0].kind = deluge::instruments::modern::audio::matrix::EnvKind::Ad;
		expect(rig.inst.set_state(ad)).to_equal(true);
		const Run after = run(rig, {}, 10);
		expect(after.ends.size()).to_equal(std::size_t{1});
	});

	it("releases a note whose amp moves from a block envelope's hold to ENV 1's, after its note-off", _ {
		Direct::State shaped = state_of(routed_sound());
		shaped.layers[0].cables[1].curve = 0.001f; // ENV 1 per block: the amp holds, ignoring the gate-off
		DirectRig rig{shaped};
		Script s;
		s[0] = {own(kEnvParam + 4, 0.5f), note_on(0, 1, 60)};
		s[5] = {note_off(0, 1)};
		const Run before = run(rig, s, 6);
		expect(rig.inst.set_state(state_of(routed_sound()))).to_equal(true); // ENV 1 the pool's again, mid-release
		const Run after = run(rig, {}, 400);
		expect(before.ends.size() + after.ends.size()).to_equal(std::size_t{1}); // released in its new program, not stuck
	});

	it("ends a note with ENV 1's cable below depth 1 by a fade once ENV 1 rests, the block applying it", _ {
		Script s;
		s[0] = {own(kDepthParam + 15, 0.5f), own(kEnvParam + 4, 0.02f), note_on(0, 1, 60)};
		s[10] = {note_off(0, 1)};
		const Run r = both(state_of(routed_sound()), s, 40);
		expect(r.paths_differ).to_equal(std::size_t{0});
		expect(r.ends.size()).to_equal(std::size_t{1});
		const std::size_t ended = r.end_blocks.empty() ? 0 : r.end_blocks[0];
		expect(ended).to_be_greater_than(std::size_t{10 + 10}); // its 0.02 s release is 14 blocks
		expect(ended).to_be_less_than(std::size_t{10 + 20});
		// Half its gain does not follow the envelope: it holds there until ENV 1 rests, then fades out (the pool's fade),
		// never cut: its last sounding samples are near 0
		std::size_t last = 0;
		for (std::size_t i = 0; i < r.left.size(); ++i) {
			last = std::abs(r.left[i]) > 1e-6f ? i : last;
		}
		expect(last).to_be_greater_than(std::size_t{8});
		expect(peak(r.left, last - 8, last + 1)).to_be_less_than(0.05f);
		// Late in its release the block applies half the envelope: about half the sustained level is left
		// (over windows of blocks: one block is shorter than the waveform's cycle)
		expect(peak(r.left, 20 * kBlock, 24 * kBlock) / peak(r.left, 5 * kBlock, 9 * kBlock)).to_be_within(0.1f).of(0.5f);
	});

	it("runs four notes in one bank as each note alone, lane by lane", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		// Per-note modulation that differs by lane: velocity and a part LFO onto the cutoff, ENV 2 onto the gain
		const auto st = with_cables({{.source = matrix::Source::Velocity, .target = static_cast<uint16_t>(WarpParam::Cutoff), .slot = 1},
		                             {.source = matrix::Source::Lfo2, .target = static_cast<uint16_t>(WarpParam::Cutoff), .slot = 2},
		                             {.source = matrix::Source::Env2, .target = static_cast<uint16_t>(kGainParam), .slot = 3}});
		const auto setup = [](Script& s) {
			s[0] = {param(WarpParam::Cutoff, 600.f), own(kDepthParam + 1, 0.3f), own(kDepthParam + 2, 0.2f),
			        own(kDepthParam + 3, 1.f), own(kEnvParam + 5, 0.01f), own(kEnvParam + 8, 0.4f)};
		};
		const std::array<float, 4> velocities{0.3f, 0.55f, 0.8f, 1.f};
		Script together;
		setup(together);
		for (std::size_t k = 0; k < 4; ++k) {
			together[0].push_back(note_on(0, static_cast<plugin::NoteId>(k + 1), static_cast<int16_t>(60 + (3 * k)), velocities[k]));
		}
		together[20] = {note_off(0, 2)};
		const Run all = both(st, together, 40);
		std::vector<float> sum(all.left.size(), 0.f);
		for (std::size_t k = 0; k < 4; ++k) {
			Script alone;
			setup(alone);
			alone[0].push_back(note_on(0, static_cast<plugin::NoteId>(k + 1), static_cast<int16_t>(60 + (3 * k)), velocities[k]));
			if (k == 1) {
				alone[20] = {note_off(0, 2)};
			}
			const Run one = both(st, alone, 40);
			for (std::size_t i = 0; i < sum.size(); ++i) {
				sum[i] += one.left[i];
			}
		}
		expect(all.paths_differ).to_equal(std::size_t{0});
		expect(relative_gap(all.left, sum, sum.size())).to_be_less_than(1e-5f);
	});

	it("moves a part LFO through a held note, and restarts it when a new state changes its kind", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		const matrix::Cable lfo{.source = matrix::Source::Lfo2, .target = static_cast<uint16_t>(WarpParam::Cutoff), .slot = 1};
		const auto st = with_cables({lfo});
		const auto at_rate = [&](float hz) {
			Script s;
			s[0] = {param(WarpParam::Cutoff, 800.f), own(kDepthParam + 1, 0.3f), own(kLfoRateParam + 1, hz), note_on(0, 1, 60)};
			return run(*std::make_unique<DirectRig>(st), s, 30);
		};
		// Its rate matters only if it moves
		expect(relative_gap(at_rate(4.f).left, at_rate(0.05f).left, 30 * kBlock)).to_be_greater_than(1e-2f);
		// A new state with the same LFOs keeps it running; one whose LFO 2 starts elsewhere restarts it there
		Script s;
		s[0] = {param(WarpParam::Cutoff, 800.f), own(kDepthParam + 1, 0.3f), own(kLfoRateParam + 1, 4.f), note_on(0, 1, 60)};
		DirectRig plain{st};
		DirectRig same{st};
		DirectRig moved{st};
		const Run a = run(plain, s, 30);
		Run b = run(same, s, 10);
		Run c = run(moved, s, 10);
		expect(same.inst.set_state(st)).to_equal(true);
		auto shifted = kDefaultLfos;
		shifted[1].phase = 0.5f;
		expect(moved.inst.set_state(with_cables({lfo}, shifted))).to_equal(true);
		const Run b2 = run(same, {}, 20);
		const Run c2 = run(moved, {}, 20);
		b.left.insert(b.left.end(), b2.left.begin(), b2.left.end());
		c.left.insert(c.left.end(), c2.left.begin(), c2.left.end());
		expect(differing(b, a.left)).to_equal(std::size_t{0});
		expect(differing(c, a.left)).to_be_greater_than(std::size_t{0});
	});

	it("keeps a layer LFO running through a new state that keeps its pool", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		const auto st = with_cables({{.source = matrix::Source::Lfo1, .target = static_cast<uint16_t>(WarpParam::Cutoff), .slot = 1}});
		Script s;
		s[0] = {param(WarpParam::Cutoff, 800.f), own(kDepthParam + 1, 0.3f), own(kLfoRateParam, 0.7f), note_on(0, 1, 60)};
		DirectRig plain{st};
		DirectRig edited{st};
		const Run a = run(plain, s, 30);
		Run b = run(edited, s, 10);
		expect(edited.inst.set_state(st)).to_equal(true); // the same state again: the pool and its LFOs kept
		const Run rest = run(edited, {}, 20);
		b.left.insert(b.left.end(), rest.left.begin(), rest.left.end());
		expect(differing(b, a.left)).to_equal(std::size_t{0});
	});

	it("lets the host modulate a macro and a depth as it modulates any param", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		const auto st = with_cables({{.source = matrix::Source::Macro1, .target = static_cast<uint16_t>(WarpParam::Cutoff), .slot = 1}});
		Script set;
		set[0] = {param(WarpParam::Cutoff, 200.f), own(kDepthParam + 1, 0.5f), own(kMacroParam, 0.75f), note_on(0, 1, 60)};
		Script modulated;
		modulated[0] = {param(WarpParam::Cutoff, 200.f), own(kDepthParam + 1, 0.25f), own(kMacroParam, 0.25f),
		                {.offset = 0, .body = plugin::ParamMod{.id = plugin::ParamId{kMacroParam}, .amount = 0.5f}},
		                {.offset = 0, .body = plugin::ParamMod{.id = plugin::ParamId{kDepthParam + 1}, .amount = 0.25f}},
		                note_on(0, 1, 60)};
		const Run a = both(st, set, 6);
		const Run b = both(st, modulated, 6);
		expect(b.paths_differ).to_equal(std::size_t{0});
		expect(differing(b, a.left)).to_equal(std::size_t{0});
	});

	it("refuses a state with bad cables whether active or not, the state it had kept", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		Direct::State bad = state_of(routed_sound());
		bad.layers[0].cables[0] = {.source = matrix::Source::Velocity, .target = static_cast<uint16_t>(kLfoRateParam), .slot = 0};
		Direct idle;
		expect(idle.set_state(bad)).to_equal(false);
		expect(idle.state().layers[0].cables[0] == kVelocityCable).to_equal(true);
		DirectRig rig{state_of(routed_sound(), 5)};
		expect(rig.inst.set_state(bad)).to_equal(false);
		expect(rig.inst.state().layers[0].polyphony).to_equal(uint8_t{5});
	});

	it("adds the host's modulation to a param as a knob moved", _ {
		Script set;
		set[0] = {param(WarpParam::Cutoff, 1000.f), note_on(0, 1, 60)};
		Script modulated;
		modulated[0] = {param(WarpParam::Cutoff, 500.f),
		                {.offset = 0,
		                 .body = plugin::ParamMod{.id = plugin::ParamId{static_cast<uint32_t>(WarpParam::Cutoff)},
		                                          .amount = 500.f}},
		                note_on(0, 1, 60)};
		const Run a = both(state_of(routed_sound()), set, 6);
		const Run b = both(state_of(routed_sound()), modulated, 6);
		expect(b.paths_differ).to_equal(std::size_t{0});
		expect(differing(b, a.left)).to_equal(std::size_t{0});
		expect(peak(a.left, 0, a.left.size())).to_be_greater_than(0.f);
	});

	it("scales a cable by a depth cable, and spreads unison parts", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		const uint16_t transpose = static_cast<uint16_t>(WarpParam::Osc2Transpose);
		Direct::State::Layer layer;
		layer.engine = routed_sound();
		layer.cables[1] = {.source = matrix::Source::Velocity, .target = transpose, .slot = 1};
		layer.cables[2] = {.source = matrix::Source::Macro1, .to_depth = true, .target = 1, .slot = 2};
		layer.cables[3] = {.source = matrix::Source::Unison, .target = transpose, .slot = 3};
		layer.cable_count = 4;
		LayerRun<WarpRow> run;
		LayerMod mod; // a pool's allocation holds it
		run.layer_mod = &mod;
		expect(run.set_matrix<WarpRow>(layer)).to_equal(true);
		LayerValues values{};
		for (const auto& p : WarpRow::params()) {
			values.row[0][p.id.value] = p.default_value;
		}
		for (std::size_t k = 0; k < kLayerParamCount; ++k) {
			values.own[0][k] = deluge::instruments::modern::audio::layers::kLayerParams[k].default_value;
		}
		values.own[0][2 + 1] = 0.125f; // depth 2: velocity's
		values.own[0][2 + 2] = 0.25f;  // depth 3: the macro's onto depth 2
		values.own[0][2 + 3] = 0.125f; // depth 4: unison's
		const RowContext rc{.sample_rate = 44100.f, .max_block = kBlock};
		const auto transpose_of = [&](float macro, uint32_t unison_part, uint32_t unison_count) {
			values.own[0][18] = macro;
			const auto pass = run.layer_pass(kBlock, values, 0, rc, {}, 0, NoteMap{});
			PartModT<float> state{};
			std::array<float, deluge::instruments::modern::audio::matrix::kMaxDestinations> modulated{};
			const std::array<LaneInput, 1> lanes{{{.input = {.on = {.velocity = 1.f, .unison_part = unison_part,
			                                                        .unison_count = unison_count}},
			                                       .voice = 1}}};
			run.part_pass(pass, std::span<const LaneInput, 1>{lanes}, state, kBlock, rc, {}, modulated);
			for (std::size_t d = 0; d < run.row_count; ++d) {
				if (run.program.dests[d].id == transpose) {
					return modulated[d];
				}
			}
			return -999.f;
		};
		expect(transpose_of(0.f, 0, 1)).to_equal(12.f);          // 0.125 · 96
		expect(transpose_of(1.f, 0, 1)).to_equal(36.f);          // (0.125 + 0.25) · 96
		expect(transpose_of(0.f, 0, 3)).to_equal(12.f - 12.f);   // the first of three: unison −1
		expect(transpose_of(0.f, 1, 3)).to_equal(12.f);          // the middle: 0
		expect(transpose_of(0.f, 2, 3)).to_equal(12.f + 12.f);   // the last: +1
	});

	it("gives a new layer velocity and ENV 1 onto its gain, four per-note ADSRs and Deluge-like LFOs", _ {
		const Direct::State st;
		expect(st.layers[0].cable_count).to_equal(uint8_t{2});
		expect(st.layers[0].cables[0] == kVelocityCable).to_equal(true);
		expect(st.layers[0].cables[1] == kEnvelopeCable).to_equal(true);
		expect(st.layers[0].envelopes == kDefaultEnvelopes).to_equal(true);
		expect(deluge::instruments::modern::audio::layers::kLayerParams[2 + 15].default_value).to_equal(1.f); // depth slot 16, ENV 1's
		expect(st.layers[0].lfos == kDefaultLfos).to_equal(true);
		expect(static_cast<int>(st.layers[0].lfos[0].scope)).to_equal(static_cast<int>(deluge::plugin::ModScope::Layer));
		expect(static_cast<int>(st.layers[0].lfos[1].scope)).to_equal(static_cast<int>(deluge::plugin::ModScope::Part));
		expect(deluge::instruments::modern::audio::layers::kLayerParams[2].default_value).to_equal(1.f); // depth slot 1, the velocity cable's
	});

	it("round-trips a layer's cables and LFOs by name", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		Direct::State st = state_of(routed_sound());
		const uint16_t cutoff = static_cast<uint16_t>(WarpParam::Cutoff);
		st.layers[0].cables[1] = {.source = matrix::Source::Lfo1, .target = cutoff, .slot = 2,
		                          .polarity = matrix::Polarity::Unipolar, .invert = true, .curve = 0.5f};
		st.layers[0].cables[2] = {.source = matrix::Source::Macro1, .to_depth = true, .target = 2, .slot = 3};
		st.layers[0].cable_count = 3;
		st.layers[0].lfos[0] = {.scope = deluge::plugin::ModScope::Layer, .sync = matrix::LfoSync::D8,
		                        .feel = matrix::LfoFeel::Triplet, .shape = matrix::LfoShape::Warbler, .phase = 0.25f};
		const auto value = Direct::encode(st, {});
		Direct::State back;
		back.layers[0].cable_count = 0;
		expect(Direct::decode(value, back, {}).has_value()).to_equal(true);
		expect(back.layers[0].cable_count).to_equal(uint8_t{3});
		for (std::size_t c = 0; c < 3; ++c) {
			expect(back.layers[0].cables[c] == st.layers[0].cables[c]).to_equal(true);
		}
		expect(back.layers[0].lfos == st.layers[0].lfos).to_equal(true);
		expect(deluge::serialization::first_difference(Direct::encode(back, {}), value)).to_equal(std::string{});
	});

	it("round-trips a layer's envelopes by name, and refuses a kind it does not know", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		Direct::State st = state_of(routed_sound());
		const matrix::EnvSettings want{.kind = matrix::EnvKind::Ahd,
		                           .scope = deluge::plugin::ModScope::Layer,
		                           .attack_curve = 2.f,
		                           .decay_curve = 6.f,
		                           .release_curve = 7.f,
		                           .retrigger = matrix::EnvRetrigger::FromZero,
		                           .legato = true};
		st.layers[0].envelopes[2] = want;
		const auto value = Direct::encode(st, {});
		Direct::State back;
		expect(Direct::decode(value, back, {}).has_value()).to_equal(true);
		expect(back.layers[0].envelopes == st.layers[0].envelopes).to_equal(true);
		expect(deluge::serialization::first_difference(Direct::encode(back, {}), value)).to_equal(std::string{});
		using deluge::serialization::Value;
		auto bad = Value::make_array();
		auto e = Value::make_map();
		e.set("kind", Value::make_text(std::string{"adsrr"}));
		bad.append(std::move(e));
		Direct::State::Layer layer;
		expect(deluge::instruments::modern::codec::decode_envelopes(bad, layer)).to_equal(false);
		expect(layer.envelopes == kDefaultEnvelopes).to_equal(true);
	});

	it("publishes each envelope's five params", _ {
		const auto inst = std::make_unique<Direct>();
		const auto params = inst->params();
		std::size_t found = 0;
		for (const auto& p : params) {
			if (p.id.value >= kEnvParam && p.id.value < kEnvParam + 20) {
				++found;
			}
			if (p.id.value == kEnvParam) {
				expect(p.name).to_equal(std::string_view{"env1Attack"});
				expect(static_cast<int>(p.space)).to_equal(static_cast<int>(deluge::plugin::ModSpace::Log));
			}
			if (p.id.value == kEnvParam + 19) {
				expect(p.name).to_equal(std::string_view{"env4Release"});
				expect(p.default_value).to_equal(0.1f);
			}
			if (p.id.value == kEnvParam + 8) {
				expect(p.name).to_equal(std::string_view{"env2Sustain"});
				expect(static_cast<int>(p.space)).to_equal(static_cast<int>(deluge::plugin::ModSpace::Level));
			}
		}
		expect(found).to_equal(std::size_t{20});
	});

	it("refuses cables it cannot name or the matrix refuses", _ {
		namespace matrix = deluge::instruments::modern::audio::matrix;
		using deluge::serialization::Value;
		const auto cable = [](std::string_view source, std::string_view target, std::string_view slot) {
			auto v = Value::make_map();
			v.set("source", Value::make_text(std::string{source}));
			v.set("target", Value::make_text(std::string{target}));
			v.set("slot", Value::make_text(std::string{slot}));
			return v;
		};
		const auto takes = [&](std::vector<Value> cables) {
			auto list = Value::make_array();
			for (auto& c : cables) {
				list.append(std::move(c));
			}
			Direct::State::Layer layer;
			layer.engine = routed_sound();
			if (!deluge::instruments::modern::codec::decode_cables<WarpRow>(list, layer)) {
				return false;
			}
			matrix::Program program;
			return deluge::instruments::modern::audio::layers::compile_layer<WarpRow>(layer, program) == matrix::CompileError::None;
		};
		expect(takes({cable("lfo1", "cutoff", "depth1")})).to_equal(true);
		expect(takes({cable("env3", "env1Decay", "depth1")})).to_equal(true);
		expect(takes({cable("env1", "lfo1Rate", "depth1")})).to_equal(false); // a per-note envelope on a layer rate
		expect(takes({cable("nope", "cutoff", "depth1")})).to_equal(false);
		expect(takes({cable("lfo1", "nope", "depth1")})).to_equal(false);
		expect(takes({cable("lfo1", "cutoff", "depth17")})).to_equal(false);
		expect(takes({cable("lfo1", "cutoff", "depth1"), cable("macro1", "depth1", "depth2"),
		              cable("macro2", "depth2", "depth3")}))
		    .to_equal(false); // a depth cable on a depth cable
		expect(takes({cable("velocity", "lfo1Rate", "depth1")})).to_equal(false); // the note's source on a layer rate
		expect(takes({cable("lfo2", "lfo1Rate", "depth1")})).to_equal(false);     // a part LFO on a layer rate
		expect(takes({cable("macro1", "lfo1Rate", "depth1")})).to_equal(true);
		expect(takes({cable("velocity", "lfo2Rate", "depth1")})).to_equal(true); // LFO 2 is a part LFO
		expect(takes({cable("macro1", "attack", "depth1")})).to_equal(false);    // the envelope: no modulation
		expect(takes({cable("velocity", "gain", "depth1")})).to_equal(true);
		// A whole state with a bad cable is refused
		Direct::State st = state_of(routed_sound());
		st.layers[0].cables[0] = {.source = matrix::Source::Velocity, .target = static_cast<uint16_t>(kLfoRateParam), .slot = 0};
		Direct::State back;
		expect(Direct::decode(Direct::encode(st, {}), back, {}).has_value()).to_equal(false);
	});

	it("publishes each layer's own params with their spaces and scopes", _ {
		const auto inst = std::make_unique<Direct>();
		const auto params = inst->params();
		std::size_t found = 0;
		for (const auto& p : params) {
			if (p.id.value >= kLevelParam && p.id.value < kLevelParam + kLayerParamCount) {
				++found;
			}
			if (p.id.value == kLevelParam) {
				expect(static_cast<int>(p.space)).to_equal(static_cast<int>(deluge::plugin::ModSpace::Scale));
			}
			if (p.id.value == kDepthParam + 15) {
				expect(p.name).to_equal(std::string_view{"depth16"});
				expect(static_cast<int>(p.scope)).to_equal(static_cast<int>(deluge::plugin::ModScope::Layer));
			}
			if (p.id.value == kLfoRateParam + 1) {
				expect(p.default_value).to_equal(5.f);
				expect(static_cast<int>(p.space)).to_equal(static_cast<int>(deluge::plugin::ModSpace::Log));
			}
		}
		expect(found).to_equal(kLayerParamCount);
		expect(inst->value(deluge::plugin::ParamId{kMacroParam + 2})).to_equal(0.f);
		expect(inst->value(deluge::plugin::ParamId{kDepthParam})).to_equal(1.f);
	});
});
// clang-format on

CPPSPEC_SPEC(modern_instrument)
