// The slot chain: CLAP effects by stable slot id, run in order in place; a rebuild keeps each slot whose id and kind
// match (its instance, memory and state), an unknown kind is an empty slot whose state is kept, a swap crossfades
// over one block, and the chain rings on while any slot does.

#include "effects/slot_chain.h"
#include "plugin/clap/effect_host.h"
#include "plugin/clap/make_plugin.h"

#include "../plugin/effect_fixtures.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cppspec.hpp>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace {

namespace plugin = deluge::plugin;
namespace effects = deluge::effects;
namespace serialization = deluge::serialization;
using effects::ChainState;
using effects::SlotChain;
using effects::SlotState;

constexpr clap_plugin_descriptor_t descriptor(const char* id) {
	return {.clap_version = CLAP_VERSION,
	        .id = id,
	        .name = id,
	        .vendor = "spec",
	        .url = "",
	        .manual_url = "",
	        .support_url = "",
	        .version = "1",
	        .description = "",
	        .features = nullptr};
}
constexpr clap_plugin_descriptor_t kGainDescriptor = descriptor("spec.gain");
constexpr clap_plugin_descriptor_t kRingerDescriptor = descriptor("spec.ringer");

const clap_plugin_t* spec_kinds(const clap_host_t* host, std::string_view kind) {
	if (kind == "spec.gain") {
		return plugin::clap::make_plugin<spec_fx::Gain>(host, &kGainDescriptor);
	}
	if (kind == "spec.ringer") {
		return plugin::clap::make_plugin<spec_fx::Ringer>(host, &kRingerDescriptor);
	}
	return nullptr;
}

constexpr uint32_t kBlock = 64;
constexpr plugin::Activate kActivate{.sample_rate = 44100.f, .max_block = kBlock};

using DirectGain = spec_fx::Gain<spec_fx::Host>;
using DirectRinger = spec_fx::Ringer<spec_fx::Host>;

[[nodiscard]] SlotState gain_slot(effects::SlotId id, float gain) {
	return {.id = id, .kind = "spec.gain", .state = DirectGain::encode({.gain = gain, .mix = 1.f}, {})};
}
[[nodiscard]] SlotState ringer_slot(effects::SlotId id) {
	return {.id = id, .kind = "spec.ringer", .state = DirectRinger::encode({}, {})};
}
[[nodiscard]] ChainState chain_of(std::initializer_list<SlotState> slots) {
	ChainState s;
	for (const SlotState& slot : slots) {
		s.slots[s.count++] = slot;
		s.next_id = static_cast<effects::SlotId>(std::max<int>(s.next_id, slot.id + 1));
	}
	return s;
}

/// A block of a decaying ramp, both channels (right negated).
struct Block {
	explicit Block(float scale = 1.f, uint32_t offset = 0) : left(kBlock), right(kBlock) {
		for (uint32_t i = 0; i < kBlock; ++i) {
			left[i] = scale * 0.5f * std::sin(0.05f * static_cast<float>(i + offset));
			right[i] = -left[i];
		}
	}
	std::vector<float> left;
	std::vector<float> right;
};

/// A spec rig: the effects' host and the clap_host_t they see.
struct Rig {
	spec_fx::Host host;
	plugin::clap::EffectHost<spec_fx::Host> effect_host{host};
	std::optional<SlotChain> build(const ChainState& s, SlotChain* previous = nullptr) {
		return SlotChain::build(s, previous, &spec_kinds, effect_host.host(), kActivate);
	}
};

[[nodiscard]] plugin::Status run(SlotChain& chain, Block& block) {
	return chain.process(block.left, block.right, {}, {});
}

} // namespace

