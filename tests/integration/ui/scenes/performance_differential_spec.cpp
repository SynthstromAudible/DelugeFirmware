/// @file
/// @brief `PerformanceScene` against legacy `PerformanceView`, case by case, through the differential driver.
///
/// Each case names the completeness-ledger row it closes (the ledger is kept beside the branch, not in the tree).
/// A case whose row is still open plays into legacy alone, which proves its steps reach the view; the task that ports
/// the row runs it against the scene.

#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/performance_rig.h"

#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/views/automation_view.h"
#include "storage/storage_manager.h"

#include "cppspec.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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
	/// Legacy's `possiblyRefreshPerformanceViewDisplay` for @p param, by its runtime index, at @p knob_pos; the OLED
	/// redrawn after, as its render leaves it.
	static bool legacy_refresh(deluge::plugin::ParamId param, int32_t knob_pos) {
		const bool shown = performanceView.possiblyRefreshPerformanceViewDisplay(
		    deluge::modulation::params::Kind::UNPATCHED_GLOBAL,
		    static_cast<int32_t>(*deluge::host::chains::find_runtime_index(param)), knob_pos);
		return shown;
	}
	/// Legacy's editing modes, as the menu's route leaves them (its second open of the view aside: D230).
	static void legacy_editing_mode(bool param) {
		performanceView.defaultEditingMode = true;
		performanceView.editingParam = param;
		if (!param) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			performanceView.resetPerformanceView(currentSong->setupModelStackWithSongAsTimelineCounter(memory));
		}
		uiNeedsRendering(&performanceView);
		performanceView.renderOLED(deluge::hid::display::OLED::main);
	}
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
	/// @brief @p b released (a press made before the case, as the KEYBOARD press that opened the view).
	Steps& up(ButtonId b) {
		s.push_back(diff::Step::press(b, false));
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

/// @brief The main pads of @p f, as text: the sidebar is left out (an editing mode greys it, and legacy fades that in).
std::string main_pads(const diff::Frame& f) {
	static constexpr char kHex[] = "0123456789abcdef";
	std::string out;
	for (size_t y = 0; y < diff::Mask::kRows; ++y) {
		for (size_t x = 0; x < 16; ++x) {
			for (const uint8_t v : {f.pads[y][x].r, f.pads[y][x].g, f.pads[y][x].b}) {
				out += kHex[v >> 4];
				out += kHex[v & 0xF];
			}
			out += ' ';
		}
		out += '\n';
	}
	return out;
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

/// @brief The sidebar is the session's, drawn through the scene's port as legacy draws it; on the scene's own shell its
///        second column is left out (one of its pads reaches the frame one unit of blue apart, 005aa6 against 005aa5,
///        and the session's scroll moves which). Through the root view (the shim side) it is compared: legacy's pad
///        driver settles it.
diff::Mask sidebar_open() {
	diff::Mask m;
	for (size_t y = 0; y < diff::Mask::kRows; ++y) {
		m.mask_pad(17, y, 0);
	}
	return m;
}

/// @brief The sidebar under an editing mode's greyout: legacy fades it in over `kGreyoutSpeed` and the shell greys it
/// at
///        once, a fade the root host's side settles (its frames reach legacy's pad driver, which ramps them).
diff::Mask greyed_sidebar() {
	diff::Mask m;
	for (size_t y = 0; y < diff::Mask::kRows; ++y) {
		m.mask_pad(16, y, 0);
		m.mask_pad(17, y, 0);
	}
	return m;
}

/// @brief D229: BACK out of an editing mode, where legacy redraws no pad (its `closeUI` on the root returns first); the
///        sidebar is greyed until then too.
diff::Mask stale_after_back() {
	diff::Mask m;
	for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			m.mask_pad(x, y, 229);
		}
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
	                .mask = greyed_sidebar()},
	               9,
	               true});
	out.push_back({{.name = "save",
	                .steps = Steps{}
	                             .chord(ButtonId::Shift, ButtonId::Keyboard)
	                             .pad(0, 3)
	                             .turn(EncoderRole::Select, 4)
	                             .chord(ButtonId::Save, ButtonId::Keyboard)
	                             .s,
	                .mask = greyed_sidebar()},
	               10,
	               true});
	out.push_back({{.name = "mode_back",
	                .steps = Steps{}.chord(ButtonId::Shift, ButtonId::Keyboard).tap(ButtonId::Back).s,
	                .mask = stale_after_back()},
	               9,
	               true});
	out.push_back({{.name = "undo",
	                .steps = Steps{}.pad(0, 4).tap(ButtonId::Back).chord(ButtonId::Shift, ButtonId::Back).s,
	                .mask = undone_column(0)},
	               11,
	               true});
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
	                             .s,
	                .mask = sidebar_open()},
	               14,
	               true});
	return out;
}

} // namespace

