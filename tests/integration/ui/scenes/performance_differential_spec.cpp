/// @file
/// @brief `PerformanceScene` against legacy `PerformanceView`, case by case, through the differential driver.
///
/// Each case names the completeness-ledger row it closes (the ledger is kept beside the branch, not in the tree).
/// A case whose row is still open plays into legacy alone, which proves its steps reach the view; the task that ports
/// the row runs it against the scene.

#include "support/differential/differential.h"
#include "support/performance_rig.h"

#include "gui/ui/shell_host/shell_host.h"
#include "storage/storage_manager.h"

#include "cppspec.hpp"

#include <optional>
#include <span>
#include <string>
#include <vector>

#include "support/spec_main.h"

/// @brief The spec's view into what the performance view keeps private; every check drives its real entry points.
struct PerformanceViewDifferentialProbe {
	/// Legacy's layout file bytes for its state now, as `writeDefaultsToFile`'s byte-channel arm builds them.
	static std::string legacy_file() {
		XMLSerializer writer;
		writer.setMemoryBased();
		writer.write(StorageManager::kXmlDocumentHead);
		performanceView.serialiseDefaults(writer);
		return std::string{writer.getBufferPtr(), static_cast<size_t>(writer.bytesWritten())};
	}
	/// Legacy reading @p bytes, as the byte channel hands them to it.
	static void legacy_reads(std::string bytes) {
		PerformanceView::parseDefaultsBytes(&performanceView, bytes.data(), static_cast<uint32_t>(bytes.size()));
	}
	static auto& layout() { return performanceView.layoutForPerformance; }
	static auto& rows() { return performanceView.defaultFXValues; }
	static auto& presses() { return performanceView.fxPress; }
	/// The view as a fresh visit finds it: its default layout, its editing modes off, no pad press recorded.
	static void reset() {
		performanceView.loadDefaultLayout();
		performanceView.defaultEditingMode = false;
		performanceView.editingParam = false;
		performanceView.initPadPress(performanceView.firstPadPress);
		performanceView.initPadPress(performanceView.lastPadPress);
		for (FXColumnPress& press : performanceView.fxPress) {
			performanceView.initFXPress(press);
		}
		for (int32_t x = 0; x < kDisplayWidth; x++) {
			performanceView.initDefaultFXValues(x); // the rows' values, which an earlier spec may have changed
		}
		performanceView.loadDefaultLayout();
	}
};

namespace diff = deluge::ui::test::differential;
namespace perf = deluge::ui::test::performance;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief A case and the completeness-ledger row it closes; open until that row's task ports it.
struct LedgerCase {
	diff::Case c;
	int ledger_row;
	bool ported = false;
};

/// @brief Builds a case's steps as a parity script writes them.
struct Steps {
	std::vector<diff::Step> s;
	Steps& tap(ButtonId b) {
		s.push_back(diff::Step::press(b, true));
		s.push_back(diff::Step::press(b, false));
		return *this;
	}
	/// @brief @p held down, @p b tapped, @p held up.
	Steps& chord(ButtonId held, ButtonId b) {
		s.push_back(diff::Step::press(held, true));
		tap(b);
		s.push_back(diff::Step::press(held, false));
		return *this;
	}
	Steps& pad(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		s.push_back(diff::Step::pad(x, y, false));
		return *this;
	}
	Steps& down(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		return *this;
	}
	Steps& up(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, false));
		return *this;
	}
	Steps& turn(EncoderRole role, int8_t detents) {
		s.push_back(diff::Step::turn(role, detents));
		return *this;
	}
};

/// @brief A column's param id, or 0 for none: comparable with `to_equal`.
uint32_t id_of(const std::optional<deluge::plugin::ParamId>& param) {
	return param ? param->value : 0;
}

/// @brief The rig every case runs on.
perf::Rig* g_rig = nullptr;

/// @brief The view's entry for every case: a fresh song, then the view as a fresh visit finds it.
void enter_legacy_view() {
	g_rig->reseed();
	PerformanceViewDifferentialProbe::reset();
}

/// @brief A fresh song for the scene's side.
void reseed_song() {
	g_rig->reseed();
}

/// @brief The sidebar's two columns, left out while the session/arranger sidebar (ledger row 3) is not yet the scene's.
diff::Mask sidebar_open() {
	diff::Mask m;
	for (size_t y = 0; y < diff::Mask::kRows; ++y) {
		m.mask_pad(16, y, 0);
		m.mask_pad(17, y, 0);
	}
	return m;
}

/// @brief The sidebar, and column @p x for D227 (an undone press's column follows the song, not its earlier press).
diff::Mask undone_column(size_t x) {
	diff::Mask m = sidebar_open();
	for (size_t y = 0; y < diff::Mask::kRows; ++y) {
		m.mask_pad(x, y, 227);
	}
	return m;
}

