#include <numbers>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.oled.projection;

using namespace deluge::ui::gfx::oled;

// clang-format off
describe projection("gfx::oled projection", $ {
	it("maps through an identity camera by offset and scale", _ {
		const Camera c{.yaw = 0.f, .pitch = 0.f, .scale = 1.f, .cx = 64.f, .cy = 28.f};
		const Projected p = project(c, {10.f, 5.f, 0.f});
		expect(p.x).to_equal(74);
		expect(p.y).to_equal(23);
	});

	it("scales about the camera's centre", _ {
		const Camera c{.yaw = 0.f, .pitch = 0.f, .scale = 2.f, .cx = 64.f, .cy = 28.f};
		const Projected p = project(c, {10.f, 5.f, 0.f});
		expect(p.x).to_equal(84);
		expect(p.y).to_equal(18);
	});

	it("puts +z nearer than -z", _ {
		const Camera c{.yaw = 0.f, .pitch = 0.42f};
		expect(project(c, {0.f, 0.f, 10.f}).depth).to_be_greater_than(project(c, {0.f, 0.f, -10.f}).depth);
	});

	it("draws a nearer point lower on the panel when looking down", _ {
		const Camera c{.yaw = 0.f, .pitch = 0.42f, .scale = 1.f, .cx = 64.f, .cy = 28.f};
		expect(project(c, {0.f, 0.f, 10.f}).y).to_be_greater_than(project(c, {0.f, 0.f, -10.f}).y);
	});

	it("faces the camera at +z and not at -z", _ {
		const Camera c{.yaw = 0.f, .pitch = 0.4f};
		expect(faces_camera(c, std::numbers::pi_v<float> / 2)).to_be_true();
		expect(faces_camera(c, 3 * std::numbers::pi_v<float> / 2)).to_be_false();
	});
});

DELUGE_SPEC(projection_spec, projection)