/// @brief Where legacy's frozen answers are: `$PERFORMANCE_ORACLE_OUT` when it is set (the freezer writes there), the
///        source tree's otherwise.
std::filesystem::path oracle_dir() {
	if (const char* const out = std::getenv("PERFORMANCE_ORACLE_OUT"); out != nullptr && *out != '\0') {
		return std::filesystem::path{out};
	}
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "performance_oracle";
}

/// @brief Whether this run freezes legacy (runs it, and writes what it answered) rather than reading the frozen files.
bool freezing() {
	const char* const out = std::getenv("PERFORMANCE_ORACLE_OUT");
	return out != nullptr && *out != '\0';
}

/// @brief Write @p frames to the oracle's file for @p name.
void freeze(std::string_view name, const std::vector<diff::Frame>& frames) {
	std::filesystem::create_directories(oracle_dir());
	std::ofstream out{oracle_dir() / diff::frozen_file_name(name), std::ios::binary};
	out << diff::frozen_encode(frames);
}

/// @brief The frozen frames for @p name, or none when there is no such file or it does not decode.
std::optional<std::vector<diff::Frame>> frozen(std::string_view name) {
	const std::optional<std::string> text = diff::read_file(oracle_dir() / diff::frozen_file_name(name));
	return text ? diff::frozen_decode(*text) : std::nullopt;
}

/// @brief Legacy's one-frame answer @p name: @p live's, frozen as it is taken, while freezing; the frozen one
/// otherwise.
template <typename Live>
diff::Frame legacy_answer(std::string_view name, Live&& live) {
	if (freezing()) {
		diff::Frame f = live();
		freeze(name, {f});
		return f;
	}
	const std::optional<std::vector<diff::Frame>> frames = frozen(name);
	return frames && !frames->empty() ? frames->front() : diff::Frame{.model = "not frozen: " + std::string{name}};
}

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

	it("agrees with legacy on every ported case through the root view on the firmware's shell", _ {
		perf::Rig rig;
		g_rig = &rig;
		perf::LegacySide legacy{enter_legacy_view, rig.popups};
		perf::ShimSide shim{reseed_song, rig.popups};
		for (const LedgerCase& lc : cases()) {
			if (!lc.ported) {
				continue;
			}
			// The pads the scene's own shell leaves out for the root host to settle (D-row 0: the greyout's fade, the
			// sidebar's one unit of blue) are compared here, where the frames go through legacy's pad driver.
			diff::Case c = lc.c;
			if (c.mask.pads_d_row == 0) {
				c.mask.pads.reset();
			}
			const std::optional<diff::Divergence> d = diff::run(c, legacy, shim);
			expect(diff::report(c, d)).to_equal(diff::report(c, std::nullopt));
		}
		g_rig = nullptr;
	});

	it("agrees with legacy's frozen frames on every ported case, on the scene's shell and through the root view", _ {
		perf::Rig rig;
		g_rig = &rig;
		for (const LedgerCase& lc : cases()) {
			if (!lc.ported) {
				continue;
			}
			std::vector<diff::Frame> frames;
			if (freezing()) {
				perf::LegacySide legacy{enter_legacy_view, rig.popups};
				frames = diff::record(lc.c, legacy);
				freeze(lc.c.name, frames);
				const std::optional<std::vector<diff::Frame>> back = frozen(lc.c.name);
				expect(back.has_value()).to_be_true(lc.c.name + " decodes");
				if (back) {
					expect(diff::frozen_encode(*back)).to_equal(diff::frozen_encode(frames));
				}
			}
			else {
				const std::optional<std::vector<diff::Frame>> read = frozen(lc.c.name);
				expect(read.has_value()).to_be_true(lc.c.name + " is frozen");
				if (!read) {
					continue;
				}
				frames = *read;
			}
			expect(frames.size()).to_equal(lc.c.steps.size() + 1);
			{
				diff::FrozenSide legacy{frames};
				perf::SceneSide scene{reseed_song, rig.popups};
				expect(diff::report(lc.c, diff::run(lc.c, legacy, scene))).to_equal(std::string{});
			}
			{
				diff::Case c = lc.c;
				if (c.mask.pads_d_row == 0) {
					c.mask.pads.reset();
				}
				diff::FrozenSide legacy{frames};
				perf::ShimSide shim{reseed_song, rig.popups};
				expect(diff::report(c, diff::run(c, legacy, shim))).to_equal(std::string{});
			}
		}
		g_rig = nullptr;
	});
});

