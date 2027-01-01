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

#include "instruments/classic/cable_records.h"

#include "modulation/params/param.h"
#include "support/printers/cable_target_printer.h"

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <utility>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

import deluge.instruments.classic.patch;
import deluge.instruments.classic.audio.matrix;

using namespace deluge::instruments::classic::audio::matrix;
using namespace deluge::instruments::classic::patch;
using deluge::instruments::classic::CableRecords;
namespace params = deluge::modulation::params;

namespace {
constexpr uint8_t kCutoff = params::LOCAL_LPF_FREQ;
constexpr uint8_t kPitch = params::LOCAL_PITCH_ADJUST;
constexpr uint8_t kGlobalVolume = params::GLOBAL_VOLUME_POST_FX;

CableRecords records_of(std::initializer_list<CableRecord> list) {
	CableRecords r;
	for (const CableRecord& c : list) {
		r.append(c);
	}
	return r;
}

std::bitset<kMaxCables> all_usable(const CableRecords& r) {
	return usability_of(r.records(), [](PatchSource, CableTarget) { return true; });
}

std::vector<uint8_t> order_of(const RoutingBuild& b) {
	return {b.order.begin(), b.order.begin() + b.num_cables};
}

/// Whether every routed cable onto a depth modulates a routed cable, and every routed depth destination scales a
/// routed cable through a destination its scope routes after it: what the evaluator's range links need.
bool range_links_resolve(const CableRecords& r, const RoutingBuild& b) {
	const auto routed = [&](PatchSource s, CableTarget t) {
		for (uint32_t c = 0; c < b.num_usable; ++c) {
			const CableRecord& cable = r.records()[b.order[c]];
			if (cable.source == s && cable.target == t) {
				return true;
			}
		}
		return false;
	};
	for (uint32_t c = 0; c < b.num_usable; ++c) {
		const CableTarget t = r.records()[b.order[c]].target;
		if (!t.is_param() && !routed(t.bottom_source(), t.modulated())) {
			return false;
		}
	}
	for (std::size_t g = 0; g < 2; ++g) {
		for (uint32_t k = 0; k < b.num_destinations[g]; ++k) {
			const CableTarget t = b.destinations[g][k].target;
			if (t.is_param()) {
				continue;
			}
			bool later = false;
			for (uint32_t m = k + 1; m < b.num_destinations[g]; ++m) {
				later = later || b.destinations[g][m].target == t.modulated();
			}
			if (!later) {
				return false;
			}
		}
	}
	return true;
}

/// A cable set drawn from @p seed: param, depth and depth-of-depth cables over a few sources and params, any of them
/// unusable, the depth cables onto cables that may or may not be there.
std::pair<CableRecords, std::bitset<kMaxCables>> random_cable_set(uint32_t seed) {
	uint32_t x = seed * 2654435761u + 1u;
	const auto below = [&](uint32_t n) {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		return (x >> 8) % n;
	};
	constexpr std::array<uint8_t, 3> kParamsDrawn{kCutoff, kPitch, kGlobalVolume};
	constexpr std::array<PatchSource, 4> kSourcesDrawn{PatchSource::LfoGlobal1, PatchSource::Envelope0,
	                                                   PatchSource::Envelope1, PatchSource::LfoLocal1};
	const auto source = [&] { return kSourcesDrawn[below(kSourcesDrawn.size())]; };
	CableRecords r;
	const uint32_t n = 1 + below(12);
	for (uint32_t i = 0; i < n; ++i) {
		const uint8_t p = kParamsDrawn[below(kParamsDrawn.size())];
		CableTarget t = CableTarget::param(p);
		const uint32_t level = below(3);
		if (level >= 1) {
			t = CableTarget::depth_of(p, source());
		}
		if (level == 2) {
			t = CableTarget::depth_of_depth(p, t.top_source(), source());
		}
		const PatchSource s = source();
		bool repeated = false;
		for (const CableRecord& c : r.records()) {
			repeated = repeated || (c.source == s && c.target == t);
		}
		if (!repeated) {
			r.append({s, t, CablePolarity::Bipolar});
		}
	}
	std::bitset<kMaxCables> usable;
	for (std::size_t c = 0; c < r.size(); ++c) {
		usable[c] = below(5) != 0;
	}
	return {r, usable};
}
} // namespace

