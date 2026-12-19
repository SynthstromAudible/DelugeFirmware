
#include <cstdint>
#include <sstream>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

namespace {
// hue wraps mod 192 inside from_hue/from_hue_pastel, so 0..191 covers every distinct output.
constexpr int32_t kHueCount = 192;

void append_hue_line(std::ostringstream& out, int32_t hue) {
	Color c = Color::from_hue(hue);
	out << hue << " " << (int)c.r << " " << (int)c.g << " " << (int)c.b << "\n";
}

void append_pastel_line(std::ostringstream& out, int32_t hue) {
	Color c = Color::from_hue_pastel(hue);
	out << "p " << hue << " " << (int)c.r << " " << (int)c.g << " " << (int)c.b << "\n";
}
} // namespace

// clang-format off
describe hue("Color::from_hue / from_hue_pastel golden", $ {
	it("matches the recorded golden for every hue 0..191", _ {
		std::ostringstream out;
		for (int32_t h = 0; h < kHueCount; h++) {
			append_hue_line(out, h);
		}
		for (int32_t h = 0; h < kHueCount; h++) {
			append_pastel_line(out, h);
		}
		expect_golden(self, "gfx/grid/hue.txt", out.str());
	});
});

DELUGE_SPEC(hue_spec, hue)
