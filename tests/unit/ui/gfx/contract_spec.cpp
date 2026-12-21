// The gfx libraries' memory-safety preconditions: each is a contract::expects, which holds whatever NDEBUG says and,
// violated, reports the "precondition" site and halts.

#include <cstdint>
#include <span>
#include <vector>

#include "cppspec.hpp"
#include "support/matchers/contract_matchers.h"
#include "support/spec_main.h"

import deluge.base.contract;
import deluge.ui.gfx.grid.tween;
import deluge.ui.gfx.oled.canvas;

using deluge::test::matchers::calling;
using deluge::ui::gfx::Color;

namespace {

/// A `volatile` sink so the compiler cannot delete the constructions below as dead stores.
volatile uint8_t g_sink = 0;

} // namespace

// clang-format off
describe contract("gfx preconditions", $ {
	it("passes through when the condition holds, evaluating it once", _ {
		// A check that evaluated its condition twice would make `counter++ < 1` mean something different inside a
		// precondition than outside one.
		int evaluations = 0;
		deluge::contract::expects((++evaluations, true));
		expect(evaluations).to_equal(1);
	});

	it("violates on a Canvas built over a too-short span", _ {
		to_violate_contract(expect(calling([] {
			// kDelugeOled needs 128 * 48 / 8 = 768 bytes; 16 is nowhere near enough, and the canvas would write off
			// the end of this buffer on the first draw call.
			std::vector<uint8_t> tiny(16);
			deluge::ui::gfx::oled::Canvas c{std::span<uint8_t>{tiny}, deluge::ui::gfx::oled::kDelugeOled};
			g_sink = c.bytes()[0];
		})), "precondition");
	});

	it("holds on a Canvas built over exactly enough storage", _ {
		to_violate_contract(expect(calling([] {
			std::vector<uint8_t> storage(deluge::ui::gfx::oled::kDelugeOled.bytes());
			deluge::ui::gfx::oled::Canvas c{std::span<uint8_t>{storage}, deluge::ui::gfx::oled::kDelugeOled};
			g_sink = c.bytes()[0];
		})).not_());
	});

	it("violates on an out-of-range PadGrid::at", _ {
		to_violate_contract(expect(calling([] {
			deluge::ui::gfx::grid::PadGrid g{deluge::ui::gfx::grid::kDelugeGrid}; // 18 cols x 8 rows
			g_sink = g.at(18, 0).r;                                              // one past the last column
		})), "precondition");
	});

	it("violates when a tween's out grid has different dims", _ {
		to_violate_contract(expect(calling([] {
			using namespace deluge::ui::gfx::grid;
			PadGrid from{kDelugeGrid};
			PadGrid to{kDelugeGrid};
			PadGrid out{GridDimensions{8, 2, 4}}; // tween.h's documented precondition, violated
			fade(from, to, 32768, out);
			g_sink = out.at(0, 0).r;
		})), "precondition");
	});

	// A zoom magnitude of 6 makes renderZoom's `increaseMagnitude(x, coarse - 14)` shift right by 2^5 + 14 == 46, past
	// the operand width -- UB, and a divide by zero on the next line if it folds to 0. Legacy only survives it on
	// ARM's shift-masking and non-trapping udiv; this port refuses instead. `bit_width(3) == 2`, so 96 -> magnitude 5
	// (legal) and 192 -> 6 (not).
	it("violates on a zoom magnitude past what renderZoom's shift arithmetic can hold", _ {
		to_violate_contract(expect(calling([] {
			using namespace deluge::ui::gfx::grid;
			PadGrid from{kDelugeGrid}, to{kDelugeGrid}, out{kDelugeGrid};
			from.set(0, 0, Color{200, 40, 40});
			zoom(from, to, ZoomParams{192, 3, 9 * 65536, 9 * 65536, 0}, out);
			g_sink = out.at(0, 0).r;
		})), "precondition");
	});

	it("holds at the largest legal zoom magnitude", _ {
		to_violate_contract(expect(calling([] {
			using namespace deluge::ui::gfx::grid;
			static_assert(kMaxZoomMagnitude == 5);
			PadGrid from{kDelugeGrid}, to{kDelugeGrid}, out{kDelugeGrid};
			from.set(0, 0, Color{200, 40, 40});
			zoom(from, to, ZoomParams{96, 3, 9 * 65536, 9 * 65536, 0}, out);
			g_sink = out.at(0, 0).r;
		})).not_());
	});
});
DELUGE_SPEC(contract_spec, contract)
