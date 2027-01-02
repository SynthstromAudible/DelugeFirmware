#include "support/frames.h"

#include <array>
#include <cstdint>
#include <limits>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"
import deluge.ui.widgets.oled.marks;

using namespace deluge::ui;
using namespace deluge::ui::widgets::oled;
namespace uitest = deluge::ui::test;

namespace {

constexpr int32_t kTop = 5; // the 48-row rig's hidden rows: canvas row = local row + 5
const gfx::oled::Rect kBody{0, 14, 128, 29};
constexpr float kNan = std::numeric_limits<float>::quiet_NaN();

bool column_solid(uitest::Rig48& r, int32_t x, int32_t y0, int32_t y1) {
	for (int32_t y = y0; y <= y1; y++) {
		if (!r.lit(x, y + kTop)) {
			return false;
		}
	}
	return true;
}

bool column_empty(uitest::Rig48& r, int32_t x, int32_t y0, int32_t y1) {
	for (int32_t y = y0; y <= y1; y++) {
		if (r.lit(x, y + kTop)) {
			return false;
		}
	}
	return true;
}

int32_t lit_columns(uitest::Rig48& r) {
	int32_t n = 0;
	for (int32_t x = 0; x < 128; x++) {
		n += column_empty(r, x, 0, 42) ? 0 : 1;
	}
	return n;
}

/// A bell's partials, each fainter than the last.
constexpr std::array<ModeLine, 8> kBell{{{.ratio = 0.5f, .level = 0.7f},
                                         {.ratio = 1.f, .level = 1.f},
                                         {.ratio = 1.19f, .level = 0.6f},
                                         {.ratio = 1.51f, .level = 0.5f},
                                         {.ratio = 2.f, .level = 0.8f},
                                         {.ratio = 2.66f, .level = 0.3f},
                                         {.ratio = 4.07f, .level = 0.f},
                                         {.ratio = 8.2f, .level = 0.15f}}};

} // namespace

// clang-format off
describe marks_w("ui::widgets::oled marks", $ {
	it("draws the newest voice solid and the rest dotted", _ {
		const std::array<float, 2> positions{0.5f, 0.25f};
		uitest::Rig48 r;
		voice_marks(r.frame, kBody, positions);
		expect(column_solid(r, 64, 14, 42)).to_be_true();  // 0.5 of 127
		expect(r.lit(32, 14 + kTop)).to_be_true();         // 0.25 of 127: dotted
		expect(r.lit(32, 15 + kTop)).to_be_false();
	});

	it("places a ratio-2 mode half way across a 1..4 span", _ {
		const std::array<ModeLine, 3> modes{{{.ratio = 1.f, .level = 0.5f},
		                                     {.ratio = 2.f, .level = 1.f},
		                                     {.ratio = 4.f, .level = 0.5f}}};
		uitest::Rig48 r;
		mode_lines(r.frame, kBody, modes);
		// columns 3 .. 123: half way is 63; full level is body.h - 2 = 27 rows above the floor (42)
		expect(column_solid(r, 63, 15, 42)).to_be_true();
		expect(column_empty(r, 62, 15, 40)).to_be_true();
	});

	it("ignores NaN positions and levels", _ {
		const std::array<float, 2> positions{kNan, 0.5f};
		uitest::Rig48 voices;
		voice_marks(voices.frame, kBody, positions);
		expect(lit_columns(voices)).to_equal(1);

		const std::array<ModeLine, 3> modes{{{.ratio = 1.f, .level = 0.5f},
		                                     {.ratio = 2.f, .level = kNan},
		                                     {.ratio = kNan, .level = 1.f}}};
		uitest::Rig48 lines;
		mode_lines(lines.frame, kBody, modes);
		expect(column_empty(lines, 63, 14, 40)).to_be_true();
	});

	it("matches its goldens", _ {
		const std::array<float, 4> positions{0.62f, 0.08f, 0.33f, 0.9f};
		const auto draw = [&](auto& rig, int kind) {
			const gfx::oled::Rect b{0, 14, 128, rig.frame.bounds().h - 14};
			if (kind == 0) {
				voice_marks(rig.frame, b, positions);
				handle(rig.frame, 20, b.bottom() - 3, false);
				handle(rig.frame, 40, b.bottom() - 3, true);
			}
			else {
				mode_lines(rig.frame, b, kBell);
			}
		};
		const char* names[] = {"voices", "modes"};
		for (int kind = 0; kind < 2; kind++) {
			uitest::Rig48 r48;
			draw(r48, kind);
			expect_golden(self, std::string("ui/widgets/marks_") + names[kind] + "_48.pbm", r48.pbm());
			uitest::Rig64 r64;
			draw(r64, kind);
			expect_golden(self, std::string("ui/widgets/marks_") + names[kind] + "_64.pbm", r64.pbm());
		}
	});
});

DELUGE_SPEC(marks_spec, marks_w)