/// @brief A layout as the host's port carries it: every column on the low-pass filter, its rows a ramp, two columns on
///        other params and one latched.
deluge::ui::scenes::bind::PerformanceLayout host_layout() {
	namespace gp = deluge::host::chains::param;
	deluge::ui::scenes::bind::PerformanceLayout layout{};
	for (size_t x = 0; x < 16; x++) {
		layout.columns[x].param = gp::kLpfFrequency;
		for (size_t y = 0; y < 8; y++) {
			layout.columns[x].row_values[y] = static_cast<int32_t>(y * 10) - 40;
		}
	}
	layout.columns[2].param = gp::kReverbAmount;
	layout.columns[7].param = gp::kModFXDepth;
	layout.columns[1].held = true;
	layout.columns[1].held_row = 6;
	layout.columns[1].previous_knob_pos = 12;
	return layout;
}

/// @brief The layout file legacy writes with some columns moved, one emptied, rows edited and two presses latched.
std::string legacy_written_file() {
	return legacy_answer("layout_file_legacy_wrote", [] {
		       namespace gp = deluge::host::chains::param;
		       perf::Rig rig;
		       g_rig = &rig;
		       enter_legacy_view();
		       PerformanceViewDifferentialProbe::layout()[3].param = gp::kModFXDepth;
		       PerformanceViewDifferentialProbe::layout()[6].param = gp::kTrebleFreq;
		       PerformanceViewDifferentialProbe::layout()[9] = ParamsForPerformance{};
		       PerformanceViewDifferentialProbe::rows()[0][5] = 33;
		       PerformanceViewDifferentialProbe::rows()[2][1] = -7;
		       PerformanceViewDifferentialProbe::presses()[0].padPressHeld = true;
		       PerformanceViewDifferentialProbe::presses()[0].yDisplay = 5;
		       PerformanceViewDifferentialProbe::presses()[0].previousKnobPosition = -20;
		       PerformanceViewDifferentialProbe::presses()[0].currentKnobPosition = 33;
		       PerformanceViewDifferentialProbe::presses()[5].padPressHeld = true;
		       PerformanceViewDifferentialProbe::presses()[5].yDisplay = 2;
		       PerformanceViewDifferentialProbe::presses()[5].previousKnobPosition = 40;
		       diff::Frame f{.model = PerformanceViewDifferentialProbe::legacy_file()};
		       g_rig = nullptr;
		       return f;
	       })
	    .model;
}

/// @brief The layout file legacy writes again after reading the host's file for `host_layout()`.
std::string legacy_rewrote_host_file() {
	return legacy_answer("layout_file_legacy_rewrote", [] {
		       perf::Rig rig;
		       g_rig = &rig;
		       enter_legacy_view();
		       PerformanceViewDifferentialProbe::legacy_reads(
		           deluge::gui::shell_host::performance_layout_to_xml(host_layout()));
		       diff::Frame f{.model = PerformanceViewDifferentialProbe::legacy_file()};
		       g_rig = nullptr;
		       return f;
	       })
	    .model;
}

