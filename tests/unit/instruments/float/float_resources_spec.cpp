// The float instrument's wavetables: leased by path, silent until the host's view is ready, held as long as the
// generation that leased them, and released when it is freed.

#include "instruments/float/codec.h"
#include "instruments/float/engine_row.h"
#include "instruments/float/float_instrument.h"
#include "instruments/float/generation.h"
#include "instruments/float/rows/warp_row.h"
#include "instruments/float/rows/wfm_row.h"
import deluge.instruments.modern.state;
#include "plugin/events.h"
#include "plugin/instrument.h"
#include "serialization/value.h"
import deluge.instruments.modern.audio.pool;

#include "test_host.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "fp_wavetable_tables.h"

#include <cppspec.hpp>
import deluge.dsp.fp.wavetable;
import deluge.dsp.fp.warp;

namespace {

using namespace spec_float;
namespace sfp = deluge::instruments::modern::audio::pool;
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

	it("asks for a built-in at its read rate", _ {
		Direct::State s = table_state("builtin:vowels");
		auto& sound = std::get<sfp::WarpSound>(s.layers[0].engine);
		sound.osc[0].slots[0] = sfp::WarpSlotSound{.mode = warp::Mode::FM_PHASE, .modulator = sfp::Modulator::OtherOsc};
		DirectRig rig{s};
		expect(rig.host.leases.size()).to_equal(std::size_t{1});
		expect(rig.host.leases.begin()->second).to_equal(std::string{"builtin:vowels@88200"});
		expect(static_cast<int>(rig.host.kinds.begin()->second))
		    .to_equal(static_cast<int>(plugin::ResourceKind::FloatWavetable));
	});

	it("forms a lease path in a fixed buffer, without the heap", _ {
		using deluge::instruments::fp::detail::lease_path;
		static_assert(std::is_trivially_copyable_v<decltype(lease_path("", 0))>);
		expect(std::string{lease_path("builtin:harmonic-scan", 88200).view()})
		    .to_equal(std::string{"builtin:harmonic-scan@88200"});
		expect(std::string{lease_path("WT/A.wav", 88200).view()}).to_equal(std::string{"WT/A.wav"});
		const std::string longest(deluge::instruments::modern::state::kPathLength - 1, 'x');
		expect(std::string{lease_path("builtin:" + longest, 4294967295U).view()})
		    .to_equal("builtin:" + longest + "@4294967295");
	});

	it("asks for a rotating table for WAVETABLE_2D, and a file without a rate", _ {
		Direct::State s = table_state("WT/A.wav");
		std::get<sfp::WarpSound>(s.layers[0].engine).osc[0].shape = warp::Shape::WAVETABLE_2D;
		DirectRig rig{s};
		expect(rig.host.leases.begin()->second).to_equal(std::string{"WT/A.wav"});
		expect(static_cast<int>(rig.host.kinds.begin()->second))
		    .to_equal(static_cast<int>(plugin::ResourceKind::FloatWavetable2D));
	});

	it("re-leases with the new kind when a shape moves between flat and rotating", _ {
		DirectRig rig{table_state("WT/A.wav")};
		Direct::State rotating = table_state("WT/A.wav");
		std::get<sfp::WarpSound>(rotating.layers[0].engine).osc[0].shape = warp::Shape::WAVETABLE_2D;
		expect(rig.inst.set_state(rotating)).to_equal(true);
		std::ignore = run(rig, {}, 1);
		expect(rig.inst.set_state(rotating)).to_equal(true); // frees the flat generation
		std::size_t rotating_requests = 0;
		for (const auto& [lease, kind] : rig.host.kinds) {
			rotating_requests += kind == plugin::ResourceKind::FloatWavetable2D ? 1 : 0;
		}
		expect(rotating_requests).to_be_greater_than(std::size_t{0});
		expect(rig.host.released.size()).to_be_greater_than(std::size_t{0});
		expect(rig.host.released[0]).to_equal(std::string{"WT/A.wav"});
	});

	it("gives a new warp layer built-in table paths, leased only while a shape reads one", _ {
		const Direct::State s{};
		expect(std::string{s.layers[0].wavetables[0].view()}).to_equal(std::string{"builtin:sine-saw"});
		expect(std::string{s.layers[0].wavetables[1].view()}).to_equal(std::string{"builtin:sine-saw"});
		DirectRig rig{s};
		expect(rig.host.leases.size()).to_equal(std::size_t{0});
	});

	it("gives a new Wavetable FM layer its six built-ins", _ {
		using Wfm = deluge::instruments::modern::state::State<WarpRow, WfmRow>;
		const Wfm::Layer layer = deluge::instruments::modern::state::layer_for<WfmRow, WarpRow, WfmRow>();
		const std::array<std::string_view, 6> want{"builtin:sine-saw", "builtin:harmonic-scan", "builtin:vowels",
		                                           "builtin:drawbars", "builtin:sine-saw",      "builtin:harmonic-scan"};
		for (std::size_t k = 0; k < want.size(); ++k) {
			expect(std::string{layer.wavetables[k].view()}).to_equal(std::string{want[k]});
		}
		expect(std::holds_alternative<sfp::WfmSound>(layer.engine)).to_equal(true);
	});

	it("gives a layer that changes row the new row's built-ins, unless the value names its tables", _ {
		using Wfm = deluge::instruments::modern::state::State<WarpRow, WfmRow>;
		Wfm::Layer layer; // a new warp layer: warp's defaults
		auto v = deluge::serialization::Value::make_map();
		v.set("engine", deluge::serialization::Value::make_text("wfm"));
		expect(deluge::instruments::fp::decode_layer<WarpRow, WfmRow>(v, layer)).to_equal(true);
		const Wfm::Layer want = deluge::instruments::modern::state::layer_for<WfmRow, WarpRow, WfmRow>();
		for (std::size_t k = 0; k < deluge::instruments::modern::state::kMaxRowTables; ++k) {
			expect(std::string{layer.wavetables[k].view()}).to_equal(std::string{want.wavetables[k].view()});
		}
		Wfm::Layer named;
		auto tables = deluge::serialization::Value::make_array();
		tables.append(deluge::serialization::Value::make_text("WT/A.wav"));
		v.set("wavetables", std::move(tables));
		expect(deluge::instruments::fp::decode_layer<WarpRow, WfmRow>(v, named)).to_equal(true);
		expect(std::string{named.wavetables[0].view()}).to_equal(std::string{"WT/A.wav"});
		expect(named.wavetables[2].empty()).to_equal(true);
	});

	it("reads a saved empty path back empty", _ {
		Direct::State saved{};
		saved.layers[0].wavetables[0].set("");
		saved.layers[0].wavetables[1].set("");
		const auto value = Direct::encode(saved, {});
		Direct::State back{};
		expect(Direct::decode(value, back, {}).has_value()).to_equal(true);
		expect(back.layers[0].wavetables[0].empty()).to_equal(true);
		expect(back.layers[0].wavetables[1].empty()).to_equal(true);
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
