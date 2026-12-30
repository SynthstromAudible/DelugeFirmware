#include "dsp/fixed/osc/analog/driver.h"
#include "dsp/fixed/osc/analog/part.h"
#include "dsp/fixed/osc/analog/warps/fm.h"
#include "dsp/fixed/osc/analog/warps/phase_distortion.h"
#include "dsp/fixed/osc/analog/warps/ring.h"

#include "cppspec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <span>
#include <utility>
#include <vector>

// The virtual analog engine renders a part as two pairs, each an oscillator and its warper (part.cpp): a vector of 4 or
// 8 samples at a time, one sample late, straight into its output, its band limiting found by stepping from crossing to
// crossing. These check all of that against the same part worked out the obvious way, a sample at a time
// (reference_pair()): every warp on every core, block by block, over blocks of random lengths, with the pitches and
// controls moving, warpers going on and off and oscillators going silent mid-note.

namespace {

namespace analog = deluge::dsp::fixed::analog;
using analog::BlockParams;
using analog::Model;
using analog::OscillatorSetup;
using analog::UnitState;
using analog::WarperSetup;
using analog::WarpType;

/// Core @p C's wave at one phase
template <class C>
float wave(const typename C::Coeffs& coeffs, uint32_t phase) {
	Argon<float> value = C::evaluate(coeffs, analog::Lanes<>{Argon<uint32_t>{phase}});
	return value.GetLane<0>();
}

/// A value ramped across an @p n sample block as the engine ramps one: four lanes started at start + (lane + 1) ·
/// per_sample, each then stepped on by 4 · per_sample a vector. In float, in that order, so that the reference's phases
/// are the engine's to the bit: one a rounding apart that lands the other side of a saw's drop is a full scale
/// difference
std::vector<float> ramped(float start, float end, int n) {
	const float per_n = 1.f / static_cast<float>(n);
	const float per_sample = (end - start) * per_n;
	const float step = per_sample * 4.f;
	std::vector<float> values(n);
	for (int k = 0; k < n; k++) {
		float value = start + (static_cast<float>((k % 4) + 1) * per_sample);
		for (int vector = 0; vector < k / 4; vector++) {
			value = value + step;
		}
		values[k] = value;
	}
	return values;
}

/// A warper's increment at @p ratio of its oscillator's pitch, kept below Nyquist an octave at a time
uint32_t at_ratio(uint32_t pitch, float ratio) {
	float scaled = static_cast<float>(pitch) * std::max(ratio, 0.f);
	while (scaled >= 0x1p31f) {
		scaled *= 0.5f;
	}
	return static_cast<uint32_t>(scaled);
}

/// A phase distortion warper's: @p ratio to 24 fractional bits, and wrapped rather than dropped an octave
uint32_t bends_at_ratio(uint32_t pitch, float ratio) {
	return static_cast<uint32_t>((uint64_t{pitch} * static_cast<uint32_t>(ratio * 0x1p24f)) >> 24);
}

/// A phase offset of @p cycles, UQ32: to 2^-25 of a cycle, rounded toward 0, whole cycles wrapping away
uint32_t phase_offset(float cycles) {
	return static_cast<uint32_t>(static_cast<int32_t>(cycles * 0x1p25f)) << 7;
}

/// One pair's block, a sample at a time, added to @p out: oscillator @p setup of core @p C (null if it's silent) with
/// @p warper on it. Their states move on as the engine moves them.
///
/// - The oscillator's sample k is its wave read at its phase, a ramp from where the last block left it, which FM adds
///   an offset to (the warper's sine times its depth), phase distortion another (taken from the engine, as the cores'
///   coeffs are: its own specs check them against its function) and sync restarts (part way into the step its master
///   wraps in).
/// - Band limited, every step from one sample's read phase to the next is tested for each of the core's edges, and a
///   crossing's polyBLEP put on the samples either side; so is a sync's restart, sized by the wave where it restarted
///   less where it had got to. A restart's step is two runs of the phase, up to where it had got to and on from 0,
///   each tested for edges at their places in time.
/// - One sample late: the block's output is the sample held from the last block, then all but the last of this one,
///   each times its gain (and ring's multiplier), and this one's last is held for the next.
template <class C>
void reference_pair(std::span<int64_t> out, const OscillatorSetup* setup, const WarperSetup& warper) {
	const int n = static_cast<int>(out.size());
	const bool sounds =
	    setup != nullptr && setup->state != nullptr && (setup->gain.start != 0.f || setup->gain.end != 0.f);
	const WarpType type = warper.state != nullptr ? warper.type : WarpType::OFF;
	const uint32_t pitch = setup != nullptr ? setup->increment : 0u;

	// The warper, heard or not. FM's and ring's is a sine at a ratio of the oscillator's pitch, one sample late as
	// every unit is; sync's a master at the oscillator's pitch, of which only where it wraps matters
	std::vector<float> sine(n, 0.f);
	std::vector<uint32_t> master(n, 0u);
	std::vector<bool> wraps(n, false);
	if (type == WarpType::FM || type == WarpType::RING) {
		UnitState& state = *warper.state;
		const uint32_t increment = at_ratio(pitch, warper.ratio.start);
		const auto coeffs = analog::FeedbackSineCore::coeffs(warper.params);
		for (int k = 0; k < n; k++) {
			sine[k] = state.held;
			state.phase += increment;
			state.held = wave<analog::FeedbackSineCore>(coeffs, state.phase);
		}
		state.read_phase = state.phase;
	}
	else if (type == WarpType::SYNC) {
		UnitState& state = *warper.state;
		for (int k = 0; k < n; k++) {
			state.phase += pitch;
			master[k] = state.phase;
			wraps[k] = state.phase < pitch; // it passed 0 in this step
		}
		state.read_phase = state.phase;
		state.held = 0.f;
	}
	if (!sounds) {
		return;
	}

	UnitState& state = *setup->state;
	const typename C::Coeffs coeffs = C::coeffs(setup->params);
	// Synced, the oscillator plays at the warper's ratio of the pitch, which is the master's
	const uint32_t increment = type == WarpType::SYNC ? at_ratio(pitch, warper.ratio.start) : pitch;
	const float colour_start = std::abs(warper.params.colour.start);
	const float colour_end = std::abs(warper.params.colour.end);
	const std::vector<float> depth = type == WarpType::FM
	                                     ? ramped(std::min(colour_start * analog::FmWarp::kMaxDepth, 63.f),
	                                              std::min(colour_end * analog::FmWarp::kMaxDepth, 63.f), n)
	                                     : ramped(std::min(colour_start, 1.f), std::min(colour_end, 1.f), n);
	// Ring's multiplier is dry + sine_amount · sine, each amount ramped from the depth's ends (RingWarp::amounts(),
	// whose gain is by NEON's estimate, so taken from it as the cores' coeffs are: the ring specs check it keeps the
	// level)
	analog::RingWarp::Amounts ring_ends = analog::RingWarp::amounts( // (not const: GetLane() needs it so)
	    Argon<float>{std::min(colour_start, 1.f), std::min(colour_end, 1.f), 0.f, 0.f});
	const std::vector<float> dry = ramped(ring_ends.dry.GetLane<0>(), ring_ends.dry.GetLane<1>(), n);
	const std::vector<float> sine_amount = ramped(ring_ends.sine.GetLane<0>(), ring_ends.sine.GetLane<1>(), n);

	std::array<uint32_t, analog::kMaxBlock> distortion{};
	if (type == WarpType::PHASE_DISTORTION && (colour_start != 0.f || colour_end != 0.f)) {
		analog::PhaseDistortionWarp::render(warper, setup->model, state.phase, pitch, n, 1.f / static_cast<float>(n),
		                                    distortion.data());
	}
	else if (type == WarpType::PHASE_DISTORTION) {
		warper.state->phase += bends_at_ratio(pitch, warper.ratio.start) * static_cast<uint32_t>(n);
	}

	std::vector<float> naive(n);
	std::vector<double> correction(n + 1, 0.); // [k + 1] is sample k's, [0] the held sample's
	auto blep = [&](int k, double t, double jump) {
		correction[k] += 0.5 * jump * t * t;
		correction[k + 1] -= 0.5 * jump * (1. - t) * (1. - t);
	};
	uint32_t previous = state.read_phase;
	for (int k = 0; k < n; k++) {
		uint32_t read = 0;
		if (wraps[k]) {
			// Restarted `fraction` of a sample before this one, so it's that far past 0
			const float fraction =
			    std::min(static_cast<float>(master[k]) * (1.f / static_cast<float>(pitch)), 0.99999f);
			const auto into = static_cast<uint32_t>(fraction * static_cast<float>(increment));
			state.phase = into;
			read = into;
			if (setup->band_limit) {
				// Over the step it runs on from `previous` to where it had got to, `fraction` of a sample before
				// this one, restarts there from 0, and runs on to `into`. Each edge it crosses before the restart
				// is that much earlier again, by its distance from got_to; one after it is its distance from `into`
				// before this sample. (An edge at 0 is in the restart's jump: the wave at 0 is the value after it)
				const uint32_t got_to = previous + (increment - into);
				blep(k, fraction, wave<C>(coeffs, 0u) - wave<C>(coeffs, got_to));
				for (const analog::Edge& edge : C::edges(coeffs)) {
					if (edge.phase - previous - 1u < got_to - previous) { // in (previous, got_to]
						blep(k, fraction + (static_cast<double>(got_to - edge.phase) / increment), edge.jump);
					}
					if (edge.phase - 1u < into) { // in (0, into]
						blep(k, static_cast<double>(into - edge.phase) / increment, edge.jump);
					}
				}
			}
		}
		else {
			state.phase += increment;
			read = state.phase;
			if (type == WarpType::FM) {
				read += phase_offset(sine[k] * depth[k]);
			}
			read += distortion[k];
			if constexpr (!analog::kSmoothCore<C>) {
				// Forward an edge is crossed if it's in (previous, read], backward (the phase run back by FM) if it's
				// in (read, previous], where the sample before has the value after the edge
				const auto step = static_cast<int32_t>(read - previous);
				const bool forward = step > 0;
				const uint32_t distance = forward ? static_cast<uint32_t>(step) : 0u - static_cast<uint32_t>(step);
				for (const analog::Edge& edge : C::edges(coeffs)) {
					const uint32_t gate = forward ? read - edge.phase : previous - edge.phase;
					if (!setup->band_limit || gate >= distance) {
						continue;
					}
					const uint32_t past = forward ? read - edge.phase : edge.phase - read;
					const double jump = edge.jump;
					blep(k, std::min(static_cast<double>(past) / static_cast<double>(distance), 1.),
					     forward ? jump : -jump);
				}
			}
		}
		naive[k] = wave<C>(coeffs, read);
		previous = read;
	}

	const std::vector<float> gain = ramped(setup->gain.start, setup->gain.end, n);
	for (int k = 0; k < n; k++) {
		const float late = k == 0 ? state.held : naive[k - 1];
		float level = gain[k];
		if (type == WarpType::RING) {
			level = level * (dry[k] + (sine[k] * sine_amount[k]));
		}
		out[k] += static_cast<int64_t>(late * level) + static_cast<int64_t>(correction[k] * level);
	}
	state.held = naive[n - 1] + static_cast<float>(correction[n]);
	state.read_phase = previous;
}

/// A part's block from reference_pair(): both pairs, summed
std::vector<int64_t> reference_part(const std::array<const OscillatorSetup*, 2>& oscillators,
                                    const std::array<WarperSetup, 2>& warpers, int n) {
	std::vector<int64_t> out(n, 0);
	for (size_t o = 0; o < 2; o++) {
		const Model model = oscillators[o] != nullptr ? oscillators[o]->model : Model::SINE;
		switch (model) {
		case Model::SAW:
			reference_pair<analog::SawCore>(out, oscillators[o], warpers[o]);
			break;
		case Model::SINE:
			reference_pair<analog::SineCore>(out, oscillators[o], warpers[o]);
			break;
		case Model::SQUARE:
			reference_pair<analog::SquareCore>(out, oscillators[o], warpers[o]);
			break;
		}
	}
	return out;
}

/// What a scenario's part is: each pair's core and warp, and what moves over its 400 blocks
struct Scenario {
	std::array<Model, 2> models{Model::SINE, Model::SINE};
	std::array<WarpType, 2> warps{WarpType::FM, WarpType::FM};
	bool band_limited = true;
	bool shaped = false;    ///< The oscillators' timbre, colour and shape up (not their plain cores)
	bool feedback = false;  ///< Oscillator 1's and warper 1's feedback (their shapes) up in some blocks
	bool light = false;     ///< Shallow FM: few crossings, far apart
	bool deep = false;      ///< Deep FM from a fast warper: the phase runs backwards, and by up to half a cycle a step
	bool fast = false;      ///< Oscillator 1 high: a sync master on it wraps several times in 8 samples
	bool early = false;     ///< Oscillator 1's second edge soon after 0: a square's narrowest pulse, a saw's second
	                        ///< jump furthest in
	bool switching = false; ///< Each warper off in some blocks
	bool silencing = false; ///< Each oscillator silent in some blocks, its warper moving on unheard
};

/// The four units' states
struct Units {
	UnitState osc1 = UnitState::starting_at(0);
	UnitState osc2 = UnitState::starting_at(0x12345678);
	UnitState warp1 = UnitState::starting_at(0x40000000);
	UnitState warp2 = UnitState::starting_at(7);
};

/// Calls @p block(oscillators, warpers, n) for each of @p scenario's 400 blocks, of random lengths, the units' states
/// in @p units
template <class F>
void each_block(const Scenario& scenario, Units& units, F&& block) {
	uint32_t random = 1;
	for (int b = 0; b < 400; b++) {
		random = (random * 1664525u) + 1013904223u;
		// (Every third block a short one)
		const int n =
		    b % 3 == 2 ? 1 + static_cast<int>((random >> 8) % 15) : 16 + static_cast<int>((random >> 8) % 100);
		const float t = static_cast<float>(b) / 400.f;
		auto ramp = [](float start, float end) { return BlockParams::Ramp{.start = start, .end = end}; };
		const BlockParams flat{.timbre = ramp(0, 0), .colour = ramp(0, 0), .shape = ramp(0, 0)};
		OscillatorSetup setup1{
		    .model = scenario.models[0],
		    .increment = 0x01000000u + (static_cast<uint32_t>(b) * 1000u),
		    .params = flat,
		    // (Each gain moving fast across its block, so one a sample out of place shows)
		    .gain = ramp((0.3f + 0.1f * t) * 0x1p30f, (0.36f + 0.1f * t) * 0x1p30f),
		    .band_limit = scenario.band_limited,
		    .state = &units.osc1,
		};
		OscillatorSetup setup2 = setup1;
		setup2.model = scenario.models[1];
		setup2.increment = 0x01800000u;
		setup2.gain = ramp(0.2f * 0x1p30f, 0.25f * 0x1p30f);
		setup2.state = &units.osc2;
		// As FM and ring take them: a ratio, a depth moving across the block, no feedback
		WarperSetup warper1{.type = scenario.warps[0],
		                    .ratio = ramp(1.32f, 1.32f),
		                    .params = {.timbre = ramp(0, 0), .colour = ramp(0.2f + t, 0.202f + t), .shape = ramp(0, 0)},
		                    .state = &units.warp1};
		WarperSetup warper2{.type = scenario.warps[1],
		                    .ratio = ramp(0.87f, 0.87f),
		                    .params = {.timbre = ramp(0, 0), .colour = ramp(0.5f, 0.6f), .shape = ramp(0, 0)},
		                    .state = &units.warp2};
		if (scenario.warps[0] == WarpType::SYNC) {
			// The master at the note, the slave swept up from twice it (the ratio)
			warper1.ratio = ramp(2.f + (3.f * t), 2.f + (3.f * (t + 0.0025f)));
		}
		if (scenario.warps[1] == WarpType::SYNC) {
			warper2.ratio = ramp(1.7f, 1.7f);
		}
		if (scenario.feedback) {
			if ((b / 37) % 2 != 0) {
				setup1.params.shape = ramp(0.6f, 0.62f);
			}
			if ((b / 29) % 2 != 0) {
				warper1.params.shape = ramp(0.8f, 0.85f);
			}
		}
		if (scenario.shaped) {
			setup1.params = {.timbre = ramp(0.3f, 0.3f), .colour = ramp(-0.4f, -0.4f), .shape = ramp(0.5f, 0.5f)};
			setup2.params = {.timbre = ramp(-0.6f, -0.6f), .colour = ramp(0.2f, 0.2f), .shape = ramp(0.25f, 0.25f)};
			warper1.params.timbre = ramp(-0.5f, -0.45f); // (phase distortion's: the others don't read it)
			warper2.params.timbre = ramp(0.7f, 0.7f);
		}
		if (scenario.light) {
			warper1.params.colour = ramp(0.002f, 0.0021f);
			warper2.params.colour = ramp(0.001f, 0.001f);
		}
		if (scenario.deep) {
			// Warper 1 up to 0.2 of a cycle a sample at ±2 cycles and more: its oscillator's phase swings by more than
			// half a cycle a sample. Warper 2 slower: its oscillator's runs backwards, within what's bounded
			warper1.ratio = ramp(8.f + (24.f * t), 8.f + (24.f * t));
			warper2.ratio = ramp(3.1f, 3.1f);
			warper2.params.colour = ramp(0.9f, 1.f);
		}
		if (scenario.fast) {
			// From a wrap every 6 samples to one nearly every other
			setup1.increment = 0x2A000000u + (static_cast<uint32_t>(b) * 0x00300000u);
		}
		if (scenario.early) {
			setup1.params.timbre = scenario.models[0] == Model::SQUARE ? ramp(-1.f, -1.f) : ramp(1.f, 1.f);
		}
		if (scenario.silencing) {
			if ((b / 17) % 3 == 1) {
				setup1.gain = ramp(0, 0);
			}
			if ((b / 13) % 4 == 2) {
				setup2.gain = ramp(0, 0);
			}
		}
		if (scenario.switching) {
			if ((b / 41) % 3 == 1) {
				warper1.type = WarpType::OFF;
			}
			if ((b / 19) % 3 == 2) {
				warper2.type = WarpType::OFF;
			}
		}
		block(std::array<const OscillatorSetup*, 2>{&setup1, &setup2}, std::array<WarperSetup, 2>{warper1, warper2}, n);
	}
}

/// The engine's block: render_part() into @p block, overwriting it or adding to it
void render(const std::array<const OscillatorSetup*, 2>& oscillators, const std::array<WarperSetup, 2>& warpers, int n,
            std::vector<int32_t>& block, analog::Output output = analog::Output::REPLACE) {
	static analog::Scratch scratch;
	analog::render_part(
	    oscillators, warpers,
	    {reinterpret_cast<deluge::dsp::fixed::Buffer::element_type*>(block.data()), static_cast<size_t>(n)}, output,
	    scratch);
}

/// The most the engine's output differs from the reference's over @p scenario, in Q31 steps
int64_t worst_difference(const Scenario& scenario) {
	Units engine;
	Units reference;
	std::vector<std::vector<int64_t>> expected;
	each_block(scenario, reference, [&](const auto& oscillators, const auto& warpers, int n) {
		expected.push_back(reference_part(oscillators, warpers, n));
	});
	std::vector<int32_t> block(analog::kMaxBlock + 4);
	int64_t worst = 0;
	size_t b = 0;
	each_block(scenario, engine, [&](const auto& oscillators, const auto& warpers, int n) {
		render(oscillators, warpers, n, block);
		for (int k = 0; k < n; k++) {
			worst = std::max(worst, std::abs(static_cast<int64_t>(block[k]) - expected[b][k]));
		}
		b++;
	});
	if (std::getenv("VA_SPEC_WORST") != nullptr) {
		std::fprintf(stderr, "worst %lld\n", static_cast<long long>(worst));
	}
	return worst;
}

/// How far apart the two may be, in Q31 steps. The engine converts each band limiting correction to Q31 on its own,
/// where the reference adds them up first, and works out a crossing's place in its step by a reciprocal estimate with
/// one Newton step, where the reference divides. With NEON's own estimate, good to 8 bits, that's within 1.5e-5: about
/// 10^4 steps on a full scale jump at these gains (an x86 host's estimate is finer: there the two come within 10^3).
/// 2^15 steps is −96 dB of full scale. Anything out of place, a sample or a gain a sample late, a correction missed
/// or on the wrong side of its crossing, is 10^6 steps or more
constexpr int64_t kRounding = 1 << 15;

/// A sine carrier, 256 samples a period, under a warper of type @p type at @p depth (its colour) and an irrational
/// ratio, so the two don't lock and what's measured is the long run: 500 periods of it
std::vector<double> ring_render(WarpType type, float depth) {
	UnitState osc = UnitState::starting_at(0);
	UnitState warp = UnitState::starting_at(0x40000000);
	auto ramp = [](float value) { return BlockParams::Ramp{.start = value, .end = value}; };
	const OscillatorSetup setup{
	    .model = Model::SINE,
	    .increment = 0x01000000u,
	    .params = {.timbre = ramp(0), .colour = ramp(0), .shape = ramp(0)},
	    .gain = ramp(0x1p30f),
	    .band_limit = false,
	    .state = &osc,
	};
	const std::array<WarperSetup, 2> warpers{
	    WarperSetup{.type = type,
	                .ratio = ramp(1.41421356f),
	                .params = {.timbre = ramp(0), .colour = ramp(depth), .shape = ramp(0)},
	                .state = &warp},
	    WarperSetup{}};
	std::vector<int32_t> block(64);
	std::vector<double> samples;
	samples.reserve(2000 * block.size());
	for (int b = 0; b < 2000; b++) {
		render({&setup, nullptr}, warpers, 64, block);
		samples.insert(samples.end(), block.begin(), block.end());
	}
	return samples;
}

/// The RMS of a sine carrier ring modulated by its warper at @p depth, over its RMS unmodulated
double ring_level(float depth) {
	auto rms = [](const std::vector<double>& samples) {
		double sum = 0;
		for (const double sample : samples) {
			sum += sample * sample;
		}
		return std::sqrt(sum);
	};
	return rms(ring_render(WarpType::RING, depth)) / rms(ring_render(WarpType::OFF, 0.f));
}

/// How much of a sine carrier is left ring modulated at @p depth, over how much there is unmodulated: the amplitude at
/// its pitch, through a Hann window, so the sidebands either side (an irrational number of bins away) don't leak in
double ring_carrier_left(float depth) {
	auto at_carrier = [](const std::vector<double>& samples) {
		const double n = static_cast<double>(samples.size());
		std::complex<double> sum = 0;
		for (size_t k = 0; k < samples.size(); k++) {
			const double window = 0.5 - (0.5 * std::cos(2 * M_PI * static_cast<double>(k) / n));
			sum += samples[k] * window * std::polar(1.0, -2 * M_PI * static_cast<double>(k) / 256);
		}
		return std::abs(sum);
	};
	return at_carrier(ring_render(WarpType::RING, depth)) / at_carrier(ring_render(WarpType::OFF, 0.f));
}

/// A saw synced by its warper at @p ratio, its oscillator at a period of 64 samples: the most any sample differs from
/// the one a period later, over its largest value (0 if it repeats at the oscillator's pitch)
double synced_period_error(float ratio) {
	UnitState osc = UnitState::starting_at(0);
	UnitState warp = UnitState::starting_at(0);
	auto ramp = [](float value) { return BlockParams::Ramp{.start = value, .end = value}; };
	const OscillatorSetup setup{
	    .model = Model::SAW,
	    .increment = 1u << 26, // 64 samples a cycle
	    .params = {.timbre = ramp(0), .colour = ramp(0), .shape = ramp(0)},
	    .gain = ramp(0x1p30f),
	    .band_limit = false,
	    .state = &osc,
	};
	const std::array<WarperSetup, 2> warpers{
	    WarperSetup{.type = WarpType::SYNC,
	                .ratio = ramp(ratio),
	                .params = {.timbre = ramp(0), .colour = ramp(0), .shape = ramp(0)},
	                .state = &warp},
	    WarperSetup{}};
	std::vector<int32_t> out;
	std::vector<int32_t> block(32);
	for (int b = 0; b < 40; b++) {
		render({&setup, nullptr}, warpers, 32, block);
		out.insert(out.end(), block.begin(), block.end());
	}
	int64_t worst = 0;
	int64_t largest = 1;
	for (size_t i = 128; i + 64 < out.size(); i++) {
		worst = std::max(worst, std::abs(static_cast<int64_t>(out[i + 64]) - static_cast<int64_t>(out[i])));
		largest = std::max(largest, std::abs(static_cast<int64_t>(out[i])));
	}
	return static_cast<double>(worst) / static_cast<double>(largest);
}

/// Oscillator @p model with controls @p params at @p increment, band limited, from phase 0, for @p total samples in
/// blocks of random lengths (1 to the most the engine takes): under a sync warper at @p ratio, also from phase 0, or on
/// its own if @p ratio is 0. Adds to @p restarts_first the number of blocks whose first sample a restart lands in
std::vector<int32_t> play(Model model, const BlockParams& params, uint32_t increment, float ratio, int total,
                          int* restarts_first = nullptr) {
	UnitState osc = UnitState::starting_at(0);
	UnitState warp = UnitState::starting_at(0);
	const OscillatorSetup setup{
	    .model = model,
	    .increment = increment,
	    .params = params,
	    .gain = {.start = 0x1p30f, .end = 0x1p30f},
	    .band_limit = true,
	    .state = &osc,
	};
	const std::array<WarperSetup, 2> warpers{
	    WarperSetup{.type = ratio > 0.f ? WarpType::SYNC : WarpType::OFF,
	                .ratio = {ratio, ratio},
	                .params = {.timbre = {0, 0}, .colour = {0, 0}, .shape = {0, 0}},
	                .state = &warp},
	    WarperSetup{}};
	std::vector<int32_t> out;
	std::vector<int32_t> block(analog::kMaxBlock + 4);
	uint32_t random = 5;
	for (int done = 0; done < total;) {
		random = (random * 1664525u) + 1013904223u;
		const int n = std::min(1 + static_cast<int>((random >> 8) % analog::kMaxBlock), total - done);
		// The master reads sample s at (s + 1) · increment: a wrap in the block's first sample if that's below it
		if (restarts_first != nullptr && static_cast<uint32_t>(done + 1) * increment < increment) {
			(*restarts_first)++;
		}
		render({&setup, nullptr}, warpers, n, block);
		out.insert(out.end(), block.begin(), block.begin() + n);
		done += n;
	}
	return out;
}

/// The most two renders differ by, in Q31 steps
int64_t most_apart(const std::vector<int32_t>& a, const std::vector<int32_t>& b) {
	int64_t worst = 0;
	for (size_t i = 0; i < std::min(a.size(), b.size()); i++) {
		worst = std::max(worst, std::abs(static_cast<int64_t>(a[i]) - static_cast<int64_t>(b[i])));
	}
	return worst;
}

/// Oscillator @p model (controls @p params) synced in phase at whole-number @p ratio, against the same oscillator on
/// its own at @p ratio times the pitch, the most they differ by. Every restart then lands where the free oscillator
/// would wrap anyway, so the two are the same wave: band limited the same, but for rounding
int64_t synced_against_free(Model model, const BlockParams& params, uint32_t increment, int ratio,
                            int* restarts_first = nullptr) {
	constexpr int kTotal = 20000;
	const std::vector<int32_t> synced =
	    play(model, params, increment, static_cast<float>(ratio), kTotal, restarts_first);
	const std::vector<int32_t> free = play(model, params, increment * static_cast<uint32_t>(ratio), 0.f, kTotal);
	const int64_t worst = most_apart(synced, free);
	if (std::getenv("VA_SPEC_WORST") != nullptr) {
		std::fprintf(stderr, "synced against free: model %d ratio %d increment %08x: %lld\n", static_cast<int>(model),
		             ratio, increment, static_cast<long long>(worst));
	}
	return worst;
}

/// In place, the discrete Fourier transform of @p x, its length a power of 2 (radix 2, decimation in time)
void fourier(std::vector<std::complex<double>>& x) {
	const size_t n = x.size();
	for (size_t i = 1, j = 0; i < n; i++) {
		size_t bit = n >> 1;
		for (; (j & bit) != 0; bit >>= 1) {
			j ^= bit;
		}
		j ^= bit;
		if (i < j) {
			std::swap(x[i], x[j]);
		}
	}
	for (size_t length = 2; length <= n; length <<= 1) {
		const std::complex<double> turn = std::polar(1., -2. * M_PI / static_cast<double>(length));
		for (size_t start = 0; start < n; start += length) {
			std::complex<double> w = 1.;
			for (size_t k = 0; k < length / 2; k++) {
				const std::complex<double> a = x[start + k];
				const std::complex<double> b = x[start + k + (length / 2)] * w;
				x[start + k] = a + b;
				x[start + k + (length / 2)] = a - b;
				w *= turn;
			}
		}
	}
}

/// How much of a render's power isn't at a harmonic of @p increment's pitch, in dB: aliasing, folded back from above
/// Nyquist to between the harmonics (the pitch is chosen so that its period isn't a whole number of samples, which
/// would land the aliases on harmonics). Over 2^16 samples after the first 4096, Blackman-Harris windowed (its side
/// lobes are 92 dB down), the 8 bins either side of each harmonic counted as it
double inharmonic_db(const std::vector<int32_t>& render, uint32_t increment) {
	constexpr size_t kN = size_t{1} << 16;
	constexpr size_t kSkip = 4096;
	std::vector<std::complex<double>> x(kN);
	for (size_t i = 0; i < kN; i++) {
		const double phase = 2. * M_PI * static_cast<double>(i) / static_cast<double>(kN);
		const double window =
		    0.35875 - (0.48829 * std::cos(phase)) + (0.14128 * std::cos(2 * phase)) - (0.01168 * std::cos(3 * phase));
		x[i] = static_cast<double>(render[kSkip + i]) * window;
	}
	fourier(x);
	const double per_harmonic = static_cast<double>(increment) * 0x1p-32 * static_cast<double>(kN); // in bins
	double total = 0;
	double between = 0;
	for (size_t bin = 1; bin < kN / 2; bin++) {
		const double power = std::norm(x[bin]);
		total += power;
		const double harmonic = std::round(static_cast<double>(bin) / per_harmonic) * per_harmonic;
		if (std::abs(static_cast<double>(bin) - harmonic) > 8.) {
			between += power;
		}
	}
	return 10. * std::log10(between / total);
}

/// inharmonic_db() of a saw synced at @p ratio of a master whose period is about 100.4 samples, or with @p ratio 0,
/// a saw on its own at @p multiple times the master's pitch: the band limiting's own aliasing, for a synced saw whose
/// every restart is near one of its own wraps, which then drops as often as that
double synced_aliasing_db(float ratio, uint32_t multiple = 1) {
	constexpr uint32_t kIncrement = 42782000u; // 100.39 samples a period
	const std::vector<int32_t> out = play(Model::SAW, {.timbre = {0, 0}, .colour = {0, 0}, .shape = {0, 0}},
	                                      ratio > 0.f ? kIncrement : kIncrement * multiple, ratio, 4096 + (1 << 16));
	const double db = inharmonic_db(out, kIncrement);
	if (std::getenv("VA_SPEC_WORST") != nullptr) {
		std::fprintf(stderr, "aliasing at ratio %g (free at %u times): %.1f dB\n", static_cast<double>(ratio), multiple,
		             db);
	}
	return db;
}

/// Whether adding a part to an output that has something in it gives what was there plus the part overwriting it
bool adds_to_its_output(const Scenario& scenario) {
	Units overwriting;
	Units adding;
	std::vector<std::vector<int32_t>> expected;
	std::vector<int32_t> block(analog::kMaxBlock + 4);
	each_block(scenario, overwriting, [&](const auto& oscillators, const auto& warpers, int n) {
		render(oscillators, warpers, n, block);
		expected.emplace_back(block.begin(), block.begin() + n);
	});
	bool same = true;
	size_t b = 0;
	each_block(scenario, adding, [&](const auto& oscillators, const auto& warpers, int n) {
		for (int k = 0; k < n; k++) {
			block[k] = 1000 * (k - 50);
		}
		render(oscillators, warpers, n, block, analog::Output::ADD);
		for (int k = 0; k < n; k++) {
			same = same && block[k] == expected[b][k] + (1000 * (k - 50));
		}
		b++;
	});
	return same;
}

/// How far core @p C's edges (C::edges()) are from the jumps its wave makes, over random settings: the most any
/// listed jump differs from the wave just after its edge less the wave just before, or the largest step the wave takes
/// between two phases 2^-16 of a cycle apart with no edge listed between them (less what its steepest slope accounts
/// for). Band limiting corrects exactly what's listed, and the reference takes the same list, so only this checks it
template <class C>
double edge_error() {
	std::mt19937 rng(7);
	std::uniform_real_distribution<float> u(-1.f, 1.f);
	double worst = 0;
	for (int trial = 0; trial < 200; trial++) {
		auto pick = [&] { return trial % 5 == 0 ? 0.f : u(rng); };
		const float timbre = pick();
		const float colour = pick();
		const float shape = std::abs(pick());
		const BlockParams params{.timbre = {timbre, timbre}, .colour = {colour, colour}, .shape = {shape, shape}};
		const typename C::Coeffs coeffs = C::coeffs(params);
		const analog::EdgeList edges = C::edges(coeffs);
		for (const analog::Edge& edge : edges) {
			const double jump = static_cast<double>(wave<C>(coeffs, edge.phase))
			                    - static_cast<double>(wave<C>(coeffs, edge.phase - 1u));
			worst = std::max(worst, std::abs(jump - static_cast<double>(edge.jump)));
		}
		constexpr uint32_t kStep = 1u << 16;
		// Per cycle: more than any core's slope (the fed back sine's reaches about 120 at full feedback), and over a
		// step far less than a jump
		constexpr double kSteepest = 256.;
		for (uint64_t phase = 0; phase < (uint64_t{1} << 32); phase += kStep) {
			const auto from = static_cast<uint32_t>(phase);
			const bool listed = std::ranges::any_of(edges, [&](const analog::Edge& edge) {
				return edge.phase - from - 1u < kStep;
			}); // in (from, from + step]
			if (!listed) {
				const double step = std::abs(static_cast<double>(wave<C>(coeffs, from + kStep))
				                             - static_cast<double>(wave<C>(coeffs, from)));
				worst = std::max(worst, step - (kSteepest * 0x1p-16));
			}
		}
	}
	return worst;
}

/// Core @p C's level (RMS over a cycle) at @p timbre, @p colour and @p shape
template <class C>
double level(float timbre, float colour, float shape) {
	const BlockParams params{.timbre = {timbre, timbre}, .colour = {colour, colour}, .shape = {shape, shape}};
	const typename C::Coeffs coeffs = C::coeffs(params);
	constexpr uint32_t kStep = 1u << 18;
	double sum = 0;
	for (uint64_t phase = 0; phase < (uint64_t{1} << 32); phase += kStep) {
		const double value = wave<C>(coeffs, static_cast<uint32_t>(phase));
		sum += value * value;
	}
	return std::sqrt(sum * static_cast<double>(kStep) * 0x1p-32);
}

/// Whether for_each_crossing() finds just the samples at which a ramp passes an edge, and how far past it each is,
/// as stepping the ramp a sample at a time does: for increments from 1 to just under Nyquist, over random phases and
/// edges. Also whether its estimate of the steps to the next crossing is ever over (it has no way back from that)
bool crossings_match() {
	std::mt19937 rng(11);
	std::vector<uint32_t> increments{1u,          2u,          3u,          255u,        65537u,      0x00FFFFFFu,
	                                 0x01000001u, 0x15555555u, 0x2AAAAAABu, 0x40000000u, 0x7FFFFFFEu, 0x7FFFFFFFu};
	for (int i = 0; i < 3000; i++) {
		increments.push_back((rng() >> (rng() % 31)) | 1u);
	}
	bool good = true;
	for (const uint32_t increment : increments) {
		if (increment >= 0x80000000u) {
			continue;
		}
		const uint32_t per_increment = analog::driver_internal::per_increment_estimate(increment);
		for (const uint32_t y : {0u, 1u, increment - 1u, increment, increment + 1u, 0x7FFFFFFFu, 0x80000000u, ~0u,
		                         static_cast<uint32_t>(rng())}) {
			const uint64_t estimate = (static_cast<uint64_t>(y) * per_increment) >> 32;
			good = good && estimate * increment <= y;
		}
		for (int trial = 0; trial < 4; trial++) {
			const uint32_t phase = rng();
			const uint32_t edge = trial == 0 ? 0u : rng();
			const int n = 1 + static_cast<int>(rng() % 128);
			std::vector<std::pair<int32_t, uint32_t>> found;
			analog::driver_internal::for_each_crossing(n, phase, edge, increment, per_increment,
			                                           [&](int32_t k, uint32_t past) { found.emplace_back(k, past); });
			std::vector<std::pair<int32_t, uint32_t>> stepped;
			uint32_t from_edge = phase - edge;
			for (int32_t k = 0; k < n; k++) {
				from_edge += increment;
				if (from_edge < increment) { // it wrapped past the edge in this step
					stepped.emplace_back(k, from_edge);
				}
			}
			good = good && found == stepped;
		}
	}
	return good;
}

/// The most band_limit_recorded()'s corrections differ, in Q31 steps, from each step tested and corrected on its own in
/// double precision: over random phases with many steps landing on an edge, just short of one or just past it, and by
/// half a cycle or a hair either side of it, in blocks of every length with 0 to 4 edges
double recorded_crossings_error() {
	std::mt19937 rng(5);
	const std::array<uint32_t, 5> nudges{0u, 1u, ~0u, 2u, ~1u};
	const std::array<uint32_t, 5> halves{0x80000000u, 0x7FFFFFFFu, 0x80000001u, 0u, 1u};
	constexpr analog::OutputGain kGain{.start = 0x1p27f, .per_sample = 0x1p18f};
	double worst = 0;
	for (int trial = 0; trial < 20000; trial++) {
		const int n = 1 + (trial % static_cast<int>(analog::kMaxBlock));
		analog::EdgeList edges;
		for (uint32_t e = rng() % 5; e > 0; e--) {
			edges.add({.phase = static_cast<uint32_t>(rng()), .jump = static_cast<float>(rng() % 5) * 0.5f - 1.f});
		}
		std::array<uint32_t, analog::kMaxBlock> phases;
		const uint32_t start = rng();
		uint32_t before = start;
		for (uint32_t& phase : phases) { // (past n too: whatever's there must be left alone)
			const uint32_t kind = rng() % 4;
			phase = kind == 0 && edges.count != 0 ? edges.edges[rng() % edges.count].phase + nudges[rng() % 5]
			        : kind == 1                   ? before + halves[rng() % 5]
			        : kind == 2                   ? before + (rng() >> 6)
			                                      : static_cast<uint32_t>(rng());
			before = phase;
		}
		std::array<int32_t, analog::kMaxBlock> out{};
		analog::driver_internal::Corrections to{
		    .out = out.data(), .n = n, .gain = kGain, .multipliers = nullptr, .held = 0.f};
		analog::driver_internal::band_limit_recorded(to, n, start, phases.data(), edges);

		std::array<double, analog::kMaxBlock + 1> expected{}; // (the last: the sample held)
		before = start;
		for (int k = 0; k < n; k++) {
			const uint32_t now = phases[k];
			const int64_t step = static_cast<int32_t>(now - before);
			for (const analog::Edge& edge : edges) {
				// Forward it's crossed if it's in (before, now], backward in (now, before]
				const uint32_t past = step > 0 ? now - edge.phase : edge.phase - now;
				const bool crossed = step > 0 ? past < step : before - edge.phase < -step;
				if (crossed) {
					const double t = static_cast<double>(past) / static_cast<double>(std::abs(step));
					const double half_jump = (step > 0 ? 0.5 : -0.5) * edge.jump;
					expected[k] += half_jump * t * t * kGain.at(k);
					expected[k + 1] -= half_jump * (1. - t) * (1. - t) * (k + 1 < n ? kGain.at(k + 1) : 0x1p27);
				}
			}
			before = now;
		}
		for (int k = 0; k < static_cast<int>(analog::kMaxBlock); k++) {
			worst = std::max(worst, std::abs(out[k] - (k < n ? expected[k] : 0.)));
		}
		worst = std::max(worst, std::abs((to.held * 0x1p27) - expected[n]));
	}
	return worst;
}

constexpr std::array kModels{Model::SINE, Model::SAW, Model::SQUARE};
constexpr std::array kWarps{WarpType::OFF, WarpType::FM, WarpType::SYNC, WarpType::RING, WarpType::PHASE_DISTORTION};

/// A phase distortion warper's controls, the same all block
struct Distortion {
	float ratio = 1.f;
	float amount = 1.f;
	float sharpness = 0.f;
	float symmetry = 0.f;
};

/// Where an oscillator of core @p model is read under @p distortion, over @p total samples at @p increment in blocks of
/// @p length, both it and the bends from phase 0
std::vector<uint32_t> distorted_phases(Model model, const Distortion& distortion, uint32_t increment, int total,
                                       int length) {
	UnitState bends = UnitState::starting_at(0);
	const WarperSetup warper{.type = WarpType::PHASE_DISTORTION,
	                         .ratio = {distortion.ratio, distortion.ratio},
	                         .params = {.timbre = {distortion.symmetry, distortion.symmetry},
	                                    .colour = {distortion.amount, distortion.amount},
	                                    .shape = {distortion.sharpness, distortion.sharpness}},
	                         .state = &bends};
	alignas(16) std::array<uint32_t, analog::kMaxBlock> offsets;
	std::vector<uint32_t> read;
	uint32_t phase = 0;
	while (static_cast<int>(read.size()) < total) {
		analog::PhaseDistortionWarp::render(warper, model, phase, increment, length, 1.f / static_cast<float>(length),
		                                    offsets.data());
		for (int k = 0; k < length; k++) {
			phase += increment;
			read.push_back(phase + offsets[k]);
		}
	}
	return read;
}

/// The function PhaseDistortionWarp describes at phase @p x, in cycles, for @p distortion at a pitch low enough to
/// leave its sharpness alone
double distorted(double x, Model model, const Distortion& distortion) {
	auto centred = [](double cycles) { return cycles - std::floor(cycles + 0.5); }; // −½ to ½
	const double u = 2. * centred(x + (model == Model::SQUARE ? 0.25 : 0.));
	const double lean = u * (1. - u * u) * (1. - 3. * u * u / 7.);
	const double h = x + (distortion.amount * distortion.symmetry * 0.37 * lean);
	const double theta = centred(distortion.ratio * h);
	const double width = std::pow(1. - (distortion.sharpness * (1. - std::sqrt(0.125))), 2.);
	const double v = std::clamp(2. * theta / width, -1., 1.);
	const double step = v * (15. - 10. * v * v + 3. * std::pow(v, 4.)) / 16.;
	return h + (0.94 * distortion.amount / std::max<double>(distortion.ratio, 0.25) * (step - theta));
}

/// The settings to check it at
std::vector<Distortion> distortions() {
	std::vector<Distortion> all;
	for (const float ratio : {0.1f, 0.5f, 1.f, 2.f, 2.37f, 5.f, 32.f}) {
		for (const float amount : {0.1f, 0.7f, 1.f}) {
			for (const float sharpness : {0.f, 0.5f, 1.f}) {
				for (const float symmetry : {0.f, 0.4f, -1.f, 1.f}) {
					all.push_back({ratio, amount, sharpness, symmetry});
				}
			}
		}
	}
	return all;
}

/// The most, in cycles, the engine's phases are from distorted()'s over all the settings
double distortion_error(Model model) {
	constexpr uint32_t kIncrement = 1234567u; // 12.7 Hz: a bend at 32 a cycle still takes 13 samples at its sharpest
	double worst = 0.;
	for (const Distortion& distortion : distortions()) {
		const std::vector<uint32_t> read = distorted_phases(model, distortion, kIncrement, 4096, 64);
		double phase = 0; // whole cycles and all, as a ratio between whole numbers has its bends elsewhere in each
		for (const uint32_t at : read) {
			phase += kIncrement * 0x1p-32;
			const double wanted = distorted(phase, model, distortion);
			const double apart = (at * 0x1p-32) - wanted;
			worst = std::max(worst, std::abs(apart - std::round(apart)));
		}
	}
	if (std::getenv("VA_SPEC_WORST") != nullptr) {
		std::fprintf(stderr, "distortion error %g\n", worst);
	}
	return worst;
}

/// The furthest back, in cycles, a sample is read from the one before it, over all the settings at several pitches
double furthest_back() {
	double worst = 0.;
	for (const uint32_t increment : {2678000u, 10713000u, 42850000u, 171400000u, 685600000u}) { // 27.5 Hz to 7 kHz
		for (const Distortion& distortion : distortions()) {
			uint32_t previous = 0;
			for (const uint32_t at : distorted_phases(Model::SAW, distortion, increment, 4096, 128)) {
				worst = std::max(worst, -static_cast<double>(static_cast<int32_t>(at - previous)) * 0x1p-32);
				previous = at;
			}
		}
	}
	if (std::getenv("VA_SPEC_WORST") != nullptr) {
		std::fprintf(stderr, "furthest back %g\n", worst);
	}
	return worst;
}

/// Oscillator @p model at @p increment under @p distortion, from phase 0, for @p total samples in blocks of @p length
std::vector<int32_t> play_distorted(Model model, const Distortion& distortion, uint32_t increment, int total,
                                    int length = 100, WarpType type = WarpType::PHASE_DISTORTION) {
	UnitState osc = UnitState::starting_at(0);
	UnitState bends = UnitState::starting_at(0);
	const OscillatorSetup setup{
	    .model = model,
	    .increment = increment,
	    .params = {.timbre = {0, 0}, .colour = {0, 0}, .shape = {0, 0}},
	    .gain = {.start = 0x1p30f, .end = 0x1p30f},
	    .band_limit = true,
	    .state = &osc,
	};
	const std::array<WarperSetup, 2> warpers{
	    WarperSetup{.type = type,
	                .ratio = {distortion.ratio, distortion.ratio},
	                .params = {.timbre = {distortion.symmetry, distortion.symmetry},
	                           .colour = {distortion.amount, distortion.amount},
	                           .shape = {distortion.sharpness, distortion.sharpness}},
	                .state = &bends},
	    WarperSetup{}};
	std::vector<int32_t> out;
	std::vector<int32_t> block(analog::kMaxBlock + 4);
	while (static_cast<int>(out.size()) < total) {
		render({&setup, nullptr}, warpers, length, block);
		out.insert(out.end(), block.begin(), block.begin() + length);
	}
	return out;
}

/// A render's mean, over the full scale it was played at
double mean(const std::vector<int32_t>& samples, int from, int count) {
	double sum = 0;
	for (int i = from; i < from + count; i++) {
		sum += samples[i];
	}
	return sum / count * 0x1p-30;
}

/// For synced_against_free(): masters about 56.3 samples a period (its restarts land part way into their samples, the
/// rounding either way), exactly 64 (on a sample: the phase gets to exactly where the edge is) and 5.3 (fast). Each
/// with few enough bits that its multiples are exact as floats, as the engine works out a ratio's increment in float
constexpr uint32_t kSyncOdd = 0x01234500u;
constexpr uint32_t kSyncExact = 1u << 26;
constexpr uint32_t kSyncFast = 0x30000000u;

/// Oscillators to sync: one edge (a saw), two (a saw's second jump from timbre; a square's rise and fall), none (a
/// sine: only the restart's own jump). A pulse 0.05 of a cycle wide, and a saw's second jump 0.1 into its cycle, have
/// an edge so soon after 0 that at the fast master's pitch the phase can cross it in the restart's step after the
/// restart
const std::array<std::pair<Model, BlockParams>, 8> kSyncedOscillators{{
    {Model::SAW, {.timbre = {0, 0}, .colour = {0, 0}, .shape = {0, 0}}},
    {Model::SAW, {.timbre = {0.3f, 0.3f}, .colour = {0, 0}, .shape = {0.5f, 0.5f}}},
    {Model::SAW, {.timbre = {1.f, 1.f}, .colour = {0, 0}, .shape = {0, 0}}},
    {Model::SQUARE, {.timbre = {0, 0}, .colour = {0, 0}, .shape = {0, 0}}},
    {Model::SQUARE, {.timbre = {-0.4f, -0.4f}, .colour = {0.3f, 0.3f}, .shape = {0, 0}}},
    {Model::SQUARE, {.timbre = {-1.f, -1.f}, .colour = {0, 0}, .shape = {0, 0}}},
    {Model::SINE, {.timbre = {0, 0}, .colour = {0, 0}, .shape = {0, 0}}},
    {Model::SINE, {.timbre = {0, 0}, .colour = {0.6f, 0.6f}, .shape = {0.7f, 0.7f}}},
}};

} // namespace

