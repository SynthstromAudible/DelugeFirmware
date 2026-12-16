// The float instrument shell, played directly and through CLAP's ABI (the two the same bit for bit): notes sound and
// end, a centred note is the bare pool's output, params land on the next block, a state lands at a block edge (the
// pool it replaces fading for one block), layers split notes by key, memory comes and goes through the host.

#include "instruments/float/engine_row.h"
#include "instruments/float/float_instrument.h"
#include "instruments/float/rows/warp_row.h"
#include "plugin/instrument.h"
#include "synth/pool/owned_pool.h"

#include "synth/pool/stage.h"
#include "synth/pool/warp_voice.h"
#include "test_host.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
// The generation's per-voice lines: an engine's bytes per slot make one allocation of capacity × stride (the bytes
// rounded to a cache line, plus a line), asked for as RENDER (on-chip SRAM, memory class R) and spilled whole to LARGE
// when there is none, counted; a pool is kept only while its bytes are unchanged.

#include "instruments/float/float_instrument.h"
#include "instruments/float/rows/warp_row.h"
#include "test_host.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <tuple>

#include <cppspec.hpp>

namespace {

using namespace spec_float;
namespace sfp = deluge::synth::fp;

/// The bytes per slot LineWarpRow declares: set by each case before a state.
std::size_t g_line_bytes = 0;

/// The warp engine with lines: its chain does not read them, but the generation allocates, keeps and frees them as for
/// any engine that declares bytes per slot.
struct LineWarpRow : WarpRow {
	static constexpr std::string_view kName = "linewarp";
	[[nodiscard]] static std::size_t line_bytes(const Sound& /*sound*/) { return g_line_bytes; }
};
static_assert(float_engine_row<LineWarpRow>);

using LineInstrument = FloatInstrument<TestHost, LineWarpRow>;

[[nodiscard]] LineInstrument::State line_state(uint8_t polyphony = 8) {
	LineInstrument::State s;
	s.layers[0].engine = sfp::WarpSound{};
	s.layers[0].polyphony = polyphony;
	return s;
}

struct LineRig {
	TestHost host;
	LineInstrument inst;
	bool activate(const LineInstrument::State& state) {
		std::ignore = inst.set_state(state);
		return inst.activate({.sample_rate = 44100.f, .max_block = kBlock}, host);
	}
	~LineRig() { inst.deactivate(); }
};

/// A pool's lines allocation for @p slots slots of @p stride: the slots' regions, then the line scratch.
[[nodiscard]] constexpr std::size_t lines_of(std::size_t slots, std::size_t stride) {
	return (slots * stride) + (sfp::kLineScratchFloats * sizeof(float));
}

/// The host's allocations at @p where of @p bytes.
[[nodiscard]] std::size_t count(const TestHost& host, plugin::Placement where, std::size_t bytes) {
	std::size_t n = 0;
	for (const auto& [p, a] : host.allocations) {
		n += a.placement == where && a.bytes == bytes ? 1 : 0;
	}
	return n;
}

} // namespace

// clang-format off
describe float_lines("the float instrument's per-voice lines", ${
	it("allocates a RENDER line block of capacity × stride, cache-line aligned", _ {
		g_line_bytes = 256;
		auto rig = std::make_unique<LineRig>();
		expect(rig->activate(line_state(8))).to_be_true();
		expect(count(rig->host, plugin::Placement::Render, lines_of(12, 288))).to_equal(std::size_t{1}); // 8 + 4 fade slots
		for (const auto& [p, a] : rig->host.allocations) {
			if (a.placement == plugin::Placement::Render) {
				expect(reinterpret_cast<std::uintptr_t>(p) % 32).to_equal(std::uintptr_t{0}); // NOLINT(*-reinterpret-cast)
			}
		}
		expect(rig->inst.lines_spilled(0)).to_be_false();
		expect(rig->host.spills.size()).to_equal(std::size_t{0});
	});

	it("spills the whole pool's lines to LARGE when RENDER fails, and counts it", _ {
		g_line_bytes = 256;
		auto rig = std::make_unique<LineRig>();
		rig->host.refuse_render = true;
		expect(rig->activate(line_state(8))).to_be_true();
		expect(count(rig->host, plugin::Placement::Render, lines_of(12, 288))).to_equal(std::size_t{0});
		expect(count(rig->host, plugin::Placement::Large, lines_of(12, 288))).to_equal(std::size_t{1});
		expect(rig->inst.lines_spilled(0)).to_be_true();
		expect(rig->host.spills.size()).to_equal(std::size_t{1}); // and told its host, which can log or report it
		expect(rig->host.spills[0].first).to_equal(std::size_t{0});
		expect(rig->host.spills[0].second).to_equal(lines_of(12, 288));
	});

	it("keeps the pool and its lines when the bytes are unchanged", _ {
		g_line_bytes = 256;
		auto rig = std::make_unique<LineRig>();
		expect(rig->activate(line_state(8))).to_be_true();
		const std::size_t before = rig->host.allocations.size();
		expect(rig->inst.set_state(line_state(8))).to_be_true();
		expect(rig->host.allocations.size()).to_equal(before);
	});

	it("builds a new pool when the bytes change", _ {
		g_line_bytes = 256;
		auto rig = std::make_unique<LineRig>();
		expect(rig->activate(line_state(8))).to_be_true();
		g_line_bytes = 512;
		expect(rig->inst.set_state(line_state(8))).to_be_true();
		expect(count(rig->host, plugin::Placement::Render, lines_of(12, 544))).to_equal(std::size_t{1});
	});

	it("refuses a state whose lines cannot be allocated, keeping nothing of it", _ {
		g_line_bytes = 256;
		auto rig = std::make_unique<LineRig>();
		expect(rig->activate(line_state(8))).to_be_true();
		const std::size_t before = rig->host.allocations.size();
		rig->host.refuse_render = true;
		rig->host.refuse_large = true;
		g_line_bytes = 1024;
		expect(rig->inst.set_state(line_state(8))).to_be_false();
		expect(rig->host.allocations.size()).to_equal(before);
	});

	it("allocates no lines for an engine that declares none", _ {
		g_line_bytes = 0;
		auto rig = std::make_unique<LineRig>();
		expect(rig->activate(line_state(8))).to_be_true();
		expect(rig->host.allocations.size()).to_equal(std::size_t{1}); // the pool alone
		expect(rig->inst.lines_spilled(0)).to_be_false();
	});
});
// clang-format on

CPPSPEC_SPEC(float_lines)