// clang-format off
describe patch_routing("the synth library's cable routing", ${
	it("encodes targets as the runtime's descriptor word", _ {
		expect(CableTarget::param(kCutoff).word).to_equal(uint32_t{kCutoff} | 0xFFFFFF00u);
		const CableTarget depth = CableTarget::depth_of(kCutoff, PatchSource::LfoLocal1);
		expect(depth.is_param()).to_equal(false);
		expect(depth.bottom_source()).to_equal(PatchSource::LfoLocal1);
		expect(depth.modulated()).to_equal(CableTarget::param(kCutoff));
		expect(CableTarget{}.is_null()).to_equal(true);
	});

	it("moves unusable cables behind the usable ones", _ {
		const CableRecords r = records_of({
		    {PatchSource::Envelope0, CableTarget::param(kCutoff), CablePolarity::Bipolar},
		    {PatchSource::Velocity, CableTarget::param(kPitch), CablePolarity::Bipolar},
		    {PatchSource::LfoLocal1, CableTarget::param(kCutoff), CablePolarity::Bipolar},
		});
		const auto usable = usability_of(r.records(), [](PatchSource s, CableTarget) { return s != PatchSource::Envelope0; });
		const RoutingBuild b = compile_routing(r.records(), usable);
		expect(int32_t{b.num_usable}).to_equal(2);
		expect(order_of(b)).to_equal(std::vector<uint8_t>{2, 1, 0});
	});

	it("drops a depth cable whose modulated cable is missing", _ {
		const CableRecords r = records_of({
		    {PatchSource::X, CableTarget::depth_of(kCutoff, PatchSource::LfoLocal1), CablePolarity::Bipolar},
		    {PatchSource::Envelope0, CableTarget::param(kCutoff), CablePolarity::Bipolar},
		});
		const RoutingBuild b = compile_routing(r.records(), all_usable(r));
		expect(int32_t{b.num_usable}).to_equal(1);
		expect(order_of(b)).to_equal(std::vector<uint8_t>{1, 0});
	});

	it("groups each destination's cables and sorts the destinations by their word", _ {
		const CableRecords r = records_of({
		    {PatchSource::Envelope0, CableTarget::param(kPitch), CablePolarity::Bipolar},
		    {PatchSource::LfoLocal1, CableTarget::param(kCutoff), CablePolarity::Bipolar},
		    {PatchSource::Velocity, CableTarget::param(kPitch), CablePolarity::Bipolar},
		    {PatchSource::LfoGlobal1, CableTarget::param(kGlobalVolume), CablePolarity::Bipolar},
		});
		const RoutingBuild b = compile_routing(r.records(), all_usable(r));
		expect(order_of(b)).to_equal(std::vector<uint8_t>{0, 2, 1, 3});
		expect(int32_t{b.num_destinations[0]}).to_equal(2);
		expect(b.destinations[0][0].target.word < b.destinations[0][1].target.word).to_equal(true);
		expect(b.destinations[0][2].sources).to_equal(0u);
		expect(int32_t{b.num_destinations[1]}).to_equal(1);
		expect(b.sources_patched[1]).to_equal(1u << std::to_underlying(PatchSource::LfoGlobal1));
	});

	it("links a depth cable's range value to the cable it modulates", _ {
		const CableRecords r = records_of({
		    {PatchSource::Envelope0, CableTarget::param(kCutoff), CablePolarity::Bipolar},
		    {PatchSource::X, CableTarget::depth_of(kCutoff, PatchSource::Envelope0), CablePolarity::Bipolar},
		});
		const RoutingBuild b = compile_routing(r.records(), all_usable(r));
		// The depth destination sorts first and takes range value 0; the modulated cable reads it.
		const RoutedDestination& range = b.destinations[0][0];
		expect(range.target).to_equal(CableTarget::depth_of(kCutoff, PatchSource::Envelope0));
		const uint8_t modulated = b.destinations[0][1].first_cable;
		expect(b.cables[modulated].range.has_value()).to_be_true();
		expect(b.cables[modulated].range.index()).to_equal(uint8_t{0});
		expect((b.destinations[0][1].sources >> std::to_underlying(PatchSource::X)) & 1u).to_equal(1u);
		expect((range.sources >> std::to_underlying(PatchSource::Envelope0)) & 1u).to_equal(1u);
	});

	it("is idempotent on its own order", _ {
		CableRecords r = records_of({
		    {PatchSource::Envelope0, CableTarget::param(kPitch), CablePolarity::Bipolar},
		    {PatchSource::LfoLocal1, CableTarget::param(kCutoff), CablePolarity::Unipolar},
		    {PatchSource::Velocity, CableTarget::param(kPitch), CablePolarity::Bipolar},
		});
		const RoutingBuild first = compile_routing(r.records(), all_usable(r));
		r.permute(std::span{first.order}.first(first.num_cables));
		const RoutingBuild b = compile_routing(r.records(), all_usable(r));
		expect(order_of(b)).to_equal(std::vector<uint8_t>{0, 1, 2});
	});

	it("removes a cable by moving the last one into its place", _ {
		CableRecords r = records_of({
		    {PatchSource::Envelope0, CableTarget::param(kPitch), CablePolarity::Bipolar},
		    {PatchSource::LfoLocal1, CableTarget::param(kCutoff), CablePolarity::Bipolar},
		    {PatchSource::Velocity, CableTarget::param(kPitch), CablePolarity::Bipolar},
		});
		r.erase_by_moving_last(0);
		expect(r.size()).to_equal(size_t{2});
		expect(r[0].source).to_equal(PatchSource::Velocity);
		expect(r.find(PatchSource::LfoLocal1, CableTarget::param(kCutoff)).value_or(99)).to_equal(size_t{1});
	});

	it("demotes a depth-of-depth cable over a depth cable whose own modulated cable is missing", _ {
		// ENV1 onto the depth of (ENV0 onto the cutoff), and LFO2 onto that cable's depth; no ENV0 onto the cutoff
		const CableRecord d1{PatchSource::Envelope1, CableTarget::depth_of(kCutoff, PatchSource::Envelope0),
		                     CablePolarity::Bipolar};
		const CableRecord d2{PatchSource::LfoLocal1,
		                     CableTarget::depth_of_depth(kCutoff, PatchSource::Envelope0, PatchSource::Envelope1),
		                     CablePolarity::Bipolar};
		for (const bool d2_first : {true, false}) {
			const CableRecords r = d2_first ? records_of({d2, d1}) : records_of({d1, d2});
			const RoutingBuild b = compile_routing(r.records(), all_usable(r));
			expect(int32_t{b.num_usable}).to_equal(0);
			expect(range_links_resolve(r, b)).to_equal(true);
		}
	});

	it("routes no depth-of-depth cable, as one that cannot sound", _ {
		const CableRecords r = records_of({
		    {PatchSource::Envelope0, CableTarget::param(kCutoff), CablePolarity::Bipolar},
		    {PatchSource::Envelope1, CableTarget::depth_of(kCutoff, PatchSource::Envelope0), CablePolarity::Bipolar},
		    {PatchSource::LfoLocal1, CableTarget::depth_of_depth(kCutoff, PatchSource::Envelope0, PatchSource::Envelope1),
		     CablePolarity::Bipolar},
		});
		const RoutingBuild b = compile_routing(r.records(), all_usable(r));
		expect(int32_t{b.num_usable}).to_equal(2);
		expect(int32_t{b.num_destinations[0]}).to_equal(2);
		expect(range_links_resolve(r, b)).to_equal(true);
	});

	it("resolves every routed depth cable's range link, over random cable sets", _ {
		int32_t failing = 0;
		for (uint32_t seed = 1; seed <= 20000; ++seed) {
			const auto [r, usable] = random_cable_set(seed);
			const RoutingBuild b = compile_routing(r.records(), usable);
			failing += range_links_resolve(r, b) ? 0 : 1;
		}
		expect(failing).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(patch_routing_spec, patch_routing)
