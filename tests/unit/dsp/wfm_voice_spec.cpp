/*
 * Copyright © 2026 Synthstrom Audible Limited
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

// WfmStage against the scalar reference: every lane of every bank width, every schedule, bit for bit; chunks as a whole
// block; the rate; parked lanes silent; feedback bounded; a missing table silent; release into every envelope.

#include "dsp/fp/osc/saw_bands.h"
#include "dsp/fp/warp/warp_osc.h"
#include "synth/pool/wfm_topology.h"
#include "synth/pool/wfm_voice.h"

#include "wfm_reference.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <utility>
#include <vector>

#include "fp_wavetable_tables.h"

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.vector;
import deluge.dsp.drivers;

using namespace deluge::synth::fp;
using deluge::dsp::f32;
using deluge::dsp::Pack;
namespace dfp = deluge::dsp::fp;

namespace {

constexpr std::size_t kBlock = 128;

const wavetable_tables::Table& table64() {
	static const wavetable_tables::Table t = wavetable_tables::synthetic(64, 7U);
	return t;
}

/// One part's controls: operator k at note frequency · ratio[k] (cycles a sample), the depths given.
struct Part {
	f32 note = 220.f / 48000.f;
	std::array<f32, kWfmOps> ratio{1.f, 2.f, 3.f, 0.5f, 1.5f, 5.f};
	std::array<f32, kWfmOps> position{0.1f, 0.3f, 0.5f, 0.7f, 0.9f, 0.2f};
	std::array<f32, kWfmOps> out{1.f, 0.3f, 0.2f, 0.1f, 0.25f, 0.15f};
	std::array<f32, kWfmOps> mod{0.6f, 0.8f, 0.5f, 0.9f, 0.4f, 0.7f};
	f32 attack = 40.f; ///< Samples.
	f32 decay = 2000.f;
	f32 sustain = 0.6f;
	f32 release = 3000.f;
	std::array<std::array<f32, kWfmOps>, kWfmOps> phase_depth{};
	std::array<std::array<f32, kWfmOps>, kWfmOps> position_depth{};
};

/// Part @p p with its depths at @p scale, lane variety from @p l.
[[nodiscard]] Part part_for(std::size_t l, f32 scale = 1.f) {
	Part p;
	p.note = (110.f * static_cast<f32>(l + 1) * 1.37f) / 48000.f;
	for (std::size_t j = 0; j < kWfmOps; ++j) {
		for (std::size_t i = 0; i < kWfmOps; ++i) {
			p.phase_depth[j][i] = scale * (0.3f + (0.1f * static_cast<f32>((i + j + l) % 5)));
			p.position_depth[j][i] = scale * (-0.5f + (0.2f * static_cast<f32>((i * 3 + j + l) % 6)));
		}
	}
	p.attack = 20.f + (30.f * static_cast<f32>(l));
	return p;
}

template <class V>
[[nodiscard]] WfmPartControlsT<V> controls_of(std::span<const Part> parts) {
	WfmPartControlsT<V> c;
	for (std::size_t l = 0; l < parts.size(); ++l) {
		const Part& p = parts[l];
		for (std::size_t k = 0; k < kWfmOps; ++k) {
			deluge::dsp::put_lane(c.op[k].frequency, l, p.note * p.ratio[k]);
			deluge::dsp::put_lane(c.op[k].position, l, p.position[k]);
			deluge::dsp::put_lane(c.op[k].out, l, p.out[k]);
			deluge::dsp::put_lane(c.op[k].mod, l, p.mod[k]);
			deluge::dsp::put_lane(c.op[k].attack, l, p.attack);
			deluge::dsp::put_lane(c.op[k].decay, l, p.decay);
			deluge::dsp::put_lane(c.op[k].sustain, l, p.sustain);
			deluge::dsp::put_lane(c.op[k].release, l, p.release);
			for (std::size_t i = 0; i < kWfmOps; ++i) {
				deluge::dsp::put_lane(c.phase_depth[k][i], l, p.phase_depth[k][i]);
				deluge::dsp::put_lane(c.position_depth[k][i], l, p.position_depth[k][i]);
			}
		}
	}
	return c;
}

/// A sound: the operators @p on, the ones in @p tables WAVETABLE on table64, the cells given.
[[nodiscard]] WfmSound sound_of(std::initializer_list<int> on, std::initializer_list<int> tables,
                                std::initializer_list<std::array<int, 2>> phase,
                                std::initializer_list<std::array<int, 2>> position) {
	WfmSound s;
	s.ops = {};
	s.phase_cells = {};
	for (const int k : on) {
		s.ops[static_cast<std::size_t>(k)].on = true;
	}
	for (const int k : tables) {
		s.ops[static_cast<std::size_t>(k)].shape = WfmShape::Wavetable;
		s.ops[static_cast<std::size_t>(k)].table = &table64().view;
	}
	for (const auto& c : phase) {
		s.phase_cells[static_cast<std::size_t>(c[0])][static_cast<std::size_t>(c[1])] = true;
	}
	for (const auto& c : position) {
		s.position_cells[static_cast<std::size_t>(c[0])][static_cast<std::size_t>(c[1])] = true;
	}
	return s;
}

/// The stage's render of @p blocks blocks of @p n samples for @p parts, lanes of V, and each lane's envelopes over the
/// render (per render sample), as the stage glides them.
template <class V>
struct StageRun {
	std::vector<std::vector<f32>> out;                      ///< Per lane.
	std::vector<std::array<std::vector<f32>, kWfmOps>> env; ///< Per lane, per operator, per render sample.
};

template <class V>
[[nodiscard]] StageRun<V> run_stage(const WfmSound& sound, std::span<const Part> parts, std::size_t blocks,
                                    std::size_t n = kBlock, Schedule schedule = Schedule::Split,
                                    std::size_t release_block = SIZE_MAX) {
	constexpr std::size_t kN = deluge::dsp::kLanesOf<V>;
	const WfmStage::Shared shared = wfm_shared_for(sound, schedule);
	const std::size_t rate = std::to_underlying(shared.rate);
	const WfmStage::BlockT<V> block = WfmStage::block<V>(shared, controls_of<V>(parts));
	WfmStage::StateT<V> state{};
	StageRun<V> r;
	r.out.assign(kN, {});
	r.env.assign(kN, {});
	std::vector<V> io(n);
	for (std::size_t b = 0; b < blocks; ++b) {
		if (b == release_block) {
			if constexpr (kN == 1) {
				WfmStage::release(shared, {}, state, 0);
			}
			else {
				for (std::size_t l = 0; l < kN; ++l) {
					WfmStage::StateT<f32> one = deluge::dsp::get_lane<WfmStage::StateT<f32>>(state, l);
					WfmStage::release(shared, {}, one, 0);
					deluge::dsp::set_lane(state, l, one);
				}
			}
		}
		WfmStage::StateT<V> peek = state;
		const WfmStage::Glide<V> glide = WfmStage::envelopes(shared, block, peek, static_cast<uint32_t>(n));
		for (std::size_t l = 0; l < kN; ++l) {
			for (std::size_t k = 0; k < kWfmOps; ++k) {
				for (std::size_t i = 0; i < n * rate; ++i) {
					r.env[l][k].push_back(
					    deluge::dsp::lane_of(wfm::env_at(glide.from[k], glide.step[k], static_cast<f32>(i)), l));
				}
			}
		}
		WfmStage::render_block<V>(shared, {}, block, state, std::span<V>{io});
		for (std::size_t l = 0; l < kN; ++l) {
			for (const V& x : io) {
				r.out[l].push_back(deluge::dsp::lane_of(x, l));
			}
		}
	}
	return r;
}

/// The reference voice for lane @p l of @p parts' block under @p sound, its envelopes @p env.
template <class V>
[[nodiscard]] wfm_test::RefVoice reference_voice(const WfmSound& sound, std::span<const Part> parts, std::size_t l,
                                                 const std::array<std::vector<f32>, kWfmOps>& env) {
	const WfmStage::Shared shared = wfm_shared_for(sound);
	const WfmStage::BlockT<V> block = WfmStage::block<V>(shared, controls_of<V>(parts));
	wfm_test::RefVoice v;
	v.phase_cells = sound.phase_cells;
	v.position_cells = sound.position_cells;
	for (std::size_t k = 0; k < kWfmOps; ++k) {
		const auto& b = block.op[k];
		v.ops[k] = wfm_test::RefOp{.on = sound.ops[k].on,
		                           .sine = sound.ops[k].shape == WfmShape::Sine,
		                           .table = sound.ops[k].table,
		                           .band = deluge::dsp::lane_of(b.band_index, l),
		                           .inc = deluge::dsp::lane_of(b.inc, l),
		                           .position = deluge::dsp::lane_of(b.position, l),
		                           .out = deluge::dsp::lane_of(b.out, l),
		                           .mod = deluge::dsp::lane_of(b.mod, l),
		                           .env = env[k]};
		for (std::size_t i = 0; i < kWfmOps; ++i) {
			v.phase_depth[k][i] = deluge::dsp::lane_of(block.phase_depth[k][i], l);
			v.position_depth[k][i] = deluge::dsp::lane_of(block.position_depth[k][i], l);
		}
	}
	return v;
}

/// How many samples of each lane of the stage's render of @p sound differ from the reference's, bit for bit.
template <class V>
[[nodiscard]] std::size_t differing(const WfmSound& sound, std::size_t blocks = 4, Schedule schedule = Schedule::Split,
                                    std::size_t n = kBlock, f32 scale = 1.f) {
	constexpr std::size_t kN = deluge::dsp::kLanesOf<V>;
	std::array<Part, kN> parts{};
	for (std::size_t l = 0; l < kN; ++l) {
		parts[l] = part_for(l, scale);
	}
	const StageRun<V> run = run_stage<V>(sound, parts, blocks, n, schedule);
	const bool x2 = wfm_shared_for(sound).rate == dfp::warp::Rate::X2;
	std::size_t differ = 0;
	for (std::size_t l = 0; l < kN; ++l) {
		const wfm_test::RefVoice v = reference_voice<V>(sound, parts, l, run.env[l]);
		const std::vector<f32> render = wfm_test::render_reference(v, run.env[l][0].size());
		const std::vector<f32> want = x2 ? wfm_test::decimated(render) : render;
		for (std::size_t i = 0; i < want.size(); ++i) {
			differ += std::bit_cast<uint32_t>(want[i]) == std::bit_cast<uint32_t>(run.out[l][i]) ? 0 : 1;
		}
	}
	return differ;
}

template <class F>
[[nodiscard]] std::size_t at_every_width(F f) {
	return f.template operator()<f32>() + f.template operator()<Pack<f32, 2>>() + f.template operator()<Pack<f32, 4>>();
}

} // namespace

// clang-format off
describe wfm_voice_spec_body("Wavetable FM stage", ${
	before_all([] { dfp::build_saw_bands(); });

	it("renders a 2-op stack as the reference, at 1, 2 and 4 lanes", _ {
		const WfmSound s = sound_of({0, 1}, {}, {{0, 1}}, {});
		expect(at_every_width([&]<class V> { return differing<V>(s); })).to_equal(std::size_t{0});
	});

	it("renders a delayed send (2 → 1) as the reference", _ {
		const WfmSound s = sound_of({0, 1}, {0}, {{1, 0}}, {});
		expect(at_every_width([&]<class V> { return differing<V>(s); })).to_equal(std::size_t{0});
	});

	it("renders a two-operator feedback loop as the reference", _ {
		const WfmSound s = sound_of({0, 1, 2}, {1}, {{0, 1}, {1, 0}, {1, 2}}, {});
		expect(at_every_width([&]<class V> { return differing<V>(s); })).to_equal(std::size_t{0});
	});

	it("renders position feedback on a wavetable operator as the reference", _ {
		const WfmSound s = sound_of({0, 1}, {0}, {{1, 0}}, {{0, 0}});
		expect(at_every_width([&]<class V> { return differing<V>(s); })).to_equal(std::size_t{0});
	});

	it("renders all six operators in one feedback loop with mixed position cells as the reference", _ {
		const WfmSound s = sound_of({0, 1, 2, 3, 4, 5}, {0, 2, 4},
		                            {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 5}, {5, 0}, {3, 3}},
		                            {{1, 0}, {5, 2}, {4, 4}, {0, 4}});
		expect(at_every_width([&]<class V> { return differing<V>(s); })).to_equal(std::size_t{0});
	});

	it("renders the same under SINGLE as under SPLIT", _ {
		const WfmSound s = sound_of({0, 1, 2, 3}, {2}, {{3, 2}, {2, 1}, {0, 0}}, {{1, 2}});
		expect(at_every_width([&]<class V> { return differing<V>(s, 4, Schedule::Single); })).to_equal(std::size_t{0});
	});

	it("renders a block in chunks as it renders it whole", _ {
		const WfmSound s = sound_of({0, 1, 2}, {0}, {{1, 0}, {2, 2}}, {{2, 0}});
		// 100 samples is six 16-sample chunks and a 4-sample one
		expect(at_every_width([&]<class V> { return differing<V>(s, 3, Schedule::Split, 100); })).to_equal(std::size_t{0});
	});

	it("renders at 1× with no cells on, and at 1× under dire with the grid kept", _ {
		const WfmSound additive = sound_of({0, 1, 2}, {1}, {}, {});
		expect(static_cast<int>(wfm_shared_for(additive).rate)).to_equal(1);
		expect(at_every_width([&]<class V> { return differing<V>(additive); })).to_equal(std::size_t{0});
		WfmSound dire = sound_of({0, 1}, {}, {{1, 0}}, {});
		dire.dire = true;
		expect(static_cast<int>(wfm_shared_for(dire).rate)).to_equal(1);
		expect(at_every_width([&]<class V> { return differing<V>(dire); })).to_equal(std::size_t{0});
	});

	it("renders a value-initialised lane as silence, block after block", _ {
		const WfmSound s = sound_of({0, 1}, {0}, {{1, 0}}, {{1, 0}});
		const WfmStage::Shared shared = wfm_shared_for(s);
		const WfmStage::BlockT<Pack<f32, 4>> block{};
		WfmStage::StateT<Pack<f32, 4>> state{};
		std::vector<Pack<f32, 4>> io(kBlock);
		for (int b = 0; b < 8; ++b) {
			WfmStage::render_block<Pack<f32, 4>>(shared, {}, block, state, std::span<Pack<f32, 4>>{io});
			for (const auto& x : io) {
				for (std::size_t l = 0; l < 4; ++l) {
					expect(x.get(l)).to_equal(0.f);
				}
			}
		}
	});

	it("keeps every operator at full feedback and full position feedback finite and bounded for ten seconds", _ {
		WfmSound s = sound_of({0, 1, 2, 3, 4, 5}, {0, 1, 2, 3, 4, 5}, {}, {});
		for (std::size_t j = 0; j < kWfmOps; ++j) {
			for (std::size_t i = 0; i < kWfmOps; ++i) {
				s.phase_cells[j][i] = true;
				s.position_cells[j][i] = true;
			}
		}
		std::array<Part, 4> parts{};
		for (std::size_t l = 0; l < 4; ++l) {
			parts[l] = part_for(l);
			parts[l].mod.fill(1.f);
			parts[l].out.fill(1.f);
			parts[l].sustain = 1.f;
			for (auto& row : parts[l].phase_depth) {
				row.fill(1.f);
			}
			for (auto& row : parts[l].position_depth) {
				row.fill(1.f);
			}
		}
		const StageRun<Pack<f32, 4>> r = run_stage<Pack<f32, 4>>(s, parts, (10 * 48000) / kBlock);
		bool bounded = true;
		for (const auto& lane : r.out) {
			for (const f32 x : lane) {
				bounded = bounded && std::isfinite(x) && std::fabs(x) <= 64.f;
			}
		}
		expect(bounded).to_equal(true);
	});

	it("renders a WAVETABLE operator with no table as silence for that operator", _ {
		WfmSound s = sound_of({0}, {0}, {}, {});
		s.ops[0].table = nullptr;
		std::array<Part, 4> parts{part_for(0), part_for(1), part_for(2), part_for(3)};
		const StageRun<Pack<f32, 4>> r = run_stage<Pack<f32, 4>>(s, parts, 2);
		f32 peak = 0.f;
		for (const auto& lane : r.out) {
			for (const f32 x : lane) {
				peak = std::fmax(peak, std::fabs(x));
			}
		}
		expect(peak).to_equal(0.f);
	});

	it("gates on an operator switched on during a held note, and leaves one switched on after release at rest", _ {
		const auto switched_on = [](bool released) {
			const WfmSound before = sound_of({0, 1}, {}, {{1, 0}}, {});
			const WfmSound after = sound_of({0, 1, 2}, {}, {{1, 0}, {2, 1}}, {});
			std::array<Part, 4> parts{part_for(0), part_for(1), part_for(2), part_for(3)};
			const WfmStage::Shared s0 = wfm_shared_for(before);
			const WfmStage::Shared s1 = wfm_shared_for(after);
			const auto b0 = WfmStage::block<Pack<f32, 4>>(s0, controls_of<Pack<f32, 4>>(parts));
			const auto b1 = WfmStage::block<Pack<f32, 4>>(s1, controls_of<Pack<f32, 4>>(parts));
			WfmStage::StateT<Pack<f32, 4>> state{};
			std::vector<Pack<f32, 4>> io(kBlock);
			for (int b = 0; b < 2; ++b) {
				WfmStage::render_block<Pack<f32, 4>>(s0, {}, b0, state, std::span<Pack<f32, 4>>{io});
			}
			if (released) {
				for (std::size_t l = 0; l < 4; ++l) {
					WfmStage::StateT<f32> one = deluge::dsp::get_lane<WfmStage::StateT<f32>>(state, l);
					WfmStage::release(s0, {}, one, 0);
					deluge::dsp::set_lane(state, l, one);
				}
				WfmStage::render_block<Pack<f32, 4>>(s0, {}, b0, state, std::span<Pack<f32, 4>>{io});
			}
			WfmStage::render_block<Pack<f32, 4>>(s1, {}, b1, state, std::span<Pack<f32, 4>>{io});
			return state.env[2].level.get(0);
		};
		expect(switched_on(false)).to_be_greater_than(0.f);
		expect(switched_on(true)).to_equal(0.f);
	});

	it("releases every operator's envelope on release", _ {
		const WfmSound s = sound_of({0, 1}, {}, {{1, 0}}, {});
		std::array<Part, 4> parts{part_for(0), part_for(1), part_for(2), part_for(3)};
		for (Part& p : parts) {
			p.release = 200.f;
		}
		const StageRun<Pack<f32, 4>> r = run_stage<Pack<f32, 4>>(s, parts, 80, kBlock, Schedule::Split, 40);
		// Held, the envelopes sit at the sustain; released for 40 blocks (5,120 samples) at 200, they are at rest
		for (std::size_t l = 0; l < 4; ++l) {
			for (std::size_t k = 0; k < 2; ++k) {
				expect(r.env[l][k][(40 * kBlock * 2) - 1]).to_be_greater_than(0.5f);
				expect(r.env[l][k].back()).to_be_less_than(1e-3f);
			}
		}
	});
});
// clang-format on
DELUGE_SPEC(wfm_voice_spec, wfm_voice_spec_body)
