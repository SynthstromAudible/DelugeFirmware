// A float layer's post-sum slot chain: the layer's voices summed into a buffer, run through its slots' CLAP effects,
// added to the output; slot params published by stable id and modulated from the layer pass (LAST_NOTE included); a
// ringing slot keeps the layer live; a kind change rescans and crossfades; a chain the host cannot allocate is refused.

#include "effects/kinds/string.h"
#include "effects/kinds/svf.h"
#include "instruments/float/float_instrument.h"
#include "instruments/float/rows/warp_row.h"

#include "test_host.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cppspec.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace spec_float;
namespace sfp = deluge::synth::fp;
namespace warp = deluge::dsp::fp::warp;
namespace effects = deluge::effects;
namespace serialization = deluge::serialization;
using SvfFx = effects::kinds::SvfFx<TestHost>;
using StringFx = effects::kinds::StringFx<TestHost>;

[[nodiscard]] sfp::WarpSound saw() {
	sfp::WarpSound s;
	s.osc[0] = {.shape = warp::Shape::SAW, .slots = {}};
	return s;
}
[[nodiscard]] effects::SlotState slot(effects::SlotId id, std::string kind) {
	return {.id = id, .kind = std::move(kind)};
}
[[nodiscard]] Direct::State with_slots(std::initializer_list<effects::SlotState> slots) {
	Direct::State s;
	s.layers[0].engine = saw();
	for (const effects::SlotState& sl : slots) {
		s.layers[0].slots.slots[s.layers[0].slots.count++] = sl;
		s.layers[0].slots.next_id = static_cast<effects::SlotId>(std::max<int>(s.layers[0].slots.next_id, sl.id + 1));
	}
	return s;
}
/// Slot @p id's param at @p index (dry/wet 31) of layer 0 set to @p value.
[[nodiscard]] plugin::Event slot_param(uint32_t id, uint32_t index, float value) {
	return {.offset = 0, .body = plugin::ParamValue{.id = plugin::ParamId{slot_param_id(id, index)}, .value = value}};
}
[[nodiscard]] plugin::Event own_param(uint32_t local, float value) {
	return {.offset = 0, .body = plugin::ParamValue{.id = plugin::ParamId{local}, .value = value}};
}
[[nodiscard]] plugin::Event on(uint32_t at, plugin::NoteId id, int16_t key) {
	return {.offset = at, .body = plugin::NoteOn{.note_id = id, .key = key, .velocity = 1.f}};
}
[[nodiscard]] plugin::Event off(uint32_t at, plugin::NoteId id) {
	return {.offset = at, .body = plugin::NoteOff{.note_id = id}};
}
[[nodiscard]] bool bitwise(const std::vector<float>& a, const std::vector<float>& b) {
	return std::ranges::equal(
	    a, b, [](float x, float y) { return std::bit_cast<uint32_t>(x) == std::bit_cast<uint32_t>(y); });
}
[[nodiscard]] float largest_step(const std::vector<float>& x, std::size_t from, std::size_t to) {
	float step = 0.f;
	for (std::size_t i = std::max<std::size_t>(from, 1); i < to; ++i) {
		step = std::max(step, std::abs(x[i] - x[i - 1]));
	}
	return step;
}

} // namespace

