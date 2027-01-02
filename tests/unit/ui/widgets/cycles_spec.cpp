#include "support/frames.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"
import deluge.ui.widgets.oled.cycles;

using namespace deluge::ui;
using namespace deluge::ui::widgets::oled;
namespace uitest = deluge::ui::test;

namespace {

constexpr int32_t kTop = 5; // the 48-row rig's hidden rows: canvas row = local row + 5
constexpr float kTau = 6.2831853f;
const gfx::oled::Rect kBody{0, 14, 128, 29}; // rows 14..42, the body under a title

std::vector<float> wave(int32_t n, float (*fn)(float)) {
	std::vector<float> s(static_cast<size_t>(n));
	for (int32_t i = 0; i < n; i++) {
		s[static_cast<size_t>(i)] = fn(static_cast<float>(i) / static_cast<float>(n));
	}
	return s;
}
float sine(float u) {
	return std::sin(kTau * u);
}
float saw(float u) {
	return 1.f - (2.f * u);
}
/// A saw whose ramp an FM sine bends, as the warp overview's live row.
float bent_saw(float u) {
	const float v = u + (0.12f * std::sin(kTau * 2.f * u));
	return 1.f - (2.f * (v - std::floor(v)));
}
/// Three harmonics plucked a fifth of the way along.
float plucked(float u) {
	float y = 0.f;
	for (int n = 1; n <= 3; n++) {
		y += std::sin(static_cast<float>(n) * 3.14159f * 0.2f) / static_cast<float>(n * n)
		     * std::sin(static_cast<float>(n) * 3.14159f * u);
	}
	return y;
}
/// The Helmholtz corner at a third of the way: two straight segments meeting at it.
float corner(float u) {
	constexpr float kAt = 0.33f;
	const float peak = 4.f * kAt * (1.f - kAt) * 0.8f;
	return u < kAt ? peak * u / kAt : peak * (1.f - u) / (1.f - kAt);
}
float lens(float u) {
	return 4.f * u * (1.f - u) * 0.8f;
}

/// No lit pixel outside @p b on the 48-row rig.
bool inside(uitest::Rig48& r, gfx::oled::Rect b) {
	for (int32_t y = 0; y < 43; y++) {
		for (int32_t x = 0; x < 128; x++) {
			const bool in = x >= b.x && x < b.right() && y >= b.y && y < b.bottom();
			if (!in && r.lit(x, y + kTop)) {
				return false;
			}
		}
	}
	return true;
}

bool any_lit_in(uitest::Rig48& r, int32_t x0, int32_t x1, int32_t y) {
	for (int32_t x = x0; x <= x1; x++) {
		if (r.lit(x, y + kTop)) {
			return true;
		}
	}
	return false;
}

} // namespace

// clang-format off
describe cycles_w("ui::widgets::oled cycles", $ {
	it("draws a sine's peak on the body's top row and trough on its bottom", _ {
		uitest::Rig48 r;
		const std::vector<float> s = wave(64, sine);
		cycle(r.frame, kBody, s);
		// amplitude body.h / 2 - 1 = 13 about row 14 + 14 = 28
		expect(any_lit_in(r, 30, 34, 15)).to_be_true();
		expect(any_lit_in(r, 94, 98, 41)).to_be_true();
		expect(any_lit_in(r, 0, 127, 14)).to_be_false();
		expect(any_lit_in(r, 0, 127, 42)).to_be_false();
	});

	it("draws only even columns when dotted", _ {
		uitest::Rig48 r;
		const std::vector<float> s = wave(64, sine);
		cycle(r.frame, kBody, s, {.dotted = true});
		bool odd = false;
		for (int32_t y = 0; y < 43; y++) {
			for (int32_t x = 1; x < 128; x += 2) {
				odd = odd || r.lit(x, y + kTop);
			}
		}
		expect(odd).to_be_false();
	});

	it("leaves a gap at a NaN sample and draws nothing outside the body", _ {
		uitest::Rig48 r;
		std::vector<float> s = wave(64, sine);
		s[10] = std::numeric_limits<float>::quiet_NaN();
		s[20] = 3.f;
		const gfx::oled::Rect b{8, 16, 100, 20};
		cycle(r.frame, b, s);
		expect(inside(r, b)).to_be_true();
		// sample 10 of 64 sits at column 8 + 10 * 100 / 64 = 23: nothing drawn there
		bool gap = true;
		for (int32_t y = b.y; y < b.bottom(); y++) {
			gap = gap && !r.lit(23, y + kTop);
		}
		expect(gap).to_be_true();
	});

	it("keeps every kind of row inside its body", _ {
		uitest::Rig48 r;
		const std::vector<float> live = wave(64, bent_saw);
		const std::vector<float> ref = wave(64, saw);
		cycle_pair(r.frame, kBody, {.label = "1", .live = live, .reference = ref},
		           {.label = "2", .live = ref, .reference = live});
		expect(inside(r, kBody)).to_be_true();
	});

	it("matches its goldens", _ {
		const std::vector<float> s = wave(64, sine);
		const std::vector<float> live = wave(64, bent_saw);
		const std::vector<float> ref = wave(64, saw);
		const std::vector<float> pluck = wave(120, plucked);
		const std::vector<float> bowed = wave(120, corner);
		const std::vector<float> envelope = wave(120, lens);
		const auto draw = [&](auto& rig, int kind) {
			const gfx::oled::Rect b{0, 14, 128, rig.frame.bounds().h - 14};
			switch (kind) {
			case 0: cycle(rig.frame, b, s, {.centre_line = true, .cycles = 2.f}); break;
			case 1:
				cycle_pair(rig.frame, b, {.label = "1", .live = live, .reference = ref},
				           {.label = "2", .live = ref, .reference = live});
				break;
			case 2: string_cycle(rig.frame, b, pluck, {.strike = 0.2f, .pickup = 0.7f}); break;
			default: string_cycle(rig.frame, b, bowed, {.bow = 0.12f}, envelope); break;
			}
		};
		const char* names[] = {"cycle_single", "cycle_pair", "cycle_string", "cycle_bowed"};
		for (int kind = 0; kind < 4; kind++) {
			uitest::Rig48 r48;
			draw(r48, kind);
			expect_golden(self, std::string("ui/widgets/") + names[kind] + "_48.pbm", r48.pbm());
			uitest::Rig64 r64;
			draw(r64, kind);
			expect_golden(self, std::string("ui/widgets/") + names[kind] + "_64.pbm", r64.pbm());
		}
	});
});

DELUGE_SPEC(cycles_spec, cycles_w)