describe performance_layout_file("the performance view's layout file, written and read by legacy and the host", $ {
	it("reads what legacy writes: each column's param, its rows' values and its latched presses", _ {
		namespace gp = deluge::host::chains::param;
		std::string bytes = legacy_written_file();
		const std::optional<deluge::ui::scenes::bind::PerformanceLayout> read =
		    deluge::gui::shell_host::performance_layout_from_xml(
		        std::span{reinterpret_cast<uint8_t*>(bytes.data()), bytes.size()});
		expect(read.has_value()).to_be_true();
		if (read) {
			expect(id_of(read->columns[0].param)).to_equal(gp::kLpfFrequency.value);
			expect(id_of(read->columns[3].param)).to_equal(gp::kModFXDepth.value);
			expect(id_of(read->columns[6].param)).to_equal(gp::kTrebleFreq.value);
			expect(id_of(read->columns[9].param)).to_equal(0u);
			expect(read->columns[0].row_values[5]).to_equal(33);
			expect(read->columns[2].row_values[1]).to_equal(-7);
			expect(read->columns[0].held).to_be_true();
			expect(read->columns[0].held_row).to_equal(std::optional<int8_t>{5});
			expect(read->columns[0].previous_knob_pos).to_equal(std::optional<int32_t>{-20});
			expect(read->columns[5].held).to_be_true();
			expect(read->columns[5].held_row).to_equal(std::optional<int8_t>{2});
			expect(read->columns[5].previous_knob_pos).to_equal(std::optional<int32_t>{40});
			expect(read->columns[1].held).to_be_false();
		}
	});

	it("writes back, byte for byte, the file legacy wrote", _ {
		const std::string file = legacy_written_file();
		std::string bytes = file; // the reader parses in place
		const std::optional<deluge::ui::scenes::bind::PerformanceLayout> read =
		    deluge::gui::shell_host::performance_layout_from_xml(
		        std::span{reinterpret_cast<uint8_t*>(bytes.data()), bytes.size()});
		expect(read.has_value()).to_be_true();
		if (read) {
			expect(deluge::gui::shell_host::performance_layout_to_xml(*read)).to_equal(file);
		}
	});

	it("writes a file legacy reads back the same: legacy's own file for what it read is the host's, byte for byte", _ {
		expect(deluge::gui::shell_host::performance_layout_to_xml(host_layout())).to_equal(legacy_rewrote_host_file());
	});

	it("reads no layout from bytes that are not a layout file", _ {
		std::string bytes = "not a layout";
		expect(deluge::gui::shell_host::performance_layout_from_xml(
		           std::span{reinterpret_cast<uint8_t*>(bytes.data()), bytes.size()})
		           .has_value())
		    .to_be_false();
	});
});

/// @brief What both sides showed after an outside write.
struct Both {
	bool legacy_shown;
	bool scene_shown;
	std::string legacy_oled;
	std::string scene_oled;
	std::string legacy_pads;
	std::string scene_pads;
};

describe performance_outside_writes("an outside write to a param, and the menu's editing mode, against legacy's", $ {
	/// After @p press, @p legacy_act on legacy's view (frozen as @p name) and @p scene_act on the scene; their frames
	/// after compared.
	auto both = [](std::string_view name, const std::vector<diff::Step>& press, auto&& legacy_act, auto&& scene_act) {
		const diff::Frame lf = legacy_answer(name, [&] {
			perf::Rig rig;
			g_rig = &rig;
			perf::LegacySide legacy{enter_legacy_view, rig.popups};
			legacy.enter();
			uint32_t ms = 0;
			(void)legacy.frame(ms);
			for (const diff::Step& st : press) {
				legacy.feed(st, ++ms);
				(void)legacy.frame(ms);
			}
			const bool shown = legacy_act();
			diff::Frame f = legacy.frame(++ms);
			f.model = shown ? "shown" : "not shown";
			f.popups.clear();
			g_rig = nullptr;
			return f;
		});
		perf::Rig rig;
		g_rig = &rig;
		perf::SceneSide scene{reseed_song, rig.popups};
		scene.enter();
		uint32_t ms = 0;
		(void)scene.frame(ms);
		for (const diff::Step& st : press) {
			scene.feed(st, ++ms);
			(void)scene.frame(ms);
		}
		const bool scene_shown = scene_act();
		const diff::Frame sf = scene.frame(++ms);
		g_rig = nullptr;
		return Both{lf.model == "shown", scene_shown, lf.oled, sf.oled, main_pads(lf), main_pads(sf)};
	};
	namespace gp = deluge::host::chains::param;

	it("shows the held column's param at the written value, and claims the write", _ {
		const Both r = both("outside_held_param", Steps{}.down(0, 4).s, [] { return PerformanceViewDifferentialProbe::legacy_refresh(gp::kLpfFrequency, 20); },
		     [] { return deluge::ui::scenes::performance::performance_scene().showing_param(gp::kLpfFrequency, 20); });
		expect(r.scene_shown).to_equal(r.legacy_shown);
		expect(r.scene_oled).to_equal(r.legacy_oled);
		expect(r.scene_pads).to_equal(r.legacy_pads);
	});

	it("leaves the display and the write alone for a param the held column does not hold", _ {
		const Both r = both("outside_other_param", Steps{}.down(0, 4).s, [] { return PerformanceViewDifferentialProbe::legacy_refresh(gp::kReverbAmount, 20); },
		     [] { return deluge::ui::scenes::performance::performance_scene().showing_param(gp::kReverbAmount, 20); });
		expect(r.scene_shown).to_equal(r.legacy_shown);
		expect(r.scene_oled).to_equal(r.legacy_oled);
		expect(r.scene_pads).to_equal(r.legacy_pads);
	});

	it("brings the view's own display back when no column is held", _ {
		const Both r = both("outside_no_press", Steps{}.pad(0, 4).s, [] { return PerformanceViewDifferentialProbe::legacy_refresh(gp::kLpfFrequency, 20); },
		     [] { return deluge::ui::scenes::performance::performance_scene().showing_param(gp::kLpfFrequency, 20); });
		expect(r.scene_shown).to_equal(r.legacy_shown);
		expect(r.scene_oled).to_equal(r.legacy_oled);
		expect(r.scene_pads).to_equal(r.legacy_pads);
	});

	it("takes value editing from the menu, the latched columns let go", _ {
		const Both r = both("outside_value_editing", Steps{}.pad(0, 4).s,
		     [] {
			     PerformanceViewDifferentialProbe::legacy_editing_mode(false);
			     return false;
		     },
		     [] {
			     deluge::ui::scenes::performance::performance_scene().set_editing_mode(deluge::ui::scenes::performance::EditingMode::Value);
			     return false;
		     });
		expect(r.scene_shown).to_equal(r.legacy_shown);
		expect(r.scene_oled).to_equal(r.legacy_oled);
		expect(r.scene_pads).to_equal(r.legacy_pads);
	});

	it("takes param editing from the menu, the columns kept", _ {
		const Both r = both("outside_param_editing", Steps{}.pad(0, 4).s,
		     [] {
			     PerformanceViewDifferentialProbe::legacy_editing_mode(true);
			     return false;
		     },
		     [] {
			     deluge::ui::scenes::performance::performance_scene().set_editing_mode(deluge::ui::scenes::performance::EditingMode::Param);
			     return false;
		     });
		expect(r.scene_shown).to_equal(r.legacy_shown);
		expect(r.scene_oled).to_equal(r.legacy_oled);
		expect(r.scene_pads).to_equal(r.legacy_pads);
	});
});
/// @brief Where an exit left each side: the root's type, whether a menu is over it, whether a stutter is still on, and
///        whether the view's editing mode is still on.
struct Exit {
	int legacy_root;
	int shim_root;
	bool legacy_menu;
	bool shim_menu;
	bool legacy_stutter;
	bool shim_stutter;
	bool legacy_editing;
	bool shim_editing;
};