// clang-format off
describe float_slots("a float layer's post-sum slot chain", ${
	it("renders a layer with no slot as before, and one whose slot is at dry/wet 0 bit for bit the same", _ {
		DirectRig plain{with_slots({})};
		const Run a = run(plain, {{0, {on(0, 1, 60)}}, {4, {off(0, 1)}}}, 10);
		DirectRig dry{with_slots({slot(1, "deluge.fx.svf")})};
		const Run b = run(dry, {{0, {on(0, 1, 60), slot_param(1, 31, 0.f)}}, {4, {off(0, 1)}}}, 10);
		expect(peak(a.left, 0, a.left.size())).to_be_greater_than(0.01f);
		expect(bitwise(a.left, b.left)).to_be_true();
		expect(bitwise(a.right, b.right)).to_be_true();
	});

	it("filters the layer through an SVF slot: the layer's dry render through SvfFx run by hand", _ {
		DirectRig plain{with_slots({})};
		Run want = run(plain, {{0, {on(0, 1, 60)}}}, 6);
		TestHost host;
		SvfFx fx;
		std::ignore = fx.activate({.sample_rate = 44100.f, .max_block = kBlock}, host);
		for (std::size_t b = 0; b < 6; ++b) {
			const std::array<plugin::Event, 1> cutoff{plugin::Event{.offset = 0, .body = plugin::ParamValue{.id = SvfFx::kCutoff, .value = 800.f}}};
			plugin::EffectBlock block{.frames = kBlock, .events = b == 0 ? std::span<const plugin::Event>{cutoff} : std::span<const plugin::Event>{},
			                          .transport = {}, .left = std::span{want.left}.subspan(b * kBlock, kBlock),
			                          .right = std::span{want.right}.subspan(b * kBlock, kBlock)};
			std::ignore = fx.process(block);
		}
		DirectRig filtered{with_slots({slot(1, "deluge.fx.svf")})};
		const Run got = run(filtered, {{0, {on(0, 1, 60), slot_param(1, 1, 800.f)}}}, 6);
		expect(bitwise(got.left, want.left)).to_be_true();
		expect(bitwise(got.right, want.right)).to_be_true();
	});

	it("tracks the played note at depth 1 from LAST_NOTE on a string slot's pitch", _ {
		Direct::State st = with_slots({slot(1, "deluge.fx.string")});
		st.layers[0].cables[st.layers[0].cable_count++] = {.source = mf::Source::LAST_NOTE, .target = static_cast<uint16_t>(slot_param_id(1, 0)), .slot = 1};
		DirectRig rig{st};
		const auto pitch = [&] { return rig.inst.slot_chain(0)->slot(1)->param(StringFx::kPitch).value_or(-1.0); };
		std::vector<double> seen;
		Script script{{0, {on(0, 1, 64), own_param(kDepthParam + 1, 1.f), slot_param(1, 0, 0.f)}}, {3, {on(0, 2, 52)}}};
		for (std::size_t b = 0; b < 6; ++b) {
			std::ignore = run(rig, b < 4 && script.contains(b) ? Script{{0, script[b]}} : Script{}, 1);
			seen.push_back(pitch());
		}
		expect(seen[0]).to_equal(64.0);
		expect(seen[2]).to_equal(64.0);
		expect(seen[3]).to_equal(52.0);
		expect(seen[5]).to_equal(52.0);
	});

	it("keeps a layer live while its ringing string slot rings after the last voice ends: TAIL, then SLEEP", _ {
		DirectRig rig{with_slots({slot(1, "deluge.fx.string")})};
		const Run r = run(rig, {{0, {on(0, 1, 60), slot_param(1, 3, 0.3f)}}, {1, {off(0, 1)}}}, 4000);
		const auto first_tail = std::ranges::find(r.status, plugin::Status::TAIL);
		expect(std::ranges::count(r.status, plugin::Status::TAIL)).to_be_greater_than(0);
		expect(r.status.back()).to_equal(plugin::Status::SLEEP);
		const auto tail_at = static_cast<std::size_t>(first_tail - r.status.begin());
		expect(peak(r.left, tail_at * kBlock, (tail_at + 1) * kBlock)).to_be_greater_than(0.f);
		DirectRig none{with_slots({})};
		const Run plain = run(none, {{0, {on(0, 1, 60)}}, {1, {off(0, 1)}}}, 400);
		expect(std::ranges::count(plain.status, plugin::Status::TAIL)).to_equal(0);
	});

	it("round-trips slots through the codec, an unknown kind's state and a slot cable included", _ {
		auto unknown = serialization::Value::makeMap();
		unknown.set("knob", serialization::Value::makeNumber(3));
		Direct::State st = with_slots({slot(2, "deluge.fx.svf"), effects::SlotState{.id = 5, .kind = "acme.fx.thing", .state = unknown}});
		st.layers[0].slots.next_id = 9;
		st.layers[0].cables[st.layers[0].cable_count++] = {.source = mf::Source::MACRO_1, .target = static_cast<uint16_t>(slot_param_id(2, 1)), .slot = 3};
		Direct::State back;
		expect(Direct::decode(Direct::encode(st, {}), back, {}).has_value()).to_be_true();
		expect(back.layers[0].slots).to_equal(st.layers[0].slots);
		expect(back.layers[0].cable_count).to_equal(st.layers[0].cable_count);
		expect(back.layers[0].cables[2]).to_equal(st.layers[0].cables[2]);
	});

	it("publishes slot params by stable id: a reorder keeps them", _ {
		auto inst = std::make_unique<Direct>();
		expect(inst->set_state(with_slots({slot(1, "deluge.fx.svf"), slot(2, "deluge.fx.string")}))).to_be_true();
		const auto has = [&](uint32_t id, std::string_view name) {
			return std::ranges::any_of(inst->params(), [&](const plugin::FloatParam& p) { return p.id.value == id && p.name == name; });
		};
		expect(has(slot_param_id(1, 1), "cutoff")).to_be_true();
		expect(has(slot_param_id(1, 31), "dry/wet")).to_be_true();
		expect(has(slot_param_id(2, 0), "pitch")).to_be_true();
		expect(inst->set_state(with_slots({slot(2, "deluge.fx.string"), slot(1, "deluge.fx.svf")}))).to_be_true();
		expect(has(slot_param_id(1, 1), "cutoff")).to_be_true();
		expect(has(slot_param_id(2, 0), "pitch")).to_be_true();
		expect(inst->value(plugin::ParamId{slot_param_id(1, 1)})).to_equal(2000.f);
	});

	it("rescans on a kind change (a CLAP host is asked to restart) and drops the cables to the old kind's params", _ {
		Direct::State st = with_slots({slot(1, "deluge.fx.svf")});
		st.layers[0].cables[st.layers[0].cable_count++] = {.source = mf::Source::MACRO_1, .target = static_cast<uint16_t>(slot_param_id(1, 1)), .slot = 3};
		ClapRig rig{st};
		expect(rig.host.restarts_asked).to_equal(0U);
		Direct::State changed = st;
		changed.layers[0].slots.slots[0].kind = "deluge.fx.ladder";
		expect(rig.hosted->decode(Direct::encode(changed, {}), {})).to_be_true();
		expect(rig.host.restarts_asked).to_equal(1U);
		expect(rig.instrument().state().layers[0].cable_count).to_equal(uint8_t{2});
		expect(rig.instrument().state().layers[0].slots.slots[0].kind).to_equal(std::string{"deluge.fx.ladder"});
	});

	it("crossfades a kind change over one block: no step above the steady signal's own + 2/64 of the peak", _ {
		// A sine through a low-pass SVF, then through a high-pass ladder that all but silences it: without the
		// crossfade the output drops to nothing at the block edge
		Direct::State before = with_slots({slot(1, "deluge.fx.svf")});
		before.layers[0].engine = [] {
			sfp::WarpSound s;
			s.osc[0] = {.shape = warp::Shape::SINE, .slots = {}};
			return s;
		}();
		Direct::State after = before;
		after.layers[0].slots.slots[0].kind = "deluge.fx.ladder";
		DirectRig rig{before};
		Run r = run(rig, {{0, {on(0, 1, 48), slot_param(1, 1, 300.f)}}}, 6);
		expect(rig.inst.set_state(after)).to_be_true();
		const Run swapped = run(rig, {{0, {slot_param(1, 0, 2.f), slot_param(1, 2, 2000.f)}}}, 4);
		r.left.insert(r.left.end(), swapped.left.begin(), swapped.left.end());
		const float steady = std::max(largest_step(r.left, 2 * kBlock, 6 * kBlock), largest_step(r.left, 8 * kBlock, 10 * kBlock));
		const float swap = largest_step(r.left, (6 * kBlock) - 1, (7 * kBlock) + 1);
		const float top = peak(r.left, 2 * kBlock, 6 * kBlock);
		expect(top).to_be_greater_than(0.05f);
		expect(peak(r.left, 8 * kBlock, 10 * kBlock)).to_be_less_than(top * 0.1f); // the ladder silences it
		expect(swap).to_be_less_than(steady + (top * 2.f / 64.f));
	});

	it("refuses a chain the host cannot allocate, keeping the old state", _ {
		DirectRig rig{with_slots({})};
		rig.host.refuse_large = true;
		expect(rig.inst.set_state(with_slots({slot(1, "deluge.fx.string")}))).to_be_false();
		expect(rig.inst.state().layers[0].slots.count).to_equal(uint8_t{0});
		rig.host.refuse_large = false;
		expect(rig.inst.set_state(with_slots({slot(1, "deluge.fx.string")}))).to_be_true();
	});
});
// clang-format on

CPPSPEC_SPEC(float_slots)