std::vector<LedgerCase> cases() {
	std::vector<LedgerCase> out;
	// Rows 1, 2, 4: the view as it opens.
	out.push_back({{.name = "opened", .steps = {}, .mask = sidebar_open()}, 1, true});
	// Row 5 (and 2, 4, 7): every column at three values, as `p23` presses them.
	for (uint8_t x = 0; x < 16; ++x) {
		out.push_back({{.name = "columns_" + std::to_string(x),
		                .steps = Steps{}.pad(x, 0).pad(x, 4).pad(x, 7).s,
		                .mask = sidebar_open()},
		               5,
		               true});
	}
	out.push_back(
	    {{.name = "two_pads", .steps = Steps{}.down(0, 3).down(0, 5).up(0, 5).up(0, 3).s, .mask = sidebar_open()},
	     5,
	     true});
	out.push_back(
	    {{.name = "stutter", .steps = Steps{}.down(15, 3).up(15, 3).pad(15, 6).s, .mask = sidebar_open()}, 6, true});
	out.push_back({{.name = "held_turn",
	                .steps = Steps{}.down(0, 4).turn(EncoderRole::Select, 3).up(0, 4).s,
	                .mask = sidebar_open()},
	               8,
	               true});
	out.push_back({{.name = "modes",
	                .steps = Steps{}
	                             .chord(ButtonId::Shift, ButtonId::Keyboard)
	                             .pad(0, 3)
	                             .turn(EncoderRole::Select, 3)
	                             .chord(ButtonId::Shift, ButtonId::Keyboard)
	                             .pad(2, 0)
	                             .turn(EncoderRole::Select, 1)
	                             .chord(ButtonId::Shift, ButtonId::Keyboard)
	                             .s,
	                .mask = sidebar_open()},
	               9,
	               true});
	out.push_back(
	    {{.name = "mode_back", .steps = Steps{}.chord(ButtonId::Shift, ButtonId::Keyboard).tap(ButtonId::Back).s}, 9});
	out.push_back(
	    {{.name = "undo", .steps = Steps{}.pad(0, 4).tap(ButtonId::Back).chord(ButtonId::Shift, ButtonId::Back).s},
	     11});
	out.push_back(
	    {{.name = "undo_two", .steps = Steps{}.pad(1, 4).pad(2, 4).tap(ButtonId::Back).s, .mask = undone_column(2)},
	     11,
	     true});
	out.push_back(
	    {{.name = "undo_held", .steps = Steps{}.down(0, 4).tap(ButtonId::Back).up(0, 4).s, .mask = undone_column(0)},
	     11,
	     true});
	out.push_back({{.name = "encoders",
	                .steps = Steps{}
	                             .turn(EncoderRole::Horizontal, 1)
	                             .turn(EncoderRole::Vertical, 1)
	                             .tap(ButtonId::XEnc)
	                             .tap(ButtonId::YEnc)
	                             .s},
	               14});
	return out;
}

} // namespace

// clang-format off
describe performance_differential("scenes/performance PerformanceScene against PerformanceView's frames", $ {
	it("plays every open case into legacy, which shows a frame for each step", _ {
		perf::Rig rig;
		g_rig = &rig;
		perf::LegacySide legacy{enter_legacy_view, rig.popups};
		for (const LedgerCase& lc : cases()) {
			if (lc.ported) {
				continue;
			}
			legacy.enter();
			const diff::Frame first = legacy.frame(diff::kFirstFrameMs);
			size_t lit = 0;
			for (const auto& row : first.pads) {
				for (const diff::Frame::Rgb& c : row) {
					lit += (c.r | c.g | c.b) != 0 ? 1 : 0;
				}
			}
			expect(lc.c.name + " lit pads " + std::to_string(lit > 0)).to_equal(lc.c.name + " lit pads 1");
			const size_t body = first.oled.find('\n', first.oled.find('\n') + 1); // after "P1" and the size line
			const bool oled_drawn = body != std::string::npos && first.oled.find('1', body) != std::string::npos;
			expect(lc.c.name + " oled drawn " + std::to_string(oled_drawn)).to_equal(lc.c.name + " oled drawn 1");
			uint32_t at = diff::kFirstFrameMs;
			for (const diff::Step& s : lc.c.steps) {
				legacy.feed(s, ++at);
				(void)legacy.frame(at);
			}
			expect(lc.ledger_row).to_be_greater_than(0);
		}
		g_rig = nullptr;
	});

	it("agrees with legacy on every ported case", _ {
		perf::Rig rig;
		g_rig = &rig;
		perf::LegacySide legacy{enter_legacy_view, rig.popups};
		perf::SceneSide scene{reseed_song, rig.popups};
		for (const LedgerCase& lc : cases()) {
			if (!lc.ported) {
				continue;
			}
			const std::optional<diff::Divergence> d = diff::run(lc.c, legacy, scene);
			expect(diff::report(lc.c, d)).to_equal(diff::report(lc.c, std::nullopt));
		}
		g_rig = nullptr;
	});
});