/// @brief Play @p steps (the last at @p last_ms) into legacy's view seated as the root and into the scene's root view,
///        @p setup run on each side's fresh song first (@p peek: the view opened by a KEYBOARD press at its entry).
template <typename Setup>
Exit exit_through(std::string_view name, const std::vector<diff::Step>& steps, Setup&& setup, bool peek = false,
                  uint32_t last_ms = 0) {
	Exit out{};
	perf::Rig rig;
	g_rig = &rig;
	const diff::Frame answer = legacy_answer(name, [&] {
		perf::LegacySide legacy{enter_legacy_view, rig.popups};
		legacy.enter();
		setup();
		setRootUILowLevel(&performanceView);
		if (peek) {
			performanceView.timeKeyboardShortcutPress = AudioEngine::audioSampleTimer;
		}
		uint32_t ms = 0;
		for (size_t i = 0; i < steps.size(); ++i) {
			ms = i + 1 == steps.size() && last_ms != 0 ? last_ms : ms + 1;
			legacy.feed(steps[i], ms);
		}
		diff::Frame f{.model = std::format("root={} menu={} stutter={} editing={}",
		                                   static_cast<int>(getRootUI()->getUIType()),
		                                   static_cast<int>(getCurrentUI() == &shellHostUI),
		                                   static_cast<int>(isUIModeActive(UI_MODE_STUTTERING)),
		                                   static_cast<int>(performanceView.defaultEditingMode))};
		currentUIMode = UI_MODE_NONE;
		nullifyUIs();
		return f;
	});
	int root = -1;
	int menu = 0;
	int stutter = 0;
	int editing = 0;
	(void)std::sscanf(answer.model.c_str(), "root=%d menu=%d stutter=%d editing=%d", &root, &menu, &stutter, &editing);
	out.legacy_root = root;
	out.legacy_menu = menu != 0;
	out.legacy_stutter = stutter != 0;
	out.legacy_editing = editing != 0;
	{
		perf::ShimSide shim{reseed_song, rig.popups};
		shim.enter();
		setup();
		auto& scene = deluge::ui::scenes::performance::performance_scene();
		if (peek) {
			scene.keyboard_peek_from(deluge::gui::ui::shellRuntime().nowMs());
		}
		uint32_t ms = 0;
		for (size_t i = 0; i < steps.size(); ++i) {
			ms = i + 1 == steps.size() && last_ms != 0 ? last_ms : ms + 1;
			shim.feed(steps[i], ms);
			(void)shim.frame(ms);
		}
		out.shim_root = static_cast<int>(getRootUI()->getUIType());
		out.shim_menu = getCurrentUI() == &shellHostUI;
		out.shim_stutter = isUIModeActive(UI_MODE_STUTTERING);
		out.shim_editing = scene.state().mode != deluge::ui::scenes::performance::EditingMode::Off;
		currentUIMode = UI_MODE_NONE;
	}
	g_rig = nullptr;
	return out;
}

