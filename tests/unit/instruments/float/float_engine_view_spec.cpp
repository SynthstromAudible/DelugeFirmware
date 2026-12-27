// The float instrument's engine view: the watched layer's newest voice, its row's values as modulated, reported into
// the host's record each block; nothing changes when the host takes none.

#include "instruments/float/float_instrument.h"
#include "instruments/float/rows/resonator_row.h"
#include "instruments/float/rows/warp_row.h"
#include "instruments/float/state.h"
#include "plugin/events.h"
#include "plugin/instrument.h"
#include "plugin/types/engine_view.h"
#include "plugin/types/param.h"
import deluge.instruments.modern.audio.matrix;
#include "synth/pool/resonator_voice.h"
#include "synth/pool/warp_voice.h"
#include "test_host.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>
#include <vector>

#include "support/matchers/value_matchers.h"
#include <cppspec.hpp>
import deluge.dsp.fp.warp;

namespace {

using namespace spec_float;
namespace sfp = deluge::synth::fp;
namespace mf = deluge::instruments::modern::audio::matrix;
using deluge::plugin::EngineKind;
using deluge::plugin::EngineView;

constexpr std::size_t kSlot1aDepth = static_cast<std::size_t>(WarpParam::Slot1aDepth);

[[nodiscard]] Direct::State warp_state() {
	Direct::State s;
	sfp::WarpSound sound;
	sound.osc[0].slots[0].mode = deluge::dsp::fp::warp::Mode::FM_PHASE;
	s.layers[0].engine = sound;
	s.layers[0].polyphony = 8;
	return s;
}
[[nodiscard]] plugin::Event note_on(plugin::NoteId id, int16_t key) {
	return {.offset = 0, .body = plugin::NoteOn{.note_id = id, .key = key, .velocity = 1.f}};
}
[[nodiscard]] plugin::Event param(uint32_t id, float value) {
	return {.offset = 0, .body = plugin::ParamValue{.id = plugin::ParamId{id}, .value = value}};
}

/// Plays @p script for @p blocks on @p rig, calling @p after(b) after each block.
template <class Rig, class After>
void play(Rig& rig, const Script& script, std::size_t blocks, const After& after) {
	std::array<float, kBlock> left{};
	std::array<float, kBlock> right{};
	plugin::NoteEnds<64> ends;
	for (std::size_t b = 0; b < blocks; ++b) {
		const auto at = script.find(b);
		const std::span<const plugin::Event> events =
		    at != script.end() ? std::span<const plugin::Event>{at->second} : std::span<const plugin::Event>{};
		std::ignore = rig.block(events, left, right, ends);
		after(b, std::span<const float>{left});
		ends.clear();
	}
}

using Resonant = FloatInstrument<TestHost, WarpRow, ResonatorRow>;

struct ResRig {
	explicit ResRig(const Resonant::State& state) {
		std::ignore = inst.set_state(state);
		std::ignore = inst.activate({.sample_rate = 44100.f, .max_block = kBlock}, host);
		inst.start_processing();
	}
	ResRig(const ResRig&) = delete;
	ResRig& operator=(const ResRig&) = delete;
	ResRig(ResRig&&) = delete;
	ResRig& operator=(ResRig&&) = delete;
	~ResRig() { inst.deactivate(); }
	plugin::Status block(std::span<const plugin::Event> events, std::span<float> left, std::span<float> right,
	                     plugin::NoteEnds<64>& ends) {
		plugin::ProcessOut out{.left = left, .right = right, .note_ends = &ends, .engine_view = view};
		return inst.process({.frames = kBlock, .events = events}, out);
	}
	TestHost host;
	Resonant inst;
	EngineView* view = nullptr;
};

} // namespace

