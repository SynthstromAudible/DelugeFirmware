// The float instrument's wavetables: leased by path, silent until the host's view is ready, held as long as the
// generation that leased them, and released when it is freed.

#include "instruments/float/float_instrument.h"
#include "instruments/float/rows/warp_row.h"
#include "synth/pool/owned_pool.h"

#include "test_host.h"

#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "float_wavetable_tables.h"

namespace {

using namespace spec_float;
namespace sfp = deluge::synth::fp;
namespace warp = deluge::dsp::fp::warp;

[[nodiscard]] const deluge::dsp::fp::wavetable::View* table64() {
	static const wavetable_tables::Table t = wavetable_tables::synthetic(64, 41U);
	return &t.view;
}

/// Osc 1 the flat wavetable shape on @p path; osc 2 silent (its level param stays 0).
[[nodiscard]] Direct::State table_state(std::string_view path) {
	Direct::State s;
	sfp::WarpSound sound;
	sound.osc[0].shape = warp::Shape::WAVETABLE;
	s.layers[0].engine = sound;
	s.layers[0].wavetables[0].set(path);
	return s;
}

[[nodiscard]] plugin::Event note_on(plugin::NoteId id, int16_t key) {
	return {.offset = 0, .body = plugin::NoteOn{.note_id = id, .key = key}};
}

[[nodiscard]] std::vector<float> defaults() {
	std::vector<float> v;
	for (const auto& p : WarpRow::params()) {
		v.push_back(p.default_value);
	}
	return v;
}

/// The run a bare pool gives: the note from block 0, the table from block @p from.
[[nodiscard]] std::vector<float> bare(std::size_t blocks, std::size_t from) {
	WarpRow::prepare();
	const RowContext rc{.sample_rate = 44100.f, .max_block = kBlock};
	const auto values = defaults();
	sfp::WarpSound sound;
	sound.osc[0].shape = warp::Shape::WAVETABLE;
	sfp::OwnedPool<WarpRow::Chain, 8, kBlock> pool{WarpRow::costs_for(sound)};
	WarpRow::Shared shared = WarpRow::shared_for(sound, values, rc);
	pool.set_shared(shared);
	pool.set_settings(WarpRow::settings_for(sound, default_amp(), rc));
	std::ignore = pool.note_on({.note = 60.f, .velocity = 1.f}, 1);
	std::vector<float> out(blocks * kBlock, 0.f);
	for (std::size_t b = 0; b < blocks; ++b) {
		if (b == from) {
			sound.osc[0].table = table64();
			shared = WarpRow::shared_for(sound, values, rc);
			pool.set_shared(shared);
		}
		pool.render(kBlock, [&](const auto& part, auto& blocks_) {
			const PartInput input{.on = part.on};
			WarpRow::controls<float>(shared, values, std::span<const PartInput, 1>{&input, 1}, rc, blocks_);
		});
		pool.for_each_part([&](std::size_t slot, const auto& /*part*/) {
			for (std::size_t i = 0; i < kBlock; ++i) {
				out[(b * kBlock) + i] = pool.output(slot, i);
			}
		});
	}
	return out;
}

} // namespace

// clang-format off
describe float_resources("the float instrument's wavetables", ${
	it("plays silence until its table is ready, then the table, directly and through CLAP", _ {
		const std::vector<float> want = bare(6, 3);
		DirectRig direct{table_state("WT/A.wav")};
		ClapRig clap{table_state("WT/A.wav")};
		Script s;
		s[0] = {note_on(1, 60)};
		const Run d0 = run(direct, s, 3);
		const Run c0 = run(clap, s, 3);
		expect(peak(d0.left, 0, d0.left.size())).to_equal(0.f);
		expect(peak(c0.left, 0, c0.left.size())).to_equal(0.f);
		direct.host.tables["WT/A.wav"] = table64();
		clap.host.tables["WT/A.wav"] = table64();
		const Run d1 = run(direct, {}, 3);
		const Run c1 = run(clap, {}, 3);
		std::size_t differ = 0;
		for (std::size_t i = 0; i < d1.left.size(); ++i) {
			const float w = want[(3 * kBlock) + i];
			differ += (d1.left[i] != w || c1.left[i] != w) ? 1 : 0;
		}
		expect(differ).to_equal(std::size_t{0});
		expect(peak(d1.left, 0, d1.left.size())).to_be_greater_than(0.f);
	});

	it("keeps a lease until its generation is freed", _ {
		DirectRig rig{table_state("WT/A.wav")};
		expect(rig.inst.set_state(table_state("WT/B.wav"))).to_equal(true);
		std::ignore = run(rig, {}, 1);
		expect(rig.host.released.size()).to_equal(std::size_t{0}); // the old generation retired, not yet freed
		expect(rig.inst.set_state(table_state("WT/B.wav"))).to_equal(true);
		expect(rig.host.released.size()).to_equal(std::size_t{1});
		expect(rig.host.released[0]).to_equal(std::string{"WT/A.wav"});
	});

	it("releases every lease when deactivated", _ {
		DirectRig rig{table_state("WT/A.wav")};
		expect(rig.host.leases.size()).to_equal(std::size_t{1});
		rig.inst.deactivate();
		expect(rig.host.leases.size()).to_equal(std::size_t{0});
	});
});
// clang-format on

CPPSPEC_SPEC(float_resources)
