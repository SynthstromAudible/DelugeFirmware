// The effect concept: CLAP's plugin shape without notes. Two fixture effects satisfy it, glide a changed param across
// the next block, pass their input exactly at dry/wet 0, and report a tail while they ring.

#include "plugin/effect.h"

#include "effect_fixtures.h"
#include "plugin/events.h"
#include "plugin/instrument.h"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <tuple>
#include <vector>

#include <cppspec.hpp>

namespace {

using deluge::plugin::EffectBlock;
using deluge::plugin::Event;
using deluge::plugin::ParamValue;
using deluge::plugin::Placement;
using deluge::plugin::Status;
using spec_fx::Gain;
using spec_fx::Host;
using spec_fx::Ringer;

static_assert(deluge::plugin::effect<Gain<Host>, Host>);
static_assert(deluge::plugin::effect<Ringer<Host>, Host>);

/// A block of @p n samples, a ramp scaled by @p scale, both channels (right negated).
struct Block {
	explicit Block(uint32_t n, float scale = 1.f) : left(n), right(n) {
		for (uint32_t i = 0; i < n; ++i) {
			left[i] = scale * (0.25f + (0.01f * static_cast<float>(i)));
			right[i] = -left[i];
		}
	}
	EffectBlock view(std::span<const Event> events = {}) {
		return {.frames = static_cast<uint32_t>(left.size()), .events = events, .left = left, .right = right};
	}
	std::vector<float> left;
	std::vector<float> right;
};

} // namespace

// clang-format off
describe effect("an effect", ${
	it("glides a gain change from 1 to 0 linearly across the next block, no step at its first sample", _ {
		Host host;
		Gain<Host> fx;
		expect(fx.activate({.sample_rate = 44100.f, .max_block = 64}, host)).to_be_true();
		fx.start_processing();
		Block first{64};
		auto view = first.view();
		std::ignore = fx.process(view);
		Block second{64};
		const Block input{64};
		const std::array<Event, 1> change{Event{.offset = 0, .body = ParamValue{.id = Gain<Host>::kGain, .value = 0.f}}};
		view = second.view(change);
		std::ignore = fx.process(view);
		expect(std::abs(second.left[0] - input.left[0])).to_be_less_than(1e-6f);
		expect(std::abs(second.left[63] - (input.left[63] * (1.f - (63.f / 64.f))))).to_be_less_than(1e-6f);
		expect(std::abs(second.right[32] - (input.right[32] * 0.5f))).to_be_less_than(1e-6f);
	});

	it("passes its input exactly at dry/wet 0", _ {
		Host host;
		Gain<Host> fx;
		expect(fx.set_state({.gain = 0.3f, .mix = 0.f})).to_be_true();
		expect(fx.activate({.sample_rate = 44100.f, .max_block = 64}, host)).to_be_true();
		Block block{64};
		block.left[5] = -0.f;
		const Block input = block;
		auto view = block.view();
		std::ignore = fx.process(view);
		for (std::size_t i = 0; i < 64; ++i) {
			expect(std::bit_cast<uint32_t>(block.left[i])).to_equal(std::bit_cast<uint32_t>(input.left[i]));
			expect(std::bit_cast<uint32_t>(block.right[i])).to_equal(std::bit_cast<uint32_t>(input.right[i]));
		}
	});

	it("reports Tail after its input stops, Sleep once it has decayed, and frees its line", _ {
		Host host;
		{
			Ringer<Host> fx;
			expect(fx.activate({.sample_rate = 44100.f, .max_block = 64}, host)).to_be_true();
			expect(host.allocations).to_equal(std::size_t{1});
			expect(static_cast<int>(host.live.begin()->second.second)).to_equal(static_cast<int>(Placement::Large));
			Block loud{64};
			auto view = loud.view();
			expect(static_cast<int>(fx.process(view))).to_equal(static_cast<int>(Status::Continue));
			Block quiet{64, 0.f};
			view = quiet.view();
			expect(static_cast<int>(fx.process(view))).to_equal(static_cast<int>(Status::Tail));
			Status status = Status::Tail;
			int blocks = 0;
			while (status == Status::Tail && blocks < 100000) {
				Block silence{64, 0.f};
				view = silence.view();
				status = fx.process(view);
				++blocks;
			}
			expect(static_cast<int>(status)).to_equal(static_cast<int>(Status::Sleep));
			expect(blocks).to_be_greater_than(10);
			fx.deactivate();
		}
		expect(host.frees).to_equal(std::size_t{1});
		expect(host.live.empty()).to_be_true();
	});
});
// clang-format on

CPPSPEC_SPEC(effect)
