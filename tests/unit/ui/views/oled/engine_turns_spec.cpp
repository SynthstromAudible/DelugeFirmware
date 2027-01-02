#include "unit/ui/views/oled/support/engine_data.h"
#include "unit/ui/views/oled/support/fixtures.h"

#include "unit/ui/widgets/support/frames.h"
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"
import deluge.ui.widgets.oled.fields;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.marks;
import deluge.ui.widgets.oled.objects;
import deluge.ui.widgets.oled.popup;
import deluge.ui.views.oled.engine_turns;

using namespace deluge::ui;
using namespace deluge::ui::views::oled;
using namespace deluge::ui::views::oled::test;
using widgets::oled::ObjectKind;
using widgets::oled::OledFrame;

namespace {

constexpr std::array<widgets::oled::ModeLine, 8> kBell{{{.ratio = 0.5f, .level = 0.7f},
                                                        {.ratio = 1.f, .level = 1.f},
                                                        {.ratio = 1.19f, .level = 0.6f},
                                                        {.ratio = 1.51f, .level = 0.5f},
                                                        {.ratio = 2.f, .level = 0.8f},
                                                        {.ratio = 2.66f, .level = 0.3f},
                                                        {.ratio = 4.07f, .level = 0.1f},
                                                        {.ratio = 8.2f, .level = 0.15f}}};

/// Every while-turned screen, from hand-written data.
struct Turns {
	std::vector<float> sine = wave(64, [](float u) { return std::sin(kTau * u); });
	std::vector<float> pm = wave(64, [](float u) { return std::sin(kTau * (u + (0.3f * std::sin(kTau * 2.f * u)))); });
	std::vector<float> table = sine_to_saw_table(6, 64);
	std::vector<widgets::oled::ReadPoint> read = flat_read(0.7f, 120);
	std::vector<widgets::oled::ReadPoint> tilted = tilted_read(0.45f, 0.7f, 120);
	std::vector<float> string = plucked(120, 0.2f);

	[[nodiscard]] std::vector<std::pair<std::string, std::function<void(OledFrame&)>>> all() const {
		const widgets::oled::TableFrames frames{.samples = table, .frame_count = 6, .frame_len = 64};
		return {
		    {"cycle",
			 [this](OledFrame& f) {
			     turned_cycle(f, {.name = "Slot 1A FM phase", .value = "62%", .live = pm, .reference = sine});
		     }},
		    {"table",
			 [this, frames](OledFrame& f) {
			     turned_table(f, {.name = "Op3 position", .value = "70%", .table = frames, .read = read});
		     }},
		    {"table_angle",
			 [this, frames](OledFrame& f) {
			     turned_table(f, {.name = "Slot 1A angle", .value = "40", .table = frames, .read = tilted});
		     }},
		    {"object",
			 [](OledFrame& f) {
			     turned_object(f, {.name = "Mod2 shape",
				                   .value = "80%",
				                   .pose = {.kind = ObjectKind::Bell, .shape = 0.8f, .deflection = 0.f}});
		     }},
		    {"modes", [](OledFrame& f) { turned_modes(f, {.name = "Brightness", .value = "70%", .modes = kBell}); }},
		    {"decay", [](OledFrame& f) { turned_decay(f, {.name = "Decay", .value = "4.2s", .sixty_db = 0.77f}); }},
		    {"signed_depth",
			 [](OledFrame& f) { turned_signed_depth(f, {.name = "Osc1 timbre", .value = "+8", .depth = 0.32f}); }},
		    {"string",
			 [this](OledFrame& f) {
			     turned_string(f, {.name = "Strike",
				                   .value = "20%",
				                   .displacement = string,
				                   .ends = {.strike = 0.2f, .pickup = 0.7f}});
		     }},
		};
	}
};

} // namespace

// clang-format off
describe engine_turns_v("ui::views::oled engine while-turned", $ {
	it("draws the strip, not a title, while turned", _ {
		const Turns t;
		for (const auto& [name, draw] : t.all()) {
			uitest::Rig48 r;
			draw(r.frame);
			uitest::Rig48 strip;
			widgets::oled::notification(strip.frame, "Slot 1A FM phase", "62%");
			// The strip's top row, as the notification draws it, and the drawing under it
			expect(lit_in(r, 0, 0, 128, 1)).to_equal(lit_in(strip, 0, 0, 128, 1));
			expect(lit_in(r, 0, 12, 128, 31)).to_be_greater_than(10);
		}
	});

	it("keeps a long name from colliding with the value", _ {
		uitest::Rig48 r;
		const Turns t;
		turned_cycle(r.frame, {.name = "SLOT 1A FM PHASE", .value = "62%", .live = t.pm, .reference = t.sine});
		uitest::Rig48 alone;
		widgets::oled::notification(alone.frame, "SLOT 1A FM PHASE", "62%");
		// notification truncates the name so "name: value" fits; the view draws nothing over the strip it made
		bool same = true;
		for (int32_t y = 0; y < 11; y++) {
			for (int32_t x = 0; x < 128; x++) {
				same = same && (r.lit(x, y + kTop) == alone.lit(x, y + kTop));
			}
		}
		expect(same).to_be_true();
	});

	it("matches its goldens", _ {
		const Turns t;
		for (const auto& [name, draw] : t.all()) {
			uitest::Rig48 r48;
			draw(r48.frame);
			expect_golden(self, "ui/views/oled/engine_turned_" + name + "_48.pbm", r48.pbm());
			uitest::Rig64 r64;
			draw(r64.frame);
			expect_golden(self, "ui/views/oled/engine_turned_" + name + "_64.pbm", r64.pbm());
		}
	});
});

DELUGE_SPEC(engine_turns_spec, engine_turns_v)