// clang-format off
describe float_engine_view("the float instrument's engine view", ${
	it("reports nothing sounding before a note", _ {
		DirectRig rig{warp_state()};
		EngineView v;
		v.sounding = true;
		rig.view = &v;
		play(rig, {}, 1, [](std::size_t, std::span<const float>) {});
		expect(static_cast<int>(v.kind)).to_equal(static_cast<int>(EngineKind::FloatWarp));
		expect(v.sounding).to_be_false();
	});

	it("reports the row's value for an unmodulated param", _ {
		DirectRig rig{warp_state()};
		EngineView v;
		rig.view = &v;
		Script s;
		s[0] = {param(kSlot1aDepth, 0.3f), note_on(1, 60)};
		play(rig, s, 2, [](std::size_t, std::span<const float>) {});
		expect(v.sounding).to_be_true();
		expect(v.params[kSlot1aDepth]).to_equal(0.3f);
		expect(static_cast<int>(v.param_count)).to_equal(static_cast<int>(kWarpParamCount));
		expect(static_cast<int>(v.layer)).to_equal(0);
	});

	it("reports the modulated value, not the knob", _ {
		Direct::State st = warp_state();
		st.layers[0].cables[st.layers[0].cable_count++] = {
		    .source = mf::Source::Lfo1, .target = static_cast<uint16_t>(kSlot1aDepth), .slot = 1};
		DirectRig rig{st};
		EngineView v;
		rig.view = &v;
		Script s;
		s[0] = {param(kSlot1aDepth, 0.3f), param(kDepthParam + 1, 0.5f), param(kLfoRateParam, 20.f), note_on(1, 60)};
		float lowest = 1.f;
		float highest = 0.f;
		play(rig, s, 40, [&](std::size_t b, std::span<const float>) {
			if (b > 0) {
				lowest = std::min(lowest, v.params[kSlot1aDepth]);
				highest = std::max(highest, v.params[kSlot1aDepth]);
			}
		});
		expect(highest - lowest).to_be_greater_than(0.1f);
	});

	it("follows the newest voice", _ {
		DirectRig rig{warp_state()};
		EngineView v;
		rig.view = &v;
		Script s;
		s[0] = {note_on(1, 60)};
		s[4] = {note_on(2, 64)};
		std::vector<uint32_t> ages;
		play(rig, s, 5, [&](std::size_t, std::span<const float>) { ages.push_back(v.age_samples); });
		expect(ages[0]).to_equal(0U);
		expect(ages[3]).to_equal(3 * kBlock);
		expect(ages[4]).to_be_less_than(kBlock);
	});

	it("writes nothing when the host takes no record", _ {
		Script s;
		s[0] = {param(kSlot1aDepth, 0.6f), note_on(1, 60)};
		s[3] = {note_on(2, 67)};
		DirectRig watched{warp_state()};
		EngineView v;
		watched.view = &v;
		DirectRig plain{warp_state()};
		std::vector<float> a;
		std::vector<float> b;
		play(watched, s, 8, [&](std::size_t, std::span<const float> l) { a.insert(a.end(), l.begin(), l.end()); });
		play(plain, s, 8, [&](std::size_t, std::span<const float> l) { b.insert(b.end(), l.begin(), l.end()); });
		std::size_t differing = a.size() == b.size() ? 0 : 1;
		for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
			differing += a[i] != b[i] ? 1 : 0;
		}
		expect(differing).to_equal(std::size_t{0});
		expect(v.sounding).to_be_true();
	});

	it("watches only the layer the host names", _ {
		DirectRig rig{warp_state()};
		EngineView v;
		rig.view = &v;
		rig.view_layer = 1; // no layer 1 here
		Script s;
		s[0] = {note_on(1, 60)};
		play(rig, s, 2, [](std::size_t, std::span<const float>) {});
		expect(static_cast<int>(v.kind)).to_equal(static_cast<int>(EngineKind::None));
		expect(v.sounding).to_be_false();
	});

	it("times a resonator from its strike", _ {
		Resonant::State st;
		st.layers[0].engine = sfp::ResonatorSound{};
		ResRig rig{st};
		EngineView v;
		rig.view = &v;
		Script s;
		s[0] = {note_on(1, 60)};
		play(rig, s, 3, [](std::size_t, std::span<const float>) {});
		expect(static_cast<int>(v.kind)).to_equal(static_cast<int>(EngineKind::FloatResonator));
		expect(v.extra[0]).to_be_within(1e-6f).of(static_cast<float>(2 * kBlock) / 44100.f);
	});
});
// clang-format on

CPPSPEC_SPEC(float_engine_view)
