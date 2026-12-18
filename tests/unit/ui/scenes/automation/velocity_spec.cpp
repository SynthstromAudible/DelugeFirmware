#include "ui/scenes/automation/value_scale.h"
#include "ui/scenes/automation/velocity.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes::automation;

namespace {

/// @brief A ramp's every step, as the editor writes them.
std::vector<int> ramp(uint8_t left, uint8_t right, size_t steps) {
	const VelocityRamp r{0, left, 15, right};
	std::vector<int> out;
	for (size_t i = 0; i < steps; ++i) {
		out.push_back(r.at(i, steps));
	}
	return out;
}

std::vector<int> scaled(std::vector<uint8_t> velocities, uint8_t highest) {
	const RelativeScale s = scale_relative(velocities, highest);
	std::vector<int> out;
	for (const uint8_t v : velocities) {
		out.push_back(s(v));
	}
	return out;
}

/// @brief `main`'s ramp step (`velocity_edit::Ramp::forEachStep`): single precision, `std::round`. Kept only to show
///        where it parts from the exact answer.
int main_ramp_step(int left, int right, int i, int n) {
	return std::clamp(left
	                      + static_cast<int>(std::round(static_cast<float>(right - left)
	                                                    * (static_cast<float>(i) / static_cast<float>(n - 1)))),
	                  1, 127);
}

/// @brief `main`'s relative scale (`setRelativeVelocityInRows`): single precision, `lround`.
int main_scale(int v, int highest, int target) {
	const float scale = static_cast<float>(target) / static_cast<float>(highest);
	return std::clamp(static_cast<int>(std::lround(static_cast<float>(v) * scale)), 1, 127);
}

/// @brief The exact rational answer, rounded half away from zero, through long arithmetic on the host.
int exact_round(long num, long den) {
	const long twice = 2 * num;
	return static_cast<int>(num >= 0 ? (twice + den) / (2 * den) : -((-twice + den) / (2 * den)));
}

} // namespace

// clang-format off
describe velocity_rows("automation velocity rows", ${
	it("presses 1, 18, 37, 55, 73, 91, 110, 127 on rows 0 to 7", _ {
		const std::array<int, 8> expected{1, 18, 37, 55, 73, 91, 110, 127};
		for (uint8_t y = 0; y < kRows; ++y) {
			expect(static_cast<int>(velocity_for_row(y))).to_equal(expected[y]);
		}
	});

	it("finds a velocity in its own row's range only, every velocity reaching row 0", _ {
		expect(velocity_in_row(16, 0)).to_be_true();
		expect(velocity_in_row(17, 0)).to_be_false();
		expect(velocity_in_row(17, 1)).to_be_true();
		expect(velocity_in_row(112, 6)).to_be_true();
		expect(velocity_in_row(113, 6)).to_be_false();
		expect(velocity_in_row(127, 7)).to_be_true();
		for (int v = 1; v <= 127; ++v) {
			int rows = 0;
			for (uint8_t y = 0; y < kRows; ++y) {
				rows += velocity_in_row(static_cast<uint8_t>(v), y) ? 1 : 0;
			}
			expect(rows).to_equal(1);
			expect(velocity_reaches(static_cast<uint8_t>(v), 0)).to_be_true();
		}
	});

	it("takes two pads' midpoint, truncating", _ {
		expect(static_cast<int>(velocity_midpoint(7, 6))).to_equal(118);
		expect(static_cast<int>(velocity_midpoint(0, 1))).to_equal(9);
		expect(static_cast<int>(velocity_midpoint(3, 3))).to_equal(55);
	});
});

