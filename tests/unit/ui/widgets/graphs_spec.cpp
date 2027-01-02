#include "support/frames.h"

#include <array>
#include <cstdint>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"
import deluge.ui.widgets.oled.graphs;

using namespace deluge::ui;
using namespace deluge::ui::widgets::oled;
namespace uitest = deluge::ui::test;

namespace {

constexpr int32_t kTop = 5; // the 48-row rig's hidden rows: canvas row = local row + 5
const gfx::oled::Rect kBody{0, 14, 128, 29};

/// The classic FM engine: two modulators over two carriers, M1 feeding back.
struct FmBoxes {
	std::array<OpBox, 4> boxes{{{.col = 0, .row = 0, .number = 1, .level = 0.7f, .carrier = false},
	                            {.col = 1, .row = 0, .number = 2, .level = 0.3f, .carrier = false},
	                            {.col = 0, .row = 1, .number = 1, .level = 0.8f, .carrier = true},
	                            {.col = 1, .row = 1, .number = 2, .level = 0.8f, .carrier = true}}};
	std::array<OpLink, 2> links{{{.from = 0, .to = 2}, {.from = 1, .to = 3}}};
	[[nodiscard]] OpBoxes view() const { return {.boxes = boxes, .links = links, .feedback = 0}; }
};

/// DX7 algorithm 5: three pairs, 6>5, 4>3, 2>1, op 6 feeding back.
struct Dx7Boxes {
	std::array<OpBox, 6> boxes{{{.col = 0, .row = 0, .number = 6, .level = 0.9f, .carrier = false},
	                            {.col = 1, .row = 0, .number = 4, .level = 0.5f, .carrier = false},
	                            {.col = 2, .row = 0, .number = 2, .level = 0.2f, .carrier = false},
	                            {.col = 0, .row = 1, .number = 5, .level = 1.f, .carrier = true},
	                            {.col = 1, .row = 1, .number = 3, .level = 0.6f, .carrier = true},
	                            {.col = 2, .row = 1, .number = 1, .level = 0.4f, .carrier = true}}};
	std::array<OpLink, 3> links{{{.from = 0, .to = 3}, {.from = 1, .to = 4}, {.from = 2, .to = 5}}};
	[[nodiscard]] OpBoxes view() const { return {.boxes = boxes, .links = links, .feedback = 0}; }
};

OpGrid wfm_grid() {
	OpGrid g{};
	g.depth[(6 * 0) + 1] = 0.8f; // op 1 into op 2
	g.depth[(6 * 2) + 2] = 0.4f; // op 3's feedback
	g.depth[(6 * 3) + 4] = 1.f;  // op 4 into op 5
	g.carriers = 0b110010;       // ops 2, 5 and 6
	g.output = {0.f, 0.9f, 0.f, 0.f, 0.5f, 0.25f};
	return g;
}

} // namespace

// clang-format off
describe graphs_w("ui::widgets::oled graphs", $ {
	it("keeps an op box's number readable at full level", _ {
		const std::array<OpBox, 1> one{{{.col = 0, .row = 0, .number = 3, .level = 1.f, .carrier = false}}};
		uitest::Rig48 r;
		op_boxes(r.frame, kBody, {.boxes = one, .links = {}});
		// One column of one row: the box's top-left is where op_boxes puts it; find it by its border
		int32_t bx = -1;
		int32_t by = -1;
		for (int32_t y = 14; y < 43 && bx < 0; y++) {
			for (int32_t x = 0; x < 128; x++) {
				if (r.lit(x, y + kTop)) {
					bx = x;
					by = y;
					break;
				}
			}
		}
		int32_t lit = 0;
		int32_t dark = 0;
		for (int32_t y = by + 1; y < by + 9; y++) {
			for (int32_t x = bx + 1; x < bx + 10; x++) {
				(r.lit(x, y + kTop) ? lit : dark)++;
			}
		}
		expect(lit).to_be_greater_than(30);
		expect(dark).to_be_greater_than(5);
	});

	it("boxes a diagonal (feedback) cell", _ {
		uitest::Rig48 r;
		op_grid(r.frame, kBody, OpGrid{});
		expect(r.lit(0, 14 + kTop)).to_be_true();   // op 1 to op 1: the box's corner
		expect(r.lit(11, 14 + kTop)).to_be_false(); // op 1 to op 2: no box
	});

	it("clamps a depth above 1 to the cell", _ {
		OpGrid g{};
		g.depth[1] = 5.f; // op 1 into op 2: the cell at x 11..19
		uitest::Rig48 r;
		op_grid(r.frame, kBody, g);
		expect(r.lit(18, 15 + kTop)).to_be_true();
		expect(r.lit(20, 15 + kTop)).to_be_false();
		expect(r.lit(21, 15 + kTop)).to_be_false();
	});

	it("matches its goldens", _ {
		const FmBoxes fm;
		const Dx7Boxes dx7;
		const OpGrid grid = wfm_grid();
		const DelayRails rails{.length = {1.f, 0.81f, 0.67f, 0.55f},
		                       .pulse = {0.2f, 0.5f, 0.7f, 0.9f},
		                       .energy = {1.f, 0.6f, 0.4f, 0.2f}};
		const auto draw = [&](auto& rig, int kind) {
			const gfx::oled::Rect b{0, 14, 128, rig.frame.bounds().h - 14};
			switch (kind) {
			case 0: op_grid(rig.frame, b, grid); break;
			case 1: op_boxes(rig.frame, b, fm.view()); break;
			case 2: op_boxes(rig.frame, b, dx7.view()); break;
			default:
				delay_rails(rig.frame, b, rails);
				chain_arrow(rig.frame, 124, b.y, b.y + 8);
				break;
			}
		};
		const char* names[] = {"op_grid", "op_boxes_fm", "op_boxes_dx7", "delay_rails"};
		for (int kind = 0; kind < 4; kind++) {
			uitest::Rig48 r48;
			draw(r48, kind);
			expect_golden(self, std::string("ui/widgets/graph_") + names[kind] + "_48.pbm", r48.pbm());
			uitest::Rig64 r64;
			draw(r64, kind);
			expect_golden(self, std::string("ui/widgets/graph_") + names[kind] + "_64.pbm", r64.pbm());
		}
	});
});

DELUGE_SPEC(graphs_spec, graphs_w)
