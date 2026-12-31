#include "support/frames.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"
import deluge.ui.widgets.oled.fields;

using namespace deluge::ui;
using namespace deluge::ui::widgets::oled;
namespace uitest = deluge::ui::test;

namespace {

constexpr int32_t kTop = 5; // the 48-row rig's hidden rows: canvas row = local row + 5
constexpr float kTau = 6.2831853f;
const gfx::oled::Rect kBody{0, 14, 128, 29};

/// Frame-major frames, each @p len long, from @p fn(u, p) with p the frame's place 0..1 back to front.
std::vector<float> frames(int32_t count, int32_t len, float (*fn)(float, float)) {
	std::vector<float> s;
	for (int32_t k = 0; k < count; k++) {
		const float p = count > 1 ? static_cast<float>(k) / static_cast<float>(count - 1) : 0.f;
		for (int32_t i = 0; i < len; i++) {
			s.push_back(fn(static_cast<float>(i) / static_cast<float>(len), p));
		}
	}
	return s;
}

/// A sine morphing to a saw back to front.
float sine_to_saw(float u, float p) {
	return ((1.f - p) * std::sin(kTau * u)) + (p * (1.f - (2.f * u)));
}

float mirror(float v) {
	const float a = std::fabs(v);
	const float m = a - (2.f * std::floor(a / 2.f));
	return m > 1.f ? 2.f - m : m;
}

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

int32_t longest_run(uitest::Rig48& r) {
	int32_t best = 0;
	for (int32_t y = 0; y < 43; y++) {
		int32_t run = 0;
		for (int32_t x = 0; x < 128; x++) {
			run = r.lit(x, y + kTop) ? run + 1 : 0;
			best = std::max(best, run);
		}
	}
	return best;
}

} // namespace

// clang-format off
describe fields_w("ui::widgets::oled fields", $ {
	it("clears behind a nearer frame", _ {
		// Rest rows 22, 25, 29, 32, 36, 39: the back frame dips 4 rows (22 -> 26); frame 1, flat on 25, hides it
		std::vector<float> s(6 * 8, 0.f);
		for (int32_t i = 0; i < 8; i++) {
			s[static_cast<size_t>(i)] = -0.6f;
		}
		uitest::Rig48 r;
		table_ridgeline(r.frame, kBody, {.samples = s, .frame_count = 6, .frame_len = 8}, {});
		expect(r.lit(64, 26 + kTop)).to_be_false();
		expect(r.lit(64, 25 + kTop)).to_be_true();
	});

	it("joins no wrap", _ {
		const std::vector<float> s(2 * 8, 0.f);
		const ReadPoint read[] = {{.x = 0.95f, .frame = 0.5f, .value = 0.f}, {.x = 0.02f, .frame = 0.5f, .value = 0.f}};
		uitest::Rig48 r;
		table_ridgeline(r.frame, kBody, {.samples = s, .frame_count = 2, .frame_len = 8}, read);
		expect(longest_run(r)).to_be_less_than(20);
	});

	it("draws nothing outside the body for out-of-range frames and values", _ {
		const std::vector<float> s = {5.f, -5.f, 5.f, -5.f, -5.f, 5.f, -5.f, 5.f};
		const float nan = std::numeric_limits<float>::quiet_NaN();
		const ReadPoint read[] = {{.x = -1.f, .frame = 3.f, .value = 5.f},
		                          {.x = 0.5f, .frame = -2.f, .value = -5.f},
		                          {.x = 2.f, .frame = nan, .value = nan},
		                          {.x = 0.6f, .frame = 0.5f, .value = 9.f}};
		const gfx::oled::Rect b{10, 16, 100, 24};
		uitest::Rig48 r;
		table_ridgeline(r.frame, b, {.samples = s, .frame_count = 2, .frame_len = 4}, read);
		expect(inside(r, b)).to_be_true();
	});

	it("matches its goldens", _ {
		const std::vector<float> s = frames(6, 64, sine_to_saw);
		const TableFrames table{.samples = s, .frame_count = 6, .frame_len = 64};
		constexpr int kPoints = 120;
		std::vector<ReadPoint> flat;
		std::vector<ReadPoint> tilted;
		constexpr float kPosition = 0.45f;
		constexpr float kAngle = 0.7f;
		for (int i = 0; i < kPoints; i++) {
			const float phase = static_cast<float>(i) / static_cast<float>(kPoints - 1);
			flat.push_back({.x = phase, .frame = kPosition, .value = sine_to_saw(phase, kPosition)});
			// The rotating wavetable's read (spec): x = frac(1/2 + u cos t), frame = mirror(position + u sin t)
			const float u = phase - 0.5f;
			const float across = 0.5f + (u * std::cos(kAngle));
			const float rx = across - std::floor(across);
			const float ry = mirror(kPosition + (u * std::sin(kAngle)));
			tilted.push_back({.x = rx, .frame = ry, .value = sine_to_saw(rx, ry)});
		}
		const auto draw = [&](auto& rig, const std::vector<ReadPoint>& read) {
			table_ridgeline(rig.frame, {0, 14, 128, rig.frame.bounds().h - 14}, table, read);
		};
		const std::pair<const char*, const std::vector<ReadPoint>*> cases[] = {{"flat", &flat}, {"tilted", &tilted}};
		for (const auto& [name, read] : cases) {
			uitest::Rig48 r48;
			draw(r48, *read);
			expect_golden(self, std::string("ui/widgets/ridgeline_") + name + "_48.pbm", r48.pbm());
			uitest::Rig64 r64;
			draw(r64, *read);
			expect_golden(self, std::string("ui/widgets/ridgeline_") + name + "_64.pbm", r64.pbm());
		}
	});
});

DELUGE_SPEC(fields_spec, fields_w)
