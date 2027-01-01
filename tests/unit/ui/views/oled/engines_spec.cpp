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
import deluge.ui.widgets.core.peaks;
import deluge.ui.widgets.oled.fields;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.graphs;
import deluge.ui.widgets.oled.objects;
import deluge.ui.views.oled.engines;

using namespace deluge::ui;
using namespace deluge::ui::views::oled;
using namespace deluge::ui::views::oled::test;
using widgets::oled::ObjectKind;
using widgets::oled::OledFrame;

namespace {

/// Every overview the canvas's engine boards sketch, from hand-written data.
struct Screens {
	std::vector<float> saw_ref = wave(64, saw);
	std::vector<float> warped = wave(64, warped_saw);
	std::vector<float> tri2 = wave(64, [](float u) { return tri(2.f * u); });
	std::vector<float> square_ref = wave(64, [](float u) { return square(u, 0.35f); });
	std::vector<float> sine = wave(64, [](float u) { return std::sin(kTau * u); });
	std::vector<float> ring = wave(64, [](float u) { return std::sin(kTau * u) * tri(u * 3.f); });
	std::vector<float> cx_ref = wave(64, [](float u) { return saw(u) * 0.8f; });
	std::vector<float> cx_fm = wave(64, [](float u) { return saw(u + (std::sin(kTau * u * 2.f) * 0.1f)) * 0.8f; });
	std::vector<float> cx_sq = wave(64, [](float u) { return square(2.f * u, 0.4f); });
	std::vector<float> cx_ring =
	    wave(64, [](float u) { return square(2.f * u, 0.4f) * (0.75f + (0.25f * std::sin(kTau * u * 6.f))); });
	std::vector<float> table = sine_to_saw_table(6, 64);
	std::vector<widgets::oled::ReadPoint> flat = flat_read(0.45f, 120);
	std::vector<widgets::oled::ReadPoint> tilted = tilted_read(0.45f, 0.9f, 120);
	std::vector<float> string = plucked(120, 0.2f);
	std::vector<float> corner = bowed(120, 0.33f);
	std::vector<float> envelope = lens(120);
	std::vector<widgets::core::PeakCol> peaks = hit_peaks(128);
	std::array<float, 4> voices{0.62f, 0.08f, 0.33f, 0.9f};
	std::array<widgets::oled::OpBox, 4> fm_boxes{{{.col = 0, .row = 0, .number = 1, .level = 0.7f, .carrier = false},
	                                              {.col = 1, .row = 0, .number = 2, .level = 0.3f, .carrier = false},
	                                              {.col = 0, .row = 1, .number = 1, .level = 0.8f, .carrier = true},
	                                              {.col = 1, .row = 1, .number = 2, .level = 0.8f, .carrier = true}}};
	std::array<widgets::oled::OpLink, 2> fm_links{{{.from = 0, .to = 2}, {.from = 1, .to = 3}}};
	std::array<widgets::oled::OpBox, 6> dx_boxes{{{.col = 0, .row = 0, .number = 6, .level = 0.9f, .carrier = false},
	                                              {.col = 1, .row = 0, .number = 4, .level = 0.5f, .carrier = false},
	                                              {.col = 2, .row = 0, .number = 2, .level = 0.2f, .carrier = false},
	                                              {.col = 0, .row = 1, .number = 5, .level = 1.f, .carrier = true},
	                                              {.col = 1, .row = 1, .number = 3, .level = 0.6f, .carrier = true},
	                                              {.col = 2, .row = 1, .number = 1, .level = 0.4f, .carrier = true}}};
	std::array<widgets::oled::OpLink, 3> dx_links{{{.from = 0, .to = 3}, {.from = 1, .to = 4}, {.from = 2, .to = 5}}};

	[[nodiscard]] widgets::oled::OpGrid grid() const {
		widgets::oled::OpGrid g{};
		g.depth[(6 * 0) + 1] = 0.8f;
		g.depth[(6 * 2) + 2] = 0.4f;
		g.depth[(6 * 3) + 4] = 1.f;
		g.depth[(6 * 5) + 4] = 0.3f;
		g.carriers = 0b110010;
		g.output = {0.f, 0.9f, 0.f, 0.f, 0.5f, 0.25f};
		return g;
	}
	[[nodiscard]] widgets::oled::TableFrames frames() const {
		return {.samples = table, .frame_count = 6, .frame_len = 64};
	}