describe velocity_ramp("automation VelocityRamp", ${
	it("stores its ends left to right, whichever press came first", _ {
		const VelocityRamp forward{2, 40, 9, 110};
		expect(static_cast<int>(forward.left_x())).to_equal(2);
		expect(static_cast<int>(forward.right_velocity())).to_equal(110);
		const VelocityRamp backward{9, 40, 2, 110};
		expect(static_cast<int>(backward.left_x())).to_equal(2);
		expect(static_cast<int>(backward.left_velocity())).to_equal(110);
		expect(static_cast<int>(backward.right_velocity())).to_equal(40);
	});

	it("gives the spec's worked ramps", _ {
		expect(ramp(20, 100, 4)).to_equal(std::vector<int>{20, 47, 73, 100});
		expect(ramp(18, 110, 5)).to_equal(std::vector<int>{18, 41, 64, 87, 110});
		expect(ramp(18, 127, 3)).to_equal(std::vector<int>{18, 73, 127});
		expect(ramp(127, 18, 3)).to_equal(std::vector<int>{127, 72, 18});
		expect(ramp(1, 127, 16))
		    .to_equal(std::vector<int>{1, 9, 18, 26, 35, 43, 51, 60, 68, 77, 85, 93, 102, 110, 119, 127});
		expect(ramp(77, 5, 1)).to_equal(std::vector<int>{77});
	});

	// The ramp rounds the exact ratio. `main` rounds a single-precision product, which misses this tie.
	it("rounds a true tie away from zero where main's single precision does not", _ {
		expect(ramp(1, 55, 13)).to_equal(std::vector<int>{1, 6, 10, 15, 19, 24, 28, 33, 37, 42, 46, 51, 55});
		expect(main_ramp_step(1, 55, 7, 13)).to_equal(32);
	});

	it("rounds every ramp of 1 to 16 steps exactly", _ {
		int parted = 0;
		int wrong = 0;
		for (int left = 1; left <= 127; ++left) {
			for (int right = 1; right <= 127; ++right) {
				const VelocityRamp r{0, static_cast<uint8_t>(left), 15, static_cast<uint8_t>(right)};
				for (int n = 2; n <= 16; ++n) {
					bool differs = false;
					for (int i = 0; i < n; ++i) {
						const int want = std::clamp(left + exact_round(static_cast<long>(right - left) * i, n - 1), 1, 127);
						wrong += r.at(static_cast<size_t>(i), static_cast<size_t>(n)) != want ? 1 : 0;
						differs = differs || want != main_ramp_step(left, right, i, n);
					}
					parted += differs ? 1 : 0;
				}
			}
		}
		expect(wrong).to_equal(0);
		// The spec counts 196 ramps where single precision parts from the exact answer.
		expect(parted).to_equal(196);
	});
});

describe velocity_scale("automation RelativeScale", ${
	it("gives the spec's worked scales", _ {
		expect(scaled({40, 80}, 120)).to_equal(std::vector<int>{60, 120});
		expect(scaled({40, 80}, 110)).to_equal(std::vector<int>{55, 110});
		expect(scaled({30, 50, 100}, 55)).to_equal(std::vector<int>{17, 28, 55});
		expect(scaled({2, 4}, 127)).to_equal(std::vector<int>{64, 127});
		expect(scaled({1, 127}, 18)).to_equal(std::vector<int>{1, 18});
	});

	it("rounds a true tie away from zero where main's single precision does not", _ {
		expect(scaled({23, 46}, 55)).to_equal(std::vector<int>{28, 55});
		expect(main_scale(23, 46, 55)).to_equal(27);
	});

	it("keeps every velocity of a set with none above 0", _ {
		const RelativeScale s = scale_relative(std::vector<uint8_t>{}, 90);
		expect(static_cast<int>(s.highest())).to_equal(0);
		expect(static_cast<int>(s(40))).to_equal(40);
	});

	it("scales every velocity, highest and target exactly", _ {
		int parted = 0;
		int wrong = 0;
		for (int highest = 1; highest <= 127; ++highest) {
			for (int target = 1; target <= 127; ++target) {
				const RelativeScale s{static_cast<uint8_t>(highest), static_cast<uint8_t>(target)};
				for (int v = 1; v <= highest; ++v) {
					const int want = std::clamp(exact_round(static_cast<long>(v) * target, highest), 1, 127);
					wrong += s(static_cast<uint8_t>(v)) != want ? 1 : 0;
					parted += want != main_scale(v, highest, target) ? 1 : 0;
				}
			}
		}
		expect(wrong).to_equal(0);
		// The spec counts 268 triples where single precision parts from the exact answer.
		expect(parted).to_equal(268);
	});
});
// clang-format on

DELUGE_SPEC(velocity_spec, velocity_rows, velocity_ramp, velocity_scale)
