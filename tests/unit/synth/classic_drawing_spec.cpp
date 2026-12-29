#include "instruments/classic/audio/engines/drawing/classic_drawing.h"
#include "modulation/params/param.h"
#include "plugin/types/engine_drawing.h"
#include "plugin/types/engine_view.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

#include "support/matchers/value_matchers.h"
#include <cppspec.hpp>

import deluge.instruments.classic.types;

using namespace deluge::synth;

using namespace deluge::instruments::classic::types;
namespace params = deluge::modulation::params;

namespace {

constexpr std::size_t kSamples = 96;
constexpr std::size_t kParams = 144;

/// Sign changes from above 0 to below it, not counting the cycle's wrap.
int falls(std::span<const float> x) {
	int n = 0;
	for (std::size_t i = 1; i < x.size(); ++i) {
		if (x[i - 1] > 0.f && x[i] < 0.f) {
			++n;
		}
	}
	return n;
}

int high(std::span<const float> x) {
	int n = 0;
	for (const float v : x) {
		n += v > 0.f ? 1 : 0;
	}
	return n;
}

float peak(std::span<const float> x) {
	float p = 0.f;
	for (const float v : x) {
		p = std::max(p, std::abs(v));
	}
	return p;
}

} // namespace

// clang-format off
describe classic_drawing("the classic engines' drawing data", ${
	it("a saw's cycle falls once", _ {
		std::array<float, kParams> values{};
		std::array<float, kSamples> out{};
		drawing::source_cycle(OscType::Saw, values, 0, out);
		expect(falls(out)).to_equal(1);
	});

	it("scales a cycle to ±1", _ {
		std::array<float, kParams> values{};
		std::array<float, kSamples> out{};
		for (const auto type : {OscType::Sine, OscType::Triangle, OscType::Square, OscType::Saw,
		                        OscType::AnalogSquare, OscType::AnalogSaw2}) {
			drawing::source_cycle(type, values, 1, out);
			expect(peak(out)).to_be_within(1e-5f).of(1.f);
		}
	});

	it("a square at PW 0 is half high", _ {
		std::array<float, kParams> values{};
		std::array<float, kSamples> out{};
		drawing::source_cycle(OscType::Square, values, 0, out);
		expect(high(out)).to_be_between(static_cast<int>(kSamples / 2) - 2, static_cast<int>(kSamples / 2) + 2);
	});

	it("narrows the square by its source's own PW", _ {
		std::array<float, kParams> values{};
		values[params::LOCAL_OSC_B_PHASE_WIDTH] = 0x1p29f;
		std::array<float, kSamples> a{};
		std::array<float, kSamples> b{};
		drawing::source_cycle(OscType::Square, values, 0, a);
		drawing::source_cycle(OscType::Square, values, 1, b);
		expect(high(a)).to_be_between(static_cast<int>(kSamples / 2) - 2, static_cast<int>(kSamples / 2) + 2);
		expect(std::abs(high(b) - high(a))).to_be_greater_than(8);
	});

	it("draws nothing for a source with no cycle of its own", _ {
		std::array<float, kParams> values{};
		std::array<float, kSamples> out{};
		drawing::source_cycle(OscType::Sample, values, 0, out);
		expect(std::isnan(out[kSamples / 2])).to_be_true();
	});

	it("rings two sines at the note into one that never goes below 0", _ {
		std::array<float, kParams> values{};
		std::array<float, kSamples> out{};
		drawing::ring_cycle(OscType::Sine, OscType::Sine, values, out);
		for (const float v : out) {
			to_be_at_least(expect(v), -0.02f);
		}
		expect(peak(out)).to_be_within(1e-5f).of(1.f);
	});

	it("gives classic FM its two modulators over its two carriers", _ {
		std::array<float, kParams> values{};
		values[params::LOCAL_MODULATOR_0_VOLUME] = 0x1p30f;
		values[params::LOCAL_OSC_A_VOLUME] = 0x1p31f;
		std::array<float, 24> extra{};
		extra.fill(1.f);
		extra[1] = 0.5f; // modulator 2's envelope
		std::array<drawing::OpBoxLevel, 4> boxes{};
		drawing::fm_boxes(values, extra, boxes);
		expect(boxes[0].carrier).to_be_false();
		expect(boxes[1].carrier).to_be_false();
		expect(boxes[2].carrier).to_be_true();
		expect(boxes[3].carrier).to_be_true();
		expect(boxes[0].level).to_be_within(1e-6f).of(0.5f);
		expect(boxes[1].level).to_be_within(1e-6f).of(0.f);
		expect(boxes[2].level).to_be_within(1e-6f).of(1.f);
	});

	it("DX7 algorithm 32 has six carriers and no links", _ {
		std::array<float, 24> extra{};
		std::array<drawing::OpBoxLevel, 6> boxes{};
		std::array<drawing::DxLink, 8> links{};
		uint8_t count = 99;
		int8_t feedback = -2;
		drawing::dx7_boxes(31, extra, boxes, links, count, feedback);
		for (const auto& b : boxes) {
			expect(b.carrier).to_be_true();
		}
		expect(static_cast<int>(count)).to_equal(0);
		expect(static_cast<int>(feedback)).to_equal(5);
	});

	it("algorithm 1's op 6 has feedback", _ {
		std::array<float, 24> extra{};
		extra[5] = 0.25f;
		std::array<drawing::OpBoxLevel, 6> boxes{};
		std::array<drawing::DxLink, 8> links{};
		uint8_t count = 0;
		int8_t feedback = -1;
		drawing::dx7_boxes(0, extra, boxes, links, count, feedback);
		expect(static_cast<int>(feedback)).to_equal(5);
		expect(boxes[5].level).to_be_within(1e-6f).of(0.25f);
		// 6 → 5 → 4 → 3 and 2 → 1, carriers 1 and 3
		expect(static_cast<int>(count)).to_equal(4);
		const std::array<std::array<int, 2>, 4> kWanted{{{5, 4}, {4, 3}, {3, 2}, {1, 0}}};
		for (std::size_t i = 0; i < kWanted.size(); ++i) {
			expect(static_cast<int>(links[i].from)).to_equal(kWanted[i][0]);
			expect(static_cast<int>(links[i].to)).to_equal(kWanted[i][1]);
		}
		expect(boxes[0].carrier).to_be_true();
		expect(boxes[1].carrier).to_be_false();
		expect(boxes[2].carrier).to_be_true();
		expect(boxes[5].carrier).to_be_false();
	});

	it("algorithm 22's op 6 modulates three carriers", _ {
		std::array<float, 24> extra{};
		std::array<drawing::OpBoxLevel, 6> boxes{};
		std::array<drawing::DxLink, 8> links{};
		uint8_t count = 0;
		int8_t feedback = -1;
		drawing::dx7_boxes(21, extra, boxes, links, count, feedback);
		int from_six = 0;
		for (std::size_t i = 0; i < count; ++i) {
			from_six += links[i].from == 5 ? 1 : 0;
		}
		expect(from_six).to_equal(3);
	});

	it("names each classic engine's drawings: its overview, and the cycle for a pulse width turned", _ {
		using deluge::plugin::DrawingKind;
		using deluge::plugin::EngineKind;
		const auto kind = [](DrawingKind k) { return static_cast<int>(k); };
		expect(kind(drawing::overview_for(EngineKind::Subtractive))).to_equal(kind(DrawingKind::CyclePair));
		expect(kind(drawing::overview_for(EngineKind::Ringmod))).to_equal(kind(DrawingKind::Cycle));
		expect(kind(drawing::overview_for(EngineKind::Fm))).to_equal(kind(DrawingKind::OpBoxes));
		expect(kind(drawing::overview_for(EngineKind::Dx7))).to_equal(kind(DrawingKind::OpBoxes));
		expect(kind(drawing::overview_for(EngineKind::Sample))).to_equal(kind(DrawingKind::Sample));
		expect(kind(drawing::overview_for(EngineKind::Wavetable))).to_equal(kind(DrawingKind::Table));
		expect(kind(drawing::overview_for(EngineKind::FloatWarp))).to_equal(kind(DrawingKind::None));
		expect(kind(drawing::drawing_for(EngineKind::Subtractive, params::LOCAL_OSC_B_PHASE_WIDTH)))
		    .to_equal(kind(DrawingKind::TurnedCycle));
		expect(kind(drawing::drawing_for(EngineKind::Wavetable, params::LOCAL_OSC_A_WAVE_INDEX)))
		    .to_equal(kind(DrawingKind::TurnedTable));
		expect(kind(drawing::drawing_for(EngineKind::Fm, params::LOCAL_OSC_A_PHASE_WIDTH)))
		    .to_equal(kind(DrawingKind::None));
		expect(kind(drawing::drawing_for(EngineKind::Subtractive, params::LOCAL_LPF_FREQ)))
		    .to_equal(kind(DrawingKind::None));
	});

	it("tells which source a turned param draws and where a wave index stands across the frames", _ {
		expect(static_cast<int>(drawing::turned_source(params::LOCAL_OSC_B_PHASE_WIDTH))).to_equal(1);
		expect(static_cast<int>(drawing::turned_source(params::LOCAL_OSC_B_WAVE_INDEX))).to_equal(1);
		expect(static_cast<int>(drawing::turned_source(params::LOCAL_OSC_A_PHASE_WIDTH))).to_equal(0);
		std::array<float, drawing::kLocalParams> values{};
		values[params::LOCAL_OSC_B_WAVE_INDEX] = 0x1p30F; // a quarter of the way up from the middle
		expect(drawing::table_position(values, 0)).to_equal(0.5F);
		expect(drawing::table_position(values, 1)).to_equal(0.75F);
		values[params::LOCAL_OSC_A_WAVE_INDEX] = -0x1p31F;
		expect(drawing::table_position(values, 0)).to_equal(0.0F);
	});

	it("puts sample play positions newest first, keeping the newest eight", _ {
		const std::array<float, 3> three{0.1F, 0.2F, 0.3F}; // oldest first, as the voices list them
		std::array<float, 8> out{};
		drawing::newest_first(three, out);
		expect(out[0]).to_equal(0.3F);
		expect(out[2]).to_equal(0.1F);
		expect(std::isnan(out[3])).to_be_true();
		std::array<float, 10> ten{};
		for (std::size_t k = 0; k < ten.size(); ++k) {
			ten[k] = static_cast<float>(k);
		}
		drawing::newest_first(ten, out);
		expect(out[0]).to_equal(9.0F);
		expect(out[7]).to_equal(2.0F);
	});
});
// clang-format on

CPPSPEC_SPEC(classic_drawing)