/// @brief The song came from the arranger (its automation view off, or on).
void from_arranger() {
	currentSong->persistentView.lastClipInstanceEnteredStartPos = 0;
	automationView.onArrangerView = false;
}
void from_arranger_automation() {
	currentSong->persistentView.lastClipInstanceEnteredStartPos = 0;
	automationView.onArrangerView = true;
}
void from_session() {}

describe performance_exits("the view's exits, through the root view, against legacy's", $ {
	it("goes back to the session on KEYBOARD", _ {
		const Exit e = exit_through("exit_keyboard_session", Steps{}.tap(ButtonId::Keyboard).s, from_session);
		expect(e.shim_root).to_equal(e.legacy_root);
		expect(e.shim_root).to_equal(static_cast<int>(UIType::SESSION));
	});

	it("goes back to the arranger on KEYBOARD when the song came from it", _ {
		const Exit e = exit_through("exit_keyboard_arranger", Steps{}.tap(ButtonId::Keyboard).s, from_arranger);
		expect(e.shim_root).to_equal(e.legacy_root);
		expect(e.shim_root).to_equal(static_cast<int>(UIType::ARRANGER));
	});

	it("goes back to the arranger's automation view on KEYBOARD when the song came from it", _ {
		const Exit e = exit_through("exit_keyboard_automation", Steps{}.tap(ButtonId::Keyboard).s, from_arranger_automation);
		automationView.onArrangerView = false;
		expect(e.shim_root).to_equal(e.legacy_root);
		expect(e.shim_root).to_equal(static_cast<int>(UIType::AUTOMATION));
	});

	it("goes back when the KEYBOARD press that opened it is released after the hold time (the peek)", _ {
		const Exit e = exit_through("exit_peek_after_hold", Steps{}.up(ButtonId::Keyboard).s, from_session, true, 2000);
		expect(e.shim_root).to_equal(e.legacy_root);
		expect(e.shim_root).to_equal(static_cast<int>(UIType::SESSION));
	});

	it("stays when the KEYBOARD press that opened it is released at once", _ {
		const Exit e = exit_through("exit_peek_before_hold", Steps{}.up(ButtonId::Keyboard).s, from_session, true, 1);
		expect(e.shim_root).to_equal(e.legacy_root);
		expect(e.shim_root).to_equal(static_cast<int>(UIType::PERFORMANCE));
	});

	it("leaves its editing mode off when it goes", _ {
		const Exit e =
		    exit_through("exit_editing_off", Steps{}.chord(ButtonId::Shift, ButtonId::Keyboard).tap(ButtonId::Keyboard).s, from_session);
		expect(e.shim_root).to_equal(e.legacy_root);
		expect(e.shim_editing).to_equal(e.legacy_editing);
	});

	it("opens the current clip on CLIP, as legacy does", _ {
		const Exit e = exit_through("exit_clip", Steps{}.tap(ButtonId::Clip).s, from_session);
		expect(e.shim_root).to_equal(e.legacy_root);
	});

	it("releases a held stutter on CLIP", _ {
		const Exit e = exit_through("exit_stutter_clip", Steps{}.down(15, 3).tap(ButtonId::Clip).s, from_session);
		expect(e.shim_stutter).to_equal(e.legacy_stutter);
		expect(e.shim_stutter).to_be_false();
		expect(e.shim_root).to_equal(e.legacy_root);
	});

	it("opens the song's menu on SELECT", _ {
		const Exit e = exit_through("exit_select_menu", Steps{}.tap(ButtonId::SelectEnc).s, from_session);
		expect(e.shim_menu).to_equal(e.legacy_menu);
		expect(e.shim_menu).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(performance_differential_spec, performance_differential, performance_layout_file,
            performance_outside_writes, performance_exits)