	/// Each screen by its golden's name.
	[[nodiscard]] std::vector<std::pair<std::string, std::function<void(OledFrame&)>>> all() const {
		return {
		    {"warp",
			 [this](OledFrame& f) {
			     cycle_pair_overview(f, {.title = "WARP",
				                         .note = "PM FOLD",
				                         .top = {.label = "1", .live = warped, .reference = saw_ref},
				                         .bottom = {.label = "2", .live = tri2, .reference = {}}});
		     }},
		    {"wfm_grid", [this](OledFrame& f) { op_grid_overview(f, {.title = "WAVETABLE FM", .grid = grid()}); }},
		    {"ridgeline",
			 [this](OledFrame& f) {
			     table_overview(f, {.title = "OP 1", .note = "WT", .table = frames(), .read = flat});
		     }},
		    {"wt_2d",
			 [this](OledFrame& f) {
			     table_overview(f, {.title = "WARP", .note = "WT 2D", .table = frames(), .read = tilted});
		     }},
		    {"res_string",
			 [this](OledFrame& f) {
			     resonator_overview(f, {.title = "RESONATOR",
				                        .note = "STRING",
				                        .drawing = ResonatorDrawing::String,
				                        .displacement = string,
				                        .ends = {.strike = 0.2f, .pickup = 0.7f}});
		     }},
		    {"res_modal",
			 [](OledFrame& f) {
			     resonator_overview(f, {.title = "RESONATOR",
				                        .note = "BELL",
				                        .drawing = ResonatorDrawing::Object,
				                        .pose = {.kind = ObjectKind::Bell, .shape = 0.5f, .deflection = 0.3f}});
		     }},
		    {"res_bowed",
			 [this](OledFrame& f) {
			     resonator_overview(f, {.title = "RESONATOR",
				                        .note = "BOWED",
				                        .drawing = ResonatorDrawing::Bowed,
				                        .displacement = corner,
				                        .lens = envelope,
				                        .ends = {.bow = 0.12f}});
		     }},
		    {"res_body",
			 [](OledFrame& f) {
			     resonator_overview(f, {.title = "BODY",
				                        .note = "BOX",
				                        .drawing = ResonatorDrawing::Body,
				                        .rails = {.length = {1.f, 0.83f, 0.69f, 0.56f},
				                                  .pulse = {0.2f, 0.5f, 0.7f, 0.9f},
				                                  .energy = {1.f, 0.7f, 0.4f, 0.2f}}});
		     }},
		    {"subtractive",
			 [this](OledFrame& f) {
			     cycle_overview(f, {.title = "SUBTRACTIVE", .note = {}, .live = saw_ref, .reference = square_ref});
		     }},
		    {"ringmod",
			 [this](OledFrame& f) {
			     cycle_overview(f, {.title = "RINGMOD", .note = "SINE x TRI", .live = ring, .reference = sine});
		     }},
		    {"fm",
			 [this](OledFrame& f) {
			     op_boxes_overview(f, {.title = "FM",
				                       .note = "M2 > CARRIERS",
				                       .boxes = {.boxes = fm_boxes, .links = fm_links, .feedback = 0}});
		     }},
		    {"dx7",
			 [this](OledFrame& f) {
			     op_boxes_overview(f, {.title = "DX7",
				                       .note = "ALGO 5",
				                       .boxes = {.boxes = dx_boxes, .links = dx_links, .feedback = 0}});
		     }},
		    {"sample",
			 [this](OledFrame& f) { sample_overview(f, {.title = "SAMPLE", .peaks = peaks, .positions = voices}); }},
		    {"complex",
			 [this](OledFrame& f) {
			     cycle_pair_overview(f, {.title = "COMPLEX",
				                         .note = "FM  RING",
				                         .top = {.label = "1", .live = cx_fm, .reference = cx_ref},
				                         .bottom = {.label = "2", .live = cx_ring, .reference = cx_sq}});
		     }},
		    {"physical_pairs",
			 [this](OledFrame& f) {
			     physical_overview(f, {.title = "PHYSICAL",
				                       .note = "PAIRS",
				                       .top = {.object = false, .displacement = string, .pose = {}},
				                       .bottom = {.object = true,
				                                  .displacement = {},
				                                  .pose = {.kind = ObjectKind::Bar, .shape = 0.3f, .deflection = 0.4f}},
				                       .chain = false});
		     }},
		    {"physical_chain",
			 [this](OledFrame& f) {
			     physical_overview(f,
				                   {.title = "PHYSICAL",
				                    .note = "CHAIN",
				                    .top = {.object = false, .displacement = string, .pose = {}},
				                    .bottom = {.object = true,
				                               .displacement = {},
				                               .pose = {.kind = ObjectKind::Bell, .shape = 0.4f, .deflection = 0.2f}},
				                    .chain = true});
		     }},
		};
	}
};

} // namespace

// clang-format off
describe engines_v("ui::views::oled engine overviews", $ {
	it("titles every overview and draws under the rule", _ {
		const Screens s;
		for (const auto& [name, draw] : s.all()) {
			uitest::Rig48 r;
			draw(r.frame);
			expect(lit_in(r, 0, 0, 128, 10)).to_be_greater_than(0);  // the title
			expect(lit_in(r, 0, 14, 128, 29)).to_be_greater_than(20); // the drawing
		}
	});

	it("chains PHYSICAL's rows with an arrow only in CHAIN", _ {
		const Screens s;
		const auto all = s.all();
		const auto find = [&](const std::string& n) {
			for (const auto& [name, draw] : all) {
				if (name == n) {
					return draw;
				}
			}
			return all.front().second;
		};
		uitest::Rig48 pairs;
		find("physical_pairs")(pairs.frame);
		uitest::Rig48 chain;
		find("physical_chain")(chain.frame);
		// the arrow sits in the label column between the two rows
		expect(lit_in(pairs, 0, 23, 6, 5)).to_equal(0);
		expect(lit_in(chain, 0, 23, 6, 5)).to_be_greater_than(2);
	});

	it("matches its goldens", _ {
		const Screens s;
		for (const auto& [name, draw] : s.all()) {
			uitest::Rig48 r48;
			draw(r48.frame);
			expect_golden(self, "ui/views/oled/engine_" + name + "_48.pbm", r48.pbm());
			uitest::Rig64 r64;
			draw(r64.frame);
			expect_golden(self, "ui/views/oled/engine_" + name + "_64.pbm", r64.pbm());
		}
	});
});

DELUGE_SPEC(engines_spec, engines_v)
