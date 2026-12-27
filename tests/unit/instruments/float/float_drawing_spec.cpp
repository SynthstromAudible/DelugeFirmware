#include "instruments/float/drawing/resonator_drawing.h"
#include "instruments/float/drawing/warp_drawing.h"
#include "instruments/float/drawing/wfm_drawing.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>

#include "plugin/types/engine_drawing.h"
#include "support/matchers/value_matchers.h"
#include <cppspec.hpp>
import deluge.instruments.modern.audio.rows;
import deluge.instruments.modern.state;
import deluge.dsp.fp.warp;

using namespace deluge::instruments::fp;
using namespace deluge::instruments::modern::audio::rows;
using namespace deluge::instruments::modern::state;
namespace warp = deluge::dsp::fp::warp;

namespace {

constexpr std::size_t kSamples = 96;

/// The warp row's values: both oscillators in the mix, every slot at @p depth and wet @p wet.
std::array<float, kWarpParamCount> warp_values(float depth, float wet) {
	std::array<float, kWarpParamCount> v{};
	v[static_cast<std::size_t>(WarpParam::Osc1Level)] = 1.f;
	v[static_cast<std::size_t>(WarpParam::Osc2Level)] = 1.f;
	v[static_cast<std::size_t>(WarpParam::Osc2Transpose)] = 7.f;
	for (std::size_t s = 0; s < 4; ++s) {
		v[static_cast<std::size_t>(WarpParam::Slot1aDepth) + s] = depth;
		v[static_cast<std::size_t>(WarpParam::Slot1aWet) + s] = wet;
	}
	return v;
}

/// A sound whose oscillators are @p shape with slot A in @p a and slot B in @p b.
WarpRow::Sound warp_sound(warp::Shape shape, warp::Mode a, warp::Mode b) {
	WarpRow::Sound s;
	for (auto& o : s.osc) {
		o.shape = shape;
		o.slots[0].mode = a;
		o.slots[1].mode = b;
	}
	return s;
}

float largest_difference(std::span<const float> a, std::span<const float> b) {
	float d = 0.f;
	for (std::size_t i = 0; i < a.size(); ++i) {
		d = std::max(d, std::abs(a[i] - b[i]));
	}
	return d;
}

float rms(std::span<const float> x) {
	float sum = 0.f;
	for (const float v : x) {
		sum += v * v;
	}
	return std::sqrt(sum / static_cast<float>(x.size()));
}

constexpr float kDegrees = 180.f / std::numbers::pi_v<float>;

} // namespace

