#include "support/frames.h"

#include <array>
#include <cstdint>
#include <string>

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"
import deluge.ui.widgets.oled.objects;

using namespace deluge::ui;
using namespace deluge::ui::widgets::oled;
namespace uitest = deluge::ui::test;

namespace {

constexpr int32_t kTop = 5; // the 48-row rig's hidden rows: canvas row = local row + 5
const gfx::oled::Rect kBody{0, 14, 128, 29};
constexpr std::array<ObjectKind, 4> kKinds{ObjectKind::Bar, ObjectKind::Bell, ObjectKind::Drum, ObjectKind::Plate};
constexpr std::array<const char*, 4> kNames{"bar", "bell", "drum", "plate"};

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

/// The lowest lit row in column @p x, or -1.
int32_t lowest_in(uitest::Rig48& r, int32_t x) {
	for (int32_t y = 42; y >= 0; y--) {
		if (r.lit(x, y + kTop)) {
			return y;
		}
	}
	return -1;
}

/// The widest span, leftmost lit column to rightmost, over every row.
int32_t widest(uitest::Rig48& r) {
	int32_t best = 0;
	for (int32_t y = 0; y < 43; y++) {
		int32_t lo = -1;
		int32_t hi = -1;
		for (int32_t x = 0; x < 128; x++) {
			if (r.lit(x, y + kTop)) {
				lo = lo < 0 ? x : lo;
				hi = x;
			}
		}
		best = std::max(best, lo < 0 ? 0 : hi - lo);
	}
	return best;
}

int32_t lit_count(uitest::Rig48& r) {
	int32_t n = 0;
	for (int32_t y = 0; y < 43; y++) {
		for (int32_t x = 0; x < 128; x++) {
			n += r.lit(x, y + kTop) ? 1 : 0;
		}
	}
	return n;
}

} // namespace

// clang-format off
describe objects_w("ui::widgets::oled objects", $ {
	it("fits every kind at every shape and deflection inside the body", _ {
		const gfx::oled::Rect bodies[] = {{0, 12, 128, 31}, {0, 14, 128, 29}};
		bool all_inside = true;
		bool all_drawn = true;
		for (const gfx::oled::Rect b : bodies) {
			for (const ObjectKind k : kKinds) {
				for (const float shape : {0.f, 1.f}) {
					for (const float deflection : {-1.f, 0.f, 1.f}) {
						uitest::Rig48 r;
						resonator_object(r.frame, b, {.kind = k, .shape = shape, .deflection = deflection});
						all_inside = all_inside && inside(r, b);
						all_drawn = all_drawn && lit_count(r) > 60;
					}
				}
			}
		}
		expect(all_inside).to_be_true();
		expect(all_drawn).to_be_true();
	});

	it("draws the bar's undercut deeper as shape rises", _ {
		uitest::Rig48 free_bar;
		resonator_object(free_bar.frame, kBody, {.kind = ObjectKind::Bar, .shape = 0.f, .deflection = 0.f});
		uitest::Rig48 marimba;
		resonator_object(marimba.frame, kBody, {.kind = ObjectKind::Bar, .shape = 1.f, .deflection = 0.f});
		expect(lowest_in(marimba, 64)).to_be_less_than(lowest_in(free_bar, 64));
	});

	it("ovals the bell's lip with deflection", _ {
		uitest::Rig48 round;
		resonator_object(round.frame, kBody, {.kind = ObjectKind::Bell, .shape = 0.5f, .deflection = 0.f});
		uitest::Rig48 oval;
		resonator_object(oval.frame, kBody, {.kind = ObjectKind::Bell, .shape = 0.5f, .deflection = 1.f});
		to_be_at_least(expect(std::abs(widest(oval) - widest(round))), 2);
	});

	it("matches its goldens", _ {
		for (size_t i = 0; i < kKinds.size(); i++) {
			const auto draw = [&](auto& rig, float shape, float deflection) {
				resonator_object(rig.frame, {0, 14, 128, rig.frame.bounds().h - 14},
				                 {.kind = kKinds[i], .shape = shape, .deflection = deflection});
			};
			const std::string stem = std::string("ui/widgets/object_") + kNames[i];
			uitest::Rig48 rest48;
			draw(rest48, 0.f, 0.f);
			expect_golden(self, stem + "_rest_48.pbm", rest48.pbm());
			uitest::Rig64 rest64;
			draw(rest64, 0.f, 0.f);
			expect_golden(self, stem + "_rest_64.pbm", rest64.pbm());
			uitest::Rig48 shaped48;
			draw(shaped48, 0.8f, 0.6f);
			expect_golden(self, stem + "_shaped_48.pbm", shaped48.pbm());
			uitest::Rig64 shaped64;
			draw(shaped64, 0.8f, 0.6f);
			expect_golden(self, stem + "_shaped_64.pbm", shaped64.pbm());
		}
	});
});

DELUGE_SPEC(objects_spec, objects_w)