describe performance_layout_file("the performance view's layout file, written and read by legacy and the host", $ {
	it("reads what legacy writes: each column's param, its rows' values and its latched press", _ {
		perf::Rig rig;
		g_rig = &rig;
		enter_legacy_view();
		namespace gp = deluge::host::chains::param;
		PerformanceViewDifferentialProbe::layout()[3].param = gp::kModFXDepth;
		PerformanceViewDifferentialProbe::rows()[0][5] = 33;
		PerformanceViewDifferentialProbe::presses()[0].padPressHeld = true;
		PerformanceViewDifferentialProbe::presses()[0].yDisplay = 5;
		PerformanceViewDifferentialProbe::presses()[0].previousKnobPosition = -20;
		PerformanceViewDifferentialProbe::presses()[0].currentKnobPosition = 33;
		std::string bytes = PerformanceViewDifferentialProbe::legacy_file();
		const std::optional<deluge::ui::scenes::bind::PerformanceLayout> read = deluge::gui::shell_host::performance_layout_from_xml(
		    std::span{reinterpret_cast<uint8_t*>(bytes.data()), bytes.size()});
		expect(read.has_value()).to_be_true();
		if (read) {
			expect(id_of(read->columns[3].param)).to_equal(gp::kModFXDepth.value);
			expect(id_of(read->columns[0].param)).to_equal(gp::kLpfFrequency.value);
			expect(read->columns[0].row_values[5]).to_equal(33);
			expect(read->columns[0].held).to_be_true();
			expect(read->columns[0].held_row).to_equal(std::optional<int8_t>{5});
			expect(read->columns[0].previous_knob_pos).to_equal(std::optional<int32_t>{-20});
			expect(read->columns[1].held).to_be_false();
			for (size_t x = 0; x < 16; x++) {
				for (size_t y = 0; y < 8; y++) {
					expect(read->columns[x].row_values[y]).to_equal(PerformanceViewDifferentialProbe::rows()[x][y]);
				}
			}
		}
		g_rig = nullptr;
	});

	it("writes what legacy reads back the same", _ {
		perf::Rig rig;
		g_rig = &rig;
		enter_legacy_view();
		namespace gp = deluge::host::chains::param;
		deluge::ui::scenes::bind::PerformanceLayout layout{};
		for (size_t x = 0; x < 16; x++) {
			layout.columns[x].param = gp::kLpfFrequency;
			for (size_t y = 0; y < 8; y++) {
				layout.columns[x].row_values[y] = static_cast<int32_t>(y * 10) - 40;
			}
		}
		layout.columns[2].param = gp::kReverbAmount;
		layout.columns[4].param.reset();
		layout.columns[1].held = true;
		layout.columns[1].held_row = 6;
		layout.columns[1].previous_knob_pos = 12;
		PerformanceViewDifferentialProbe::legacy_reads(deluge::gui::shell_host::performance_layout_to_xml(layout));
		expect(id_of(PerformanceViewDifferentialProbe::layout()[2].param)).to_equal(gp::kReverbAmount.value);
		expect(PerformanceViewDifferentialProbe::rows()[3][7]).to_equal(30);
		expect(PerformanceViewDifferentialProbe::presses()[1].padPressHeld).to_be_true();
		expect(PerformanceViewDifferentialProbe::presses()[1].yDisplay).to_equal(6);
		expect(PerformanceViewDifferentialProbe::presses()[1].previousKnobPosition).to_equal(12);
		g_rig = nullptr;
	});

	it("writes back, byte for byte, the file legacy wrote", _ {
		perf::Rig rig;
		g_rig = &rig;
		enter_legacy_view();
		namespace gp = deluge::host::chains::param;
		PerformanceViewDifferentialProbe::layout()[6].param = gp::kTrebleFreq;
		PerformanceViewDifferentialProbe::layout()[9] = ParamsForPerformance{};
		PerformanceViewDifferentialProbe::rows()[2][1] = -7;
		PerformanceViewDifferentialProbe::presses()[5].padPressHeld = true;
		PerformanceViewDifferentialProbe::presses()[5].yDisplay = 2;
		PerformanceViewDifferentialProbe::presses()[5].previousKnobPosition = 40;
		std::string bytes = PerformanceViewDifferentialProbe::legacy_file();
		const std::optional<deluge::ui::scenes::bind::PerformanceLayout> read = deluge::gui::shell_host::performance_layout_from_xml(
		    std::span{reinterpret_cast<uint8_t*>(bytes.data()), bytes.size()});
		expect(read.has_value()).to_be_true();
		if (read) {
			expect(deluge::gui::shell_host::performance_layout_to_xml(*read)).to_equal(PerformanceViewDifferentialProbe::legacy_file());
		}
		g_rig = nullptr;
	});

	it("reads no layout from bytes that are not a layout file", _ {
		std::string bytes = "not a layout";
		expect(deluge::gui::shell_host::performance_layout_from_xml(
		           std::span{reinterpret_cast<uint8_t*>(bytes.data()), bytes.size()})
		           .has_value())
		    .to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(performance_differential_spec, performance_differential, performance_layout_file)