// clang-format off
describe slot_chain("a slot chain", ${
	it("runs its slots in order", _ {
		Rig rig;
		std::optional<SlotChain> halves = rig.build(chain_of({gain_slot(1, 0.5f), gain_slot(2, 0.5f)}));
		expect(halves.has_value()).to_be_true();
		Block block;
		const Block input;
		std::ignore = run(*halves, block);
		for (std::size_t i = 0; i < kBlock; ++i) {
			expect(block.left[i]).to_be_within(1e-6f).of(0.25f * input.left[i]);
		}

		std::optional<SlotChain> three = rig.build(chain_of({gain_slot(1, 0.5f), ringer_slot(2), gain_slot(3, 1.5f)}));
		spec_fx::Host direct_host;
		DirectGain a;
		DirectRinger b;
		DirectGain c;
		std::ignore = a.set_state({.gain = 0.5f, .mix = 1.f});
		std::ignore = c.set_state({.gain = 1.5f, .mix = 1.f});
		std::ignore = a.activate(kActivate, direct_host);
		std::ignore = b.activate(kActivate, direct_host);
		std::ignore = c.activate(kActivate, direct_host);
		for (int round = 0; round < 3; ++round) {
			Block chained{1.f, static_cast<uint32_t>(round) * kBlock};
			Block by_hand = chained;
			std::ignore = run(*three, chained);
			plugin::EffectBlock view{.frames = kBlock, .events = {}, .transport = {}, .left = by_hand.left, .right = by_hand.right};
			std::ignore = a.process(view);
			std::ignore = b.process(view);
			std::ignore = c.process(view);
			for (std::size_t i = 0; i < kBlock; ++i) {
				expect(std::bit_cast<uint32_t>(chained.left[i])).to_equal(std::bit_cast<uint32_t>(by_hand.left[i]));
				expect(std::bit_cast<uint32_t>(chained.right[i])).to_equal(std::bit_cast<uint32_t>(by_hand.right[i]));
			}
		}
		b.deactivate();
	});

	it("keeps each slot's instance and state across a reorder", _ {
		Rig rig;
		std::optional<SlotChain> ab = rig.build(chain_of({gain_slot(1, 0.5f), ringer_slot(2)}));
		Block loud;
		std::ignore = run(*ab, loud);
		plugin::clap::Hosted* gain = ab->slot(1);
		plugin::clap::Hosted* ringer = ab->slot(2);
		expect(rig.host.allocations).to_equal(std::size_t{1});
		std::optional<SlotChain> ba = rig.build(chain_of({ringer_slot(2), gain_slot(1, 0.5f)}), &*ab);
		expect(ba.has_value()).to_be_true();
		expect(ba->slot(1)).to_equal(gain);
		expect(ba->slot(2)).to_equal(ringer);
		expect(rig.host.allocations).to_equal(std::size_t{1});
		Block quiet{0.f};
		expect(static_cast<int>(run(*ba, quiet))).to_equal(static_cast<int>(plugin::Status::TAIL));
		bool echoed = false; // the loud block comes back once the ringer's line has gone round
		for (std::size_t samples = kBlock; samples <= DirectRinger::kLength + kBlock; samples += kBlock) {
			Block silence{0.f};
			std::ignore = run(*ba, silence);
			echoed = echoed || std::ranges::any_of(silence.left, [](float s) { return std::abs(s) > 1e-3f; });
		}
		expect(echoed).to_be_true();
		ab.reset(); // the old chain frees nothing it handed on
		expect(rig.host.frees).to_equal(std::size_t{0});
		ba.reset();
		expect(rig.host.frees).to_equal(std::size_t{1});
	});

	it("gives a kept slot its new state's params on its next block, gliding", _ {
		Rig rig;
		std::optional<SlotChain> one = rig.build(chain_of({gain_slot(1, 1.f)}));
		Block first;
		std::ignore = run(*one, first);
		plugin::clap::Hosted* gain = one->slot(1);
		std::optional<SlotChain> zero = rig.build(chain_of({gain_slot(1, 0.f)}), &*one);
		expect(zero->slot(1)).to_equal(gain);
		Block second;
		const Block input;
		std::ignore = run(*zero, second);
		expect(second.left[0]).to_be_within(1e-6f).of(input.left[0]);
		expect(second.left[63]).to_be_within(1e-6f).of(input.left[63] / 64.f);
		expect(zero->slot(1)->param(DirectGain::kGain).value_or(-1.0)).to_equal(0.0);
	});

	it("holds an unknown kind as an empty slot whose state round-trips", _ {
		Rig rig;
		auto state = serialization::Value::makeMap();
		state.set("knob", serialization::Value::makeNumber(7));
		const ChainState s = chain_of({SlotState{.id = 1, .kind = "nope.x", .state = state}, gain_slot(2, 1.f)});
		std::optional<SlotChain> chain = rig.build(s);
		expect(chain.has_value()).to_be_true();
		expect(chain->slot(1)).to_be_null();
		expect(chain->state()).to_equal(s);
		std::optional<SlotChain> alone = rig.build(chain_of({SlotState{.id = 1, .kind = "nope.x", .state = state}}));
		Block block;
		const Block input;
		std::ignore = run(*alone, block);
		for (std::size_t i = 0; i < kBlock; ++i) {
			expect(std::bit_cast<uint32_t>(block.left[i])).to_equal(std::bit_cast<uint32_t>(input.left[i]));
		}
	});

	it("reports TAIL while a slot rings, SLEEP after", _ {
		Rig rig;
		std::optional<SlotChain> chain = rig.build(chain_of({gain_slot(1, 1.f), ringer_slot(2)}));
		Block loud;
		expect(static_cast<int>(run(*chain, loud))).to_equal(static_cast<int>(plugin::Status::CONTINUE));
		Block quiet{0.f};
		expect(static_cast<int>(run(*chain, quiet))).to_equal(static_cast<int>(plugin::Status::TAIL));
		plugin::Status status = plugin::Status::TAIL;
		for (int i = 0; i < 100000 && status == plugin::Status::TAIL; ++i) {
			Block silence{0.f};
			status = run(*chain, silence);
		}
		expect(static_cast<int>(status)).to_equal(static_cast<int>(plugin::Status::SLEEP));
	});

	it("round-trips a nested state", _ {
		Rig rig;
		auto inner = serialization::Value::makeMap();
		auto inner_slots = serialization::Value::makeArray();
		auto inner_slot = serialization::Value::makeMap();
		inner_slot.set("id", serialization::Value::makeNumber(1));
		inner_slot.set("kind", serialization::Value::makeScalar("spec.gain"));
		inner_slot.set("state", DirectGain::encode({.gain = 0.7f, .mix = 1.f}, {}));
		inner_slots.append(inner_slot);
		inner.set("slots", inner_slots);
		auto chains = serialization::Value::makeArray();
		chains.append(inner);
		chains.append(inner);
		SlotState rack = gain_slot(1, 1.f);
		rack.state.set("chains", chains);
		const ChainState s = chain_of({rack});
		std::optional<SlotChain> chain = rig.build(s);
		expect(chain.has_value()).to_be_true();
		expect(chain->state()).to_equal(s);
	});

	it("crossfades a swap over one block with no step", _ {
		Rig rig;
		std::optional<SlotChain> on = rig.build(chain_of({gain_slot(1, 1.f)}));
		std::optional<SlotChain> off = rig.build(chain_of({gain_slot(2, 0.f)}), &*on);
		expect(off->slot(1)).to_be_null();
		std::vector<float> out;
		float input_step = 0.f;
		for (uint32_t b = 0; b < 3; ++b) {
			Block block{1.f, b * kBlock};
			for (std::size_t i = 1; i < kBlock; ++i) {
				input_step = std::max(input_step, std::abs(block.left[i] - block.left[i - 1]));
			}
			if (b == 0) {
				std::ignore = run(*on, block);
			}
			else if (b == 1) {
				std::ignore = effects::crossfade(*on, *off, block.left, block.right, {});
			}
			else {
				std::ignore = run(*off, block);
			}
			out.insert(out.end(), block.left.begin(), block.left.end());
		}
		float worst = 0.f;
		for (std::size_t i = 1; i < out.size(); ++i) {
			worst = std::max(worst, std::abs(out[i] - out[i - 1]));
		}
		expect(worst).to_be_less_than(input_step + (2.f / 64.f));
		const float old_peak = *std::ranges::max_element(out.begin(), out.begin() + kBlock, {}, [](float s) { return std::abs(s); });
		expect(std::abs(old_peak)).to_be_greater_than(0.1f);              // the old chain sounded
		expect(out[(3 * kBlock) - 1]).to_be_within(1e-6f).of(0.f); // the new one is silent
	});

	it("refuses a chain it cannot activate, the previous chain unchanged", _ {
		Rig rig;
		std::optional<SlotChain> old = rig.build(chain_of({gain_slot(1, 0.5f)}));
		rig.host.refuse_large = true;
		std::optional<SlotChain> refused = rig.build(chain_of({gain_slot(1, 0.5f), ringer_slot(2)}), &*old);
		expect(refused.has_value()).to_be_false();
		expect(old->slot(1)).not_().to_be_null();
		Block block;
		const Block input;
		std::ignore = run(*old, block);
		expect(block.left[10]).to_be_within(1e-6f).of(0.5f * input.left[10]);
		old.reset();
		expect(rig.host.live.empty()).to_be_true();
	});

	it("routes each slot its own param events, and sums its slots' costs", _ {
		Rig rig;
		std::optional<SlotChain> chain = rig.build(chain_of({gain_slot(1, 1.f), gain_slot(2, 1.f), ringer_slot(3)}));
		expect(chain->cost_per_sample()).to_equal(4U + 4U + 10U);
		const std::array<plugin::Event, 1> to_zero{plugin::Event{.offset = 0, .body = plugin::ParamValue{.id = DirectGain::kGain, .value = 0.f}}};
		const std::array<effects::SlotEvents, 1> events{effects::SlotEvents{.slot = 2, .events = to_zero}};
		Block block;
		std::ignore = chain->process(block.left, block.right, {}, events);
		expect(chain->slot(1)->param(DirectGain::kGain).value_or(-1.0)).to_equal(1.0);
		expect(chain->slot(2)->param(DirectGain::kGain).value_or(-1.0)).to_equal(0.0);
	});
});
// clang-format on

CPPSPEC_SPEC(slot_chain)