// clang-format off
describe va_part("Virtual analog part", $ {
	context("a pair", _ {
		it("renders every warp on every core as the reference, band limited or not", _ {
			for (const Model model : kModels) {
				for (const WarpType warp : kWarps) {
					for (const bool band_limited : {false, true}) {
						// The second pair another core with another warp, so each is rendered both overwriting the
						// output and adding to it
						const Model other = kModels[(static_cast<size_t>(model) + 1) % kModels.size()];
						const WarpType other_warp = kWarps[(static_cast<size_t>(warp) + 1) % kWarps.size()];
						expect(worst_difference({.models = {model, other}, .warps = {warp, other_warp},
						                         .band_limited = band_limited}))
						    .to_be_less_than(kRounding);
						expect(worst_difference({.models = {other, model}, .warps = {other_warp, warp},
						                         .band_limited = band_limited}))
						    .to_be_less_than(kRounding);
					}
				}
			}
		});
		it("renders them with the cores' and the warpers' controls up", _ {
			for (const Model model : kModels) {
				for (const WarpType warp : kWarps) {
					expect(worst_difference({.models = {model, model}, .warps = {warp, warp}, .shaped = true}))
					    .to_be_less_than(kRounding);
					expect(worst_difference({.models = {model, model}, .warps = {warp, warp}, .feedback = true}))
					    .to_be_less_than(kRounding);
				}
			}
		});
		it("carries on as its warper goes off and on and its oscillator goes silent", _ {
			for (const Model model : kModels) {
				for (const WarpType warp : {WarpType::FM, WarpType::SYNC, WarpType::RING, WarpType::PHASE_DISTORTION}) {
					const WarpType other = warp == WarpType::FM ? WarpType::SYNC : WarpType::FM;
					expect(worst_difference({.models = {model, model}, .warps = {warp, other}, .switching = true}))
					    .to_be_less_than(kRounding);
					expect(worst_difference({.models = {model, model}, .warps = {warp, other}, .silencing = true}))
					    .to_be_less_than(kRounding);
					expect(worst_difference({.models = {model, model}, .warps = {warp, other}, .shaped = true,
					                         .switching = true, .silencing = true}))
					    .to_be_less_than(kRounding);
				}
			}
		});
		it("adds to its output what it would overwrite it with", _ {
			for (const Model model : kModels) {
				expect(adds_to_its_output({.models = {model, Model::SINE}, .warps = {WarpType::FM, WarpType::OFF}}))
				    .to_be_true();
				expect(adds_to_its_output({.models = {model, Model::SAW}, .warps = {WarpType::SYNC, WarpType::RING},
				                           .silencing = true}))
				    .to_be_true();
			}
		});
	});

	context("FM", _ {
		it("band limits light FM, its crossings far apart", _ {
			for (const Model model : {Model::SAW, Model::SQUARE}) {
				expect(worst_difference({.models = {model, model}, .light = true})).to_be_less_than(kRounding);
				expect(worst_difference({.models = {model, model}, .shaped = true, .light = true}))
				    .to_be_less_than(kRounding);
			}
		});
		it("band limits deep FM, the phase running backwards and crossing edges at most steps", _ {
			for (const Model model : kModels) {
				expect(worst_difference({.models = {model, model}, .deep = true})).to_be_less_than(kRounding);
				expect(worst_difference({.models = {model, model}, .feedback = true, .deep = true}))
				    .to_be_less_than(kRounding);
			}
		});
	});

	context("sync", _ {
		it("sounds at the oscillator's pitch, whatever the ratio", _ {
			for (const float ratio : {1.5f, 2.37f, 3.f}) {
				expect(synced_period_error(ratio)).to_be_less_than(1e-3);
			}
		});
		// Two oracles that don't go through reference_pair(): at a whole-number ratio in phase every restart lands where
		// the oscillator would have wrapped anyway, so synced it must be the oscillator on its own. A restart's step then
		// holds an edge right by the restart, before it, at it or after it, as the rounding falls; with a period of
		// exactly 64 samples, exactly at the point the phase had got to
		it("at ratio 1 in phase, is the oscillator on its own", _ {
			int restarts_first = 0;
			for (const auto& [model, params] : kSyncedOscillators) {
				for (const uint32_t increment : {kSyncOdd, kSyncExact, kSyncFast}) {
					expect(synced_against_free(model, params, increment, 1, &restarts_first)).to_be_less_than(kRounding);
				}
			}
			expect(restarts_first).to_be_greater_than(0); // (some of them in a block's first sample)
		});
		it("at ratios 2 and 3 in phase, is the oscillator on its own at that many times the pitch", _ {
			int restarts_first = 0;
			for (const auto& [model, params] : kSyncedOscillators) {
				for (const int ratio : {2, 3}) {
					for (const uint32_t increment : {kSyncOdd, kSyncExact}) {
						expect(synced_against_free(model, params, increment, ratio, &restarts_first))
						    .to_be_less_than(kRounding);
					}
				}
				// A master above an eighth of the sample rate: restarts every few samples, several in a vector
				expect(synced_against_free(model, params, kSyncFast / 2, 2, &restarts_first)).to_be_less_than(kRounding);
			}
			expect(restarts_first).to_be_greater_than(0);
		});
		it("aliases no more than a free saw, its restarts just after or just before its own wraps", _ {
			// Near 2 and 3, just after the oscillator's own wraps (which went uncorrected) and just before
			for (const float ratio : {2.001f, 1.999f, 3.0004f, 2.9996f}) {
				const auto multiple = static_cast<uint32_t>(std::lround(ratio));
				expect(synced_aliasing_db(ratio)).to_be_less_than(synced_aliasing_db(0.f, multiple) + 1.);
			}
		});
		it("restarts under a master that wraps several times in 8 samples", _ {
			for (const Model model : kModels) {
				expect(worst_difference({.models = {model, model}, .warps = {WarpType::SYNC, WarpType::SYNC},
				                         .fast = true}))
				    .to_be_less_than(kRounding);
				expect(worst_difference({.models = {model, model}, .warps = {WarpType::SYNC, WarpType::SYNC},
				                         .shaped = true, .fast = true}))
				    .to_be_less_than(kRounding);
				// An edge so soon after 0 that the phase crosses it in a restart's step, after the restart
				expect(worst_difference({.models = {model, model}, .warps = {WarpType::SYNC, WarpType::SYNC},
				                         .fast = true, .early = true}))
				    .to_be_less_than(kRounding);
			}
		});
	});

	context("phase distortion", _ {
		it("reads its oscillator at the function it describes", _ {
			// (An error in the lean counts up to 15 times over in the sharpest bend)
			expect(distortion_error(Model::SAW)).to_be_less_than(3e-3);
			expect(distortion_error(Model::SQUARE)).to_be_less_than(3e-3);
		});
		it("never runs backwards, but for a rounding", _ {
			expect(furthest_back()).to_be_less_than(0x1p-14);
		});
		it("is the oscillator on its own at no amount, its bends moving on in step for when it's up", _ {
			for (const Model model : kModels) {
				const Distortion none{.ratio = 3.f, .amount = 0.f, .sharpness = 1.f, .symmetry = 1.f};
				expect(most_apart(play_distorted(model, none, kSyncOdd, 5000),
				                  play_distorted(model, none, kSyncOdd, 5000, 100, WarpType::OFF)))
				    .to_equal(0);
			}
		});
		it("is the same wave whatever the blocks' length", _ {
			for (const Model model : kModels) {
				const Distortion some{.ratio = 2.f, .amount = 0.8f, .sharpness = 0.6f, .symmetry = 0.5f};
				const std::vector<int32_t> whole = play_distorted(model, some, kSyncOdd, 5120, 128);
				for (const int length : {1, 7, 16, 33}) {
					expect(most_apart(play_distorted(model, some, kSyncOdd, 5120, length), whole))
					    .to_be_less_than(kRounding);
				}
			}
		});
		it("repeats every cycle at a whole number of bends", _ {
			for (const Model model : kModels) {
				for (const float ratio : {1.f, 2.f, 5.f}) {
					const std::vector<int32_t> out =
					    play_distorted(model, {ratio, 1.f, 0.7f, -0.6f}, 1u << 24, 4096); // 256 samples a cycle
					const std::vector<int32_t> next(out.begin() + 512, out.end());
					const std::vector<int32_t> first(out.begin() + 256, out.end() - 256);
					expect(most_apart(first, next)).to_be_less_than(kRounding);
				}
			}
		});
		it("gives a sine or a saw no DC", _ {
			for (const Model model : {Model::SINE, Model::SAW}) {
				for (const float ratio : {1.f, 2.f, 3.f}) {
					for (const float symmetry : {0.f, 1.f, -0.5f}) {
						const std::vector<int32_t> out =
						    play_distorted(model, {ratio, 1.f, 0.5f, symmetry}, 1u << 22, 4096); // 1024 a cycle
						expect(std::abs(mean(out, 1024, 2048))).to_be_less_than(2e-3);
					}
				}
			}
		});
		it("keeps whole bends in step with the oscillator through a glide from any pitch", _ {
			for (const float ratio : {1.f, 11.f, 16.f, 32.f}) {
				UnitState bends = UnitState::starting_at(0);
				uint32_t phase = 0;
				for (uint32_t increment = 0x7FFFFFFFu; increment > 1000000u; increment -= increment / 16) {
					analog::PhaseDistortionWarp::advance(
					    bends, analog::PhaseDistortionWarp::increment(increment, {ratio, ratio}), 128);
					phase += increment * 128;
				}
				expect(bends.phase).to_equal(phase * static_cast<uint32_t>(ratio));
			}
		});
		it("leaves a plain square's edges with whole bends, and moves them with symmetry", _ {
			const std::vector<int32_t> plain = play_distorted(Model::SQUARE, {.amount = 0.f}, 1u << 22, 4096);
			const std::vector<int32_t> bent = play_distorted(Model::SQUARE, {.ratio = 2.f, .sharpness = 1.f}, 1u << 22, 4096);
			expect(std::abs(mean(bent, 1024, 2048) - mean(plain, 1024, 2048))).to_be_less_than(2e-3);
			const std::vector<int32_t> leant = play_distorted(Model::SQUARE, {.symmetry = 1.f}, 1u << 22, 4096);
			expect(std::abs(mean(leant, 1024, 2048))).to_be_greater_than(0.2);
		});
		it("aliases little on a sine at any pitch, its bends gentler the higher it is", _ {
			for (const uint32_t increment : {21463000u, 86031000u, 344110000u}) { // about 220 Hz, 880 Hz and 3.5 kHz
				for (const float ratio : {1.f, 2.f, 5.f, 16.f}) {
					for (const float symmetry : {0.f, 0.5f}) {
						const double db = inharmonic_db(
						    play_distorted(Model::SINE, {ratio, 1.f, 1.f, symmetry}, increment, 4096 + (1 << 16)), increment);
						if (std::getenv("VA_SPEC_WORST") != nullptr) {
							std::fprintf(stderr, "distorted sine %08x ratio %g symmetry %g: %.1f dB\n", increment,
							             static_cast<double>(ratio), static_cast<double>(symmetry), db);
						}
						expect(db).to_be_less_than(-45.);
					}
				}
			}
		});
	});

	context("ring", _ {
		it("keeps the carrier's level at every depth, against a sine unrelated to it", _ {
			// Unscaled, a sine times an unrelated sine has half the power, and halfway (½ + ½ sine) ⅜: g makes up
			// both, so the level's the carrier's from none (where g is 1, and the carrier is as it was) to full
			expect(ring_level(0.f)).to_be_between(0.9999, 1.0001);
			for (const float depth : {0.1f, 0.25f, 0.5f, 2.f / 3.f, 0.9f, 1.f}) {
				expect(ring_level(depth)).to_be_between(0.98, 1.02);
			}
		});
		it("multiplies by the warper's sine alone at full depth", _ {
			// Only the sidebands are left: a sine carrier times a sine is two sines, at their sum and difference
			// pitches, and nothing at the carrier's
			expect(ring_carrier_left(1.f)).to_be_less_than(1e-3);
		});
	});

	context("crossings", _ {
		it("are found on a ramp exactly, at any pitch", _ {
			expect(crossings_match()).to_be_true();
		});
		it("are found and corrected at any phases, on an edge or half a cycle apart, in a block of any length", _ {
			expect(recorded_crossings_error()).to_be_less_than(kRounding);
		});
	});

	context("levels", _ {
		// The cores scale themselves back to their plain wave's loudness as their controls move (their coeffs()), by
		// reciprocal square root estimates: the reference takes the same coeffs, so only these check them
		it("keep a saw's level as its ramp bends or its second jump sweeps, and near it with both", _ {
			const double plain = level<analog::SawCore>(0.f, 0.f, 0.f);
			expect(plain).to_be_between(0.5773, 0.5774); // 1/√3
			for (const float setting : {-1.f, -0.6f, -0.2f, -0.05f, 0.05f, 0.2f, 0.6f, 1.f}) {
				expect(level<analog::SawCore>(setting, 0.f, 0.f) / plain).to_be_between(0.999, 1.001);
				expect(level<analog::SawCore>(0.f, 0.f, std::abs(setting)) / plain).to_be_between(0.999, 1.001);
				// (Both at once, the sum's power is worked out as if the ramps were straight: within 1.5 dB)
				expect(level<analog::SawCore>(setting, 0.f, 1.f) / plain).to_be_between(0.84, 1.06);
			}
		});
		it("keep a pulse's level as its body moves, up to the most it boosts", _ {
			for (const float timbre : {-1.f, -0.5f, 0.f, 0.5f, 1.f}) {
				const double pulse = level<analog::SquareCore>(timbre, 0.f, 0.f);
				for (const float colour : {-1.f, -0.5f, -0.2f, 0.2f, 0.5f, 1.f}) {
					const double bodied = level<analog::SquareCore>(timbre, colour, 0.f);
					// At its level, or short of it where that would take more than kMaxBoost
					expect(bodied / pulse).to_be_less_than(1.001);
					const analog::SquareCore::Coeffs coeffs =
					    analog::SquareCore::coeffs({.timbre = {timbre, timbre}, .colour = {colour, colour}, .shape = {}});
					const double boost = (coeffs.rows[0] - coeffs.rows[1]) / 2.; // its pulse's half height: the scale
					if (boost < analog::SquareCore::kMaxBoost - 1e-3) {
						expect(bodied / pulse).to_be_greater_than(0.999);
					}
				}
			}
		});
	});

	context("edges", _ {
		it("are the jumps a core's wave makes, all of them", _ {
			expect(edge_error<analog::SawCore>()).to_be_less_than(1e-5);
			expect(edge_error<analog::SquareCore>()).to_be_less_than(1e-5);
			expect(edge_error<analog::SineCore>()).to_be_less_than(1e-5);
			expect(edge_error<analog::FeedbackSineCore>()).to_be_less_than(1e-5);
		});
	});
});

CPPSPEC_SPEC(va_part)