// clang-format off
describe float_drawing("the float engines' drawing data", ${
	before_all([] { WarpRow::prepare(); });

	it("gives the dry cycle when every slot depth is 0", _ {
		const auto values = warp_values(0.f, 1.f);
		constexpr std::array<std::array<warp::Mode, 2>, 2> kPairs{{{warp::Mode::FM_PHASE, warp::Mode::AM},
		                                                           {warp::Mode::FM_LINEAR, warp::Mode::PW_HARMONIC}}};
		for (const auto& pair : kPairs) {
			const auto sound = warp_sound(warp::Shape::SAW, pair[0], pair[1]);
			for (uint8_t osc = 0; osc < 2; ++osc) {
				std::array<float, kSamples> live{};
				std::array<float, kSamples> dry{};
				drawing::warp_cycles(sound, values, osc, live, dry);
				to_be_at_most(expect(largest_difference(live, dry)), 1e-6f);
				expect(rms(dry)).to_be_greater_than(0.1f);
			}
		}
	});

	it("gives the dry cycle at wet 0 whatever the mode", _ {
		const auto values = warp_values(1.f, 0.f);
		for (uint8_t m = 1; m <= static_cast<uint8_t>(warp::Mode::SCAN); ++m) {
			const auto sound = warp_sound(warp::Shape::TRIANGLE, static_cast<warp::Mode>(m), warp::Mode::OFF);
			std::array<float, kSamples> live{};
			std::array<float, kSamples> dry{};
			drawing::warp_cycles(sound, values, 0, live, dry);
			to_be_at_most(expect(largest_difference(live, dry)), 1e-6f);
		}
	});

	it("keeps every sample within ±1", _ {
		for (const float depth : {0.f, 0.5f, 1.f}) {
			const auto values = warp_values(depth, 1.f);
			for (uint8_t m = 0; m <= static_cast<uint8_t>(warp::Mode::SCAN); ++m) {
				for (const auto shape : {warp::Shape::SAW, warp::Shape::PULSE}) {
					const auto sound = warp_sound(shape, static_cast<warp::Mode>(m), warp::Mode::DRIVE);
					std::array<float, kSamples> live{};
					std::array<float, kSamples> dry{};
					drawing::warp_cycles(sound, values, 1, live, dry);
					for (std::size_t i = 0; i < kSamples; ++i) {
						expect(std::isfinite(live[i])).to_be_true();
						to_be_at_most(expect(std::abs(live[i])), 1.f);
						to_be_at_most(expect(std::abs(dry[i])), 1.f);
					}
				}
			}
		}
	});

	it("changes the cycle when a slot is deep", _ {
		const auto sound = warp_sound(warp::Shape::SAW, warp::Mode::FOLD, warp::Mode::OFF);
		const auto values = warp_values(1.f, 1.f);
		std::array<float, kSamples> live{};
		std::array<float, kSamples> dry{};
		drawing::warp_cycles(sound, values, 0, live, dry);
		expect(largest_difference(live, dry)).to_be_greater_than(0.2f);
	});

	it("reads a flat row at angle 0", _ {
		const auto sound = warp_sound(warp::Shape::WAVETABLE_2D, warp::Mode::OFF, warp::Mode::OFF);
		std::array<drawing::TablePoint, 32> points{};
		drawing::warp_table_read(sound, 0, 0.3f, 0.f, points);
		for (const auto& p : points) {
			expect(p.frame).to_be_within(1e-6f).of(0.3f);
		}
		expect(points.front().x).to_be_within(1e-6f).of(0.f);
		expect(points.back().x).to_be_within(1e-6f).of(1.f);
	});

	it("reads the frame position plus u·sin θ, mirrored", _ {
		const auto sound = warp_sound(warp::Shape::WAVETABLE_2D, warp::Mode::OFF, warp::Mode::OFF);
		std::array<drawing::TablePoint, 32> points{};
		drawing::warp_table_read(sound, 0, 0.45f, 0.7f * kDegrees, points);
		expect(points.front().frame).to_be_within(1e-4f).of(0.45f - (0.5f * std::sin(0.7f)));
		expect(points.front().x).to_be_within(1e-4f).of(0.5f - (0.5f * std::cos(0.7f)));
		expect(points.back().frame).to_be_within(1e-4f).of(0.45f + (0.5f * std::sin(0.7f)));
		// Past the back edge the read mirrors: 0.1 − ½·sin 1.2 is −0.366, read at 0.366
		drawing::warp_table_read(sound, 0, 0.1f, 1.2f * kDegrees, points);
		expect(points.front().frame).to_be_within(1e-4f).of((0.5f * std::sin(1.2f)) - 0.1f);
	});

	it("reads a flat table at its position whatever the angle", _ {
		const auto sound = warp_sound(warp::Shape::WAVETABLE, warp::Mode::OFF, warp::Mode::OFF);
		std::array<drawing::TablePoint, 8> points{};
		drawing::warp_table_read(sound, 1, 0.6f, 45.f, points);
		for (const auto& p : points) {
			expect(p.frame).to_be_within(1e-6f).of(0.6f);
		}
	});

	it("maps the phase depth from op 2 to op 1 into its grid cell", _ {
		std::array<float, kWfmParamCount> values{};
		values[kWfmPhaseDepthBase + (6 * 1) + 0] = 0.4f;
		values[wfm_op_param(0, WfmOpParam::Output)] = 0.8f;
		std::array<float, 36> depth{};
		std::array<float, 6> output{};
		uint8_t carriers = 0;
		drawing::wfm_grid(values, depth, output, carriers);
		expect(depth[6]).to_equal(0.4f);
		expect(depth[1]).to_equal(0.f);
		expect(output[0]).to_equal(0.8f);
		expect(static_cast<int>(carriers)).to_equal(1);
	});

	it("bends the carrier's cycle by its edge", _ {
		WfmRow::Sound sound; // ops 1 and 2 on, sines, 2 into 1
		std::array<float, kWfmParamCount> values{};
		for (std::size_t k = 0; k < 2; ++k) {
			values[wfm_op_param(k, WfmOpParam::Coarse)] = 1.f;
			values[wfm_op_param(k, WfmOpParam::Mod)] = 1.f;
		}
		values[kWfmPhaseDepthBase + (6 * 1) + 0] = 0.6f;
		std::array<float, kSamples> with{};
		std::array<float, kSamples> without{};
		drawing::wfm_edge_cycles(sound, values, 1, 0, with, without);
		expect(largest_difference(with, without)).to_be_greater_than(0.2f);
		expect(without[kSamples / 4]).to_be_within(0.02f).of(1.f); // op 1 alone: a sine at the note
		values[kWfmPhaseDepthBase + (6 * 1) + 0] = 0.f;
		drawing::wfm_edge_cycles(sound, values, 1, 0, with, without);
		to_be_at_most(expect(largest_difference(with, without)), 1e-6f);
	});

	it("rings a string down over time", _ {
		std::array<float, kResonatorParamCount> values{};
		values[kResonatorDecay] = 1.f;
		values[kResonatorBrightness] = 0.5f;
		values[kResonatorPosition] = 0.3f;
		std::array<float, 64> early{};
		std::array<float, 64> late{};
		drawing::resonator_string(values, 0.01f, 1.f, early);
		drawing::resonator_string(values, 2.f, 1.f, late);
		expect(rms(early)).to_be_greater_than(0.1f);
		expect(rms(late)).to_be_less_than(rms(early) * 0.01f);
		expect(early.front()).to_be_within(1e-6f).of(0.f); // the bridges hold the ends
		expect(early.back()).to_be_within(1e-6f).of(0.f);
		for (const float x : early) {
			to_be_at_most(expect(std::abs(x)), 1.f);
		}
	});

	it("places the −60 dB point along the decay's range", _ {
		std::array<float, kResonatorParamCount> values{};
		values[kResonatorDecay] = 0.05f;
		expect(drawing::resonator_decay_point(values)).to_be_within(1e-5f).of(0.f);
		values[kResonatorDecay] = 30.f;
		expect(drawing::resonator_decay_point(values)).to_be_within(1e-5f).of(1.f);
		values[kResonatorDecay] = 1.f;
		const float one = drawing::resonator_decay_point(values);
		values[kResonatorDecay] = 4.f;
		expect(drawing::resonator_decay_point(values)).to_be_greater_than(one);
	});

	it("names each float engine's drawings: a slot depth turns the cycle, a WFM position depth its signed depth", _ {
		using deluge::plugin::DrawingKind;
		const auto kind = [](DrawingKind k) { return static_cast<int>(k); };
		expect(kind(drawing::warp_overview())).to_equal(kind(DrawingKind::CyclePair));
		expect(kind(drawing::warp_drawing_for(static_cast<uint32_t>(WarpParam::Slot2bDepth))))
		    .to_equal(kind(DrawingKind::TurnedCycle));
		expect(kind(drawing::warp_drawing_for(static_cast<uint32_t>(WarpParam::Cutoff))))
		    .to_equal(kind(DrawingKind::None));
		expect(kind(drawing::wfm_overview())).to_equal(kind(DrawingKind::OpGrid));
		expect(kind(drawing::wfm_drawing_for(kWfmPositionDepthBase + (6 * 2) + 0)))
		    .to_equal(kind(DrawingKind::TurnedSignedDepth));
		expect(kind(drawing::wfm_drawing_for(kWfmPhaseDepthBase + 7))).to_equal(kind(DrawingKind::TurnedCycle));
		expect(kind(drawing::wfm_drawing_for((3 * kWfmOpParams) + static_cast<uint32_t>(WfmOpParam::Position))))
		    .to_equal(kind(DrawingKind::TurnedTable));
		expect(kind(drawing::wfm_drawing_for(kWfmCutoff))).to_equal(kind(DrawingKind::None));
		expect(kind(drawing::resonator_overview())).to_equal(kind(DrawingKind::ResonatorString));
		expect(kind(drawing::resonator_drawing_for(kResonatorDecay))).to_equal(kind(DrawingKind::TurnedDecay));
		expect(kind(drawing::resonator_drawing_for(kResonatorPosition))).to_equal(kind(DrawingKind::TurnedModes));
		expect(kind(drawing::resonator_drawing_for(kResonatorCutoff))).to_equal(kind(DrawingKind::None));
	});
});
// clang-format on

CPPSPEC_SPEC(float_drawing)
