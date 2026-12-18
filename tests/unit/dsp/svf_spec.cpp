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

// Svf: the state-variable filter as a processor kernel, `Mono<Svf>` and `Stereo<Svf>` with the fade-in, against the
// verbatim reference (reference_filters.h) over every SVF workload (filter_workloads.h): band, notch, the two
// alternating across the half-way morph with loud blocks, and a fade begun, restarted, reset and zeroed, at block
// lengths cycling 1–9, 24, 64 and 128. Each block's output, the gain, and the whole state (integrators, coefficients
// and fade) must agree, and what the kernels render must equal the record.

#include "dsp/fixed/filter/filter_modes.h"
#include "dsp/fixed/filter/svf.h"

#include "dsp/core/concepts.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/stereo.h"
#include "filter_workload_records.h"
#include "filter_workloads.h"
#include "kernel_filters.h"
#include "raw_words.h"
#include "reference_filters.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fixed;

namespace {

using filters_reference::FilterConfig; // the references' raw settings; the kernels take typed() of them

static_assert(processor_kernel<Svf>);
static_assert(moded_kernel<Svf>);
static_assert(!std::is_polymorphic_v<Svf>);
static_assert(processor<Mono<Svf>>);
static_assert(processor<Stereo<Svf>>);
static_assert(Svf::Coefficients{}.mode == Svf::Mode::BAND);

using filter_workloads::WorkloadId;

/// Every SVF workload: each mode steady, the modes switching, and the fade, mono and stereo.
constexpr std::array<WorkloadId, 8> kSvfWorkloads{
    WorkloadId::SVF_BAND_MONO,    WorkloadId::SVF_BAND_STEREO,      WorkloadId::SVF_NOTCH_MONO,
    WorkloadId::SVF_NOTCH_STEREO, WorkloadId::SVF_MODE_SWITCH_MONO, WorkloadId::SVF_MODE_SWITCH_STEREO,
    WorkloadId::SVF_FADE_MONO,    WorkloadId::SVF_FADE_STEREO,
};

/// @return Each SVF workload where the kernels part from the reference, named with the block and what parted.
std::vector<std::string> partings() {
	std::vector<std::string> parted;
	for (const WorkloadId id : kSvfWorkloads) {
		const filter_workloads::FilterWorkload& workload = filter_workloads::filter_workload(id);
		const auto parting = kernel_filters::first_parting(workload);
		if (parting) {
			parted.push_back(std::string{workload.name} + " block " + std::to_string(parting->block) + ": "
			                 + parting->what);
		}
	}
	return parted;
}

/// Settings across the range: dark, mid, bright at the top resonance with the morph at its top, and the top resonance
/// with the morph just below half.
const std::vector<FilterConfig> kConfigs{
    {.frequency = 1 << 22, .resonance = 0, .morph = 0, .allow_oversampling = true},
    {.frequency = 1 << 24, .resonance = 1 << 28, .morph = 1 << 27, .allow_oversampling = true},
    {.frequency = 50000000, .resonance = 536870911, .morph = (1 << 29) - 1, .allow_oversampling = false},
    {.frequency = 1 << 26, .resonance = 536870911, .morph = (1 << 28) - 1, .allow_oversampling = true},
};

/// A block at the rails and between: full-scale square bursts, then xorshift noise across the whole range.
std::vector<int32_t> loud_block() {
	std::vector<int32_t> block;
	for (std::size_t i = 0; i < 128; ++i) {
		block.push_back((i / 8) % 2 == 0 ? int32_t{kOneQ31} : int32_t{INT32_MIN});
	}
	uint32_t state = 0x1357'9bdfu;
	for (std::size_t i = 0; i < 384; ++i) {
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		block.push_back(static_cast<int32_t>(state));
	}
	return block;
}

/// Samples where the kernel's step parts from the reference's render, over loud_block() at every config and mode.
std::size_t loud_partings() {
	std::size_t parted = 0;
	for (const auto& config : kConfigs) {
		for (const SvfMode mode : {SvfMode::BAND, SvfMode::NOTCH}) {
			filters_reference::ReferenceStateVariableFilter reference;
			reference.zero(); // no fade: the step alone
			(void)reference.configure(kOneQ31, config, mode);
			std::vector<int32_t> expected = loud_block();
			std::vector<int32_t> scratch(expected.size());
			reference.render_mono(expected, scratch);

			const Svf::Coefficients c =
			    Svf::coefficients({.gain = kOneQ31, .config = filters_reference::typed(config), .mode = mode});
			Svf::State s{};
			const std::vector<int32_t> in = loud_block();
			for (std::size_t i = 0; i < in.size(); ++i) {
				const int32_t out = mode == SvfMode::BAND
				                        ? Svf::step<Svf::Mode::BAND>(c, {}, s, Q<31>::from_raw(in[i])).raw()
				                        : Svf::step<Svf::Mode::NOTCH>(c, {}, s, Q<31>::from_raw(in[i])).raw();
				parted += out != expected[i] ? 1 : 0;
			}
		}
	}
	return parted;
}

} // namespace

// clang-format off
describe svf("Svf", ${
	it("renders every SVF workload as the reference does, mono and stereo: each block's output and gain, and the whole "
	   "state", _ {
		expect(partings()).to_equal(std::vector<std::string>{});
	});

	it("renders every SVF workload as recorded", _ {
		for (const WorkloadId id : kSvfWorkloads) {
			const filter_workloads::FilterWorkload& workload = filter_workloads::filter_workload(id);
			expect(kernel_filters::record(workload)).to_equal(filter_workloads::kRecorded.at(static_cast<size_t>(id)));
		}
	});

	it("steps as the reference renders at the top resonance, both morph halves and full-scale input, in both modes", _ {
		expect(loud_partings()).to_equal(std::size_t{0});
	});

	it("passes the gain through as its compensation, as the reference's configure returns it", _ {
		for (const auto& config : kConfigs) {
			for (const SvfMode mode : {SvfMode::BAND, SvfMode::NOTCH}) {
				for (const int32_t gain : {int32_t{0}, int32_t{1 << 29}, int32_t{kOneQ31}}) {
					filters_reference::ReferenceStateVariableFilter reference;
					const Svf::Coefficients c = Svf::coefficients({.gain = gain, .config = filters_reference::typed(config), .mode = mode});
					expect(Svf::gain(c)).to_equal(reference.configure(gain, config, mode));
					expect(Svf::gain(c)).to_equal(gain);
				}
			}
		}
	});

	it("maps the slot's mode onto its own", _ {
		const auto config = kConfigs[1];
		expect(Svf::coefficients({.gain = 0, .config = filters_reference::typed(config), .mode = SvfMode::BAND}).mode).to_equal(Svf::Mode::BAND);
		expect(Svf::coefficients({.gain = 0, .config = filters_reference::typed(config), .mode = SvfMode::NOTCH}).mode)
		    .to_equal(Svf::Mode::NOTCH);
	});
});
// clang-format on

DELUGE_SPEC(svf_spec, svf)
