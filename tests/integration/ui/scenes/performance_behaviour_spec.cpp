/// @file
/// @brief The performance scene's behaviour: which song param a pad sets and to what value, a press latching or
///        returning the param on release, the editing modes, the layout file's save and load, and the columns
///        following the song through an undo.
///
/// The rules are origin/main:src/deluge/gui/views/performance_view.cpp. The song is a fake: its params are plain
/// knob positions the scene reads and writes, so a press's effect is read back from the param, not from the scene.

#include "host/chains/params.h"
#include "plugin/types/param.h"
#include "ui/scenes/bind/ports/device_actions.h"
#include "ui/scenes/bind/ports/performance_layouts.h"
#include "ui/scenes/bind/ports/performance_params.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/performance/performance_state.h"
#include "ui/scenes/profile.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"
#include "unit/ui/widgets/support/frames.h"

#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "support/spec_main.h"

#include "cppspec.hpp"

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace perf = deluge::ui::scenes::performance;
namespace gp = deluge::host::chains::param;
using deluge::plugin::ParamId;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief The song's FX params as plain knob positions, with the writes and undo steps the scene made.
class FakeParams final : public bind::PerformanceParams {
public:
	std::map<uint32_t, int32_t> knobs;
	std::vector<std::pair<uint32_t, int32_t>> writes;
	int closed_steps = 0;
	bool stutter_on = false;
	bool quantized = false;
	uint32_t generation = 0;

	FakeParams() {
		for (const perf::SongParam& p : perf::song_params()) {
			knobs[p.param.value] = 0;
		}
	}
	[[nodiscard]] std::optional<int32_t> knob_pos(ParamId param) const override {
		const auto found = knobs.find(param.value);
		return found == knobs.end() ? std::nullopt : std::optional<int32_t>{found->second};
	}
	/// Each write, step close and fold, in order: `write <param> <knob>`, `close`, `fold on`, `fold off`.
	std::vector<std::string> calls;

	bool set_knob_pos(ParamId param, int32_t knob_pos) override {
		if (!knobs.contains(param.value)) {
			return false;
		}
		knobs[param.value] = knob_pos;
		writes.emplace_back(param.value, knob_pos);
		calls.push_back(std::format("write {} {}", param.value, knob_pos));
		return true;
	}
	void close_step() override {
		++closed_steps;
		calls.emplace_back("close");
	}
	void fold_writes(bool on) override { calls.emplace_back(on ? "fold on" : "fold off"); }
	void stutter(bool on) override { stutter_on = on; }
	[[nodiscard]] bool stuttering() const override { return stutter_on; }
	[[nodiscard]] std::string_view name(ParamId) const override { return "param"; }
	[[nodiscard]] bool quantized_stutter(ParamId param) const override {
		return quantized && param == gp::kStutterRate;
	}
	[[nodiscard]] int32_t display_value(ParamId, int32_t knob_pos) const override { return knob_pos; }
	[[nodiscard]] uint32_t undo_generation() const override { return generation; }
	/// @brief An undo that put @p param back to @p knob_pos.
	void undo_to(ParamId param, int32_t knob_pos) {
		knobs[param.value] = knob_pos;
		++generation;
	}
};

/// @brief The card's layout file as a value, and the writes the scene made to it.
class FakeLayouts final : public bind::PerformanceLayouts {
public:
	bind::LayoutRead state = bind::LayoutRead::Absent;
	bind::PerformanceLayout file{};
	std::vector<bind::PerformanceLayout> written;
	bool accepts = true;
	int reads = 0;

	void request_read() override { ++reads; }
	[[nodiscard]] bind::LayoutRead poll(bind::PerformanceLayout& out) override {
		out = file;
		return state;
	}
	bool write(const bind::PerformanceLayout& layout) override {
		if (!accepts) {
			return false;
		}
		written.push_back(layout);
		file = layout;
		state = bind::LayoutRead::Ready;
		return true;
	}
};

/// @brief The device's actions, counting the history wipes asked for.
class FakeDeviceActions final : public bind::DeviceActions {
public:
	int wipes = 0;
	void save_settings() override {}
	void delete_all_logs() override { ++wipes; }
	void reset_settings() override {}
	void reset_community_features() override {}
	void reset_midi_follow() override {}
	void reset_midi_devices() override {}
	void factory_reset() override {}
};

/// @brief The scene over fake params and a fake layout file, fed events at a clock it advances.
struct Harness {
	FakeParams params;
	FakeLayouts layouts;
	FakeDeviceActions device;
	bind::Ports ports{};
	deluge::ui::shell::ButtonSet held{};
	deluge::ui::widgets::core::PadMask pads{};
	bool shift = false;
	uint32_t now_ms = 1000;

	static perf::PerformanceScene& scene() { return perf::performance_scene(); }
	[[nodiscard]] const perf::PerformanceState& state() const { return scene().state(); }

	Harness() {
		ports.performance = &params;
		ports.performance_layouts = &layouts;
		ports.device_actions = &device;
		scene().set_ports(&ports);
		scene().reset();
		scene().open(std::nullopt, nullptr);
		poll();
	}
	Harness(const Harness&) = delete;
	Harness& operator=(const Harness&) = delete;
	~Harness() {
		scene().reset();
		scene().set_ports(nullptr);
	}

	/// @brief A frame, which is when the scene reads the layout file and follows the song.
	void poll() {
		deluge::ui::test::Rig48 oled;
		oled.begin_tick(now_ms);
		scene().render_oled(deluge::ui::shell::SurfaceRole::Main, oled.frame);
	}
	deluge::ui::shell::Result send(const deluge::ui::shell::UiEvent& event) {
		now_ms += 10;
		const deluge::ui::shell::UiContext ctx{held, pads, shift, false, now_ms, deluge::ui::scenes::deluge_profile()};
		return scene().handle(event, ctx);
	}
	void down(uint8_t x, uint8_t y) {
		(void)send({.kind = deluge::ui::shell::UiEvent::Kind::Pad, .x = x, .y = y, .velocity = 64, .on = true});
	}
	void up(uint8_t x, uint8_t y) {
		(void)send({.kind = deluge::ui::shell::UiEvent::Kind::Pad, .x = x, .y = y, .velocity = 0, .on = false});
	}
	/// @brief A press let go inside the hold time.
	void tap(uint8_t x, uint8_t y) {
		down(x, y);
		up(x, y);
	}
	/// @brief A press let go after the hold time.
	void hold(uint8_t x, uint8_t y, uint32_t ms = 500) {
		down(x, y);
		now_ms += ms;
		up(x, y);
	}
	deluge::ui::shell::Result button(ButtonId b, bool on) {
		held.set(b, on);
		if (b == ButtonId::Shift) {
			shift = on;
		}
		return send({.kind = deluge::ui::shell::UiEvent::Kind::Button, .on = on, .button = b});
	}
	void press(ButtonId b) {
		(void)button(b, true);
		(void)button(b, false);
	}
	void turn(int32_t detents) {
		(void)send({.kind = deluge::ui::shell::UiEvent::Kind::Encoder,
		            .encoder = EncoderRole::Select,
		            .delta = static_cast<int8_t>(detents)});
	}
	/// @brief SHIFT + KEYBOARD, once: the next editing mode.
	void walk_mode() {
		(void)button(ButtonId::Shift, true);
		(void)button(ButtonId::Keyboard, true);
		(void)button(ButtonId::Keyboard, false);
		(void)button(ButtonId::Shift, false);
	}
	/// @brief A hold of @p b with KEYBOARD pressed: SAVE + KEYBOARD, or LOAD + KEYBOARD.
	void chord(ButtonId b) {
		(void)button(b, true);
		(void)button(ButtonId::Keyboard, true);
		(void)button(ButtonId::Keyboard, false);
		(void)button(b, false);
	}
	/// @return The knob position of @p param.
	[[nodiscard]] int32_t knob(ParamId param) const { return params.knobs.at(param.value); }
	/// @return Whether the answer of @p r carries a popup.
	static bool popped(const deluge::ui::shell::Result& r) {
		for (const auto& a : r.actions) {
			if (a.kind == deluge::ui::shell::Action::Kind::Popup) {
				return true;
			}
		}
		return false;
	}
};

constexpr int kLpf = 0;      // default column 0: LPF frequency
constexpr int kReverb = 6;   // default column 6: reverb amount
constexpr int kDelayAmt = 7; // default column 7: delay feedback
constexpr int kStutter = 15; // default column 15: stutter rate
constexpr int kBass = 4;     // default column 4: bass

} // namespace

// clang-format off
describe performance_pads("performance scene: what a pad sets", $ {
	it("starts on the default layout: sixteen columns, each with its own song param and eight rising values", _ {
		Harness h;
		const auto& layout = h.state().layout;
		for (size_t x = 0; x < perf::kColumns; ++x) {
			expect(layout[x].param.has_value()).to_be_true();
			for (size_t y = 1; y < perf::kRows; ++y) {
				expect(layout[x].row_values[y]).to_be_greater_than(layout[x].row_values[y - 1]);
			}
		}
		expect(layout[kLpf].param->value).to_equal(gp::kLpfFrequency.value);
		expect(layout[kStutter].param->value).to_equal(gp::kStutterRate.value);
	});

	it("sets a column's param to the value of the row pressed, and no other param", _ {
		Harness h;
		const int32_t value = h.state().layout[kReverb].row_values[5];
		h.down(kReverb, 5);
		expect(h.knob(gp::kReverbAmount)).to_equal(value);
		expect(h.knob(gp::kLpfFrequency)).to_equal(0);
		expect(h.params.writes.size()).to_equal(size_t{1});
		h.up(kReverb, 5);
	});

	it("gives the delay column values no higher than half, and every other column the full range", _ {
		Harness h;
		for (size_t y = 0; y < perf::kRows; ++y) {
			expect(h.state().layout[kDelayAmt].row_values[y]).to_be_less_than(0);
			expect(h.state().layout[kBass].row_values[y]).to_be_between(-64, 64);
		}
		expect(h.state().layout[kBass].row_values[0]).to_equal(-64);
		expect(h.state().layout[kBass].row_values[perf::kRows - 1]).to_equal(64);
	});

	it("returns the param to where it was when a press is held past the hold time and let go", _ {
		Harness h;
		h.params.knobs[gp::kReverbAmount.value] = 17;
		h.down(kReverb, 7);
		expect(h.knob(gp::kReverbAmount)).to_equal(h.state().layout[kReverb].row_values[7]);
		h.now_ms += 500;
		h.up(kReverb, 7);
		expect(h.knob(gp::kReverbAmount)).to_equal(17);
		expect(h.state().press[kReverb].row.has_value()).to_be_false();
	});

	it("keeps the value on a short tap, latched on its row", _ {
		Harness h;
		h.params.knobs[gp::kReverbAmount.value] = 17;
		h.tap(kReverb, 2);
		const int32_t value = h.state().layout[kReverb].row_values[2];
		expect(h.knob(gp::kReverbAmount)).to_equal(value);
		expect(h.state().press[kReverb].row.value_or(-1)).to_equal(2);
		expect(h.state().press[kReverb].latched).to_be_true();
	});

	it("lets a latched column go on a tap of the same row, back to where the param was before the first press", _ {
		Harness h;
		h.params.knobs[gp::kReverbAmount.value] = 17;
		h.tap(kReverb, 2);
		h.tap(kReverb, 2);
		expect(h.knob(gp::kReverbAmount)).to_equal(17);
		expect(h.state().press[kReverb].latched).to_be_false();
	});

	it("moves a latched column to another row on a press there, and still returns to the first original value", _ {
		Harness h;
		h.params.knobs[gp::kReverbAmount.value] = 17;
		h.tap(kReverb, 2);
		h.tap(kReverb, 6);
		expect(h.knob(gp::kReverbAmount)).to_equal(h.state().layout[kReverb].row_values[6]);
		h.tap(kReverb, 6);
		expect(h.knob(gp::kReverbAmount)).to_equal(17);
	});

	it("holds two columns at once, each on its own param", _ {
		Harness h;
		h.down(kLpf, 3);
		h.down(kBass, 6);
		expect(h.knob(gp::kLpfFrequency)).to_equal(h.state().layout[kLpf].row_values[3]);
		expect(h.knob(gp::kBass)).to_equal(h.state().layout[kBass].row_values[6]);
		h.up(kLpf, 3);
		h.up(kBass, 6);
	});

	it("ends a stutter press by letting the param go on release, however short, and never latches it", _ {
		Harness h;
		h.down(kStutter, 4);
		expect(h.params.stutter_on).to_be_true();
		h.up(kStutter, 4);
		expect(h.state().press[kStutter].latched).to_be_false();
		expect(h.knob(gp::kStutterRate)).to_equal(0);
	});

	it("does nothing for a pad in a column with no param", _ {
		Harness h;
		h.walk_mode();
		h.walk_mode(); // param editing: the shortcut and the column it is already on clear that column
		const perf::SongParam& treble = *perf::shortcut_at(11, 6);
		expect(static_cast<int>(treble.param.value)).to_equal(static_cast<int>(gp::kTreble.value));
		h.down(11, 6);
		h.down(5, 0); // column 5 is the treble's already
		h.up(5, 0);
		h.up(11, 6);
		h.walk_mode(); // off again
		expect(h.state().layout[5].param.has_value()).to_be_false();
		h.params.writes.clear();
		h.tap(5, 3);
		expect(h.params.writes.empty()).to_be_true();
	});

	it("sets nothing for a pad with SHIFT held", _ {
		Harness h;
		(void)h.button(ButtonId::Shift, true);
		h.tap(kReverb, 5);
		(void)h.button(ButtonId::Shift, false);
		expect(h.params.writes.empty()).to_be_true();
	});

	it("ends each press's undo step when it is let go, so the next press has its own", _ {
		Harness h;
		h.tap(kLpf, 1);
		const int after_first = h.params.closed_steps;
		expect(after_first).to_be_greater_than(0);
		h.tap(kBass, 1);
		expect(h.params.closed_steps).to_be_greater_than(after_first);
	});

	it("gives up the earlier column's latch when a second column on the same param is pressed", _ {
		Harness h;
		h.walk_mode(); // value editing
		h.walk_mode(); // param editing
		// Column 0 and column 1 both take the bass shortcut pad's param.
		const perf::SongParam* bass = perf::shortcut_at(10, 6); // the bass shortcut
		expect(static_cast<int>(bass->param.value)).to_equal(static_cast<int>(gp::kBass.value));
		for (const int col : {0, 1}) {
			h.down(10, 6);
			h.down(static_cast<uint8_t>(col), 0);
			h.up(static_cast<uint8_t>(col), 0);
			h.up(10, 6);
		}
		h.walk_mode(); // off
		expect(h.state().layout[0].param.value_or(ParamId{}).value).to_equal(gp::kBass.value);
		expect(h.state().layout[1].param.value_or(ParamId{}).value).to_equal(gp::kBass.value);
		h.tap(0, 2);
		expect(h.state().press[0].latched).to_be_true();
		h.tap(1, 5);
		expect(h.state().press[0].latched).to_be_false();
		expect(h.state().press[0].row.has_value()).to_be_false();
		expect(h.state().press[1].row.value_or(-1)).to_equal(5);
	});
});

describe performance_modes("performance scene: the editing modes", $ {
	it("walks off, value editing, param editing, off on SHIFT + KEYBOARD", _ {
		Harness h;
		expect(static_cast<int>(h.state().mode)).to_equal(static_cast<int>(perf::EditingMode::Off));
		h.walk_mode();
		expect(static_cast<int>(h.state().mode)).to_equal(static_cast<int>(perf::EditingMode::Value));
		h.walk_mode();
		expect(static_cast<int>(h.state().mode)).to_equal(static_cast<int>(perf::EditingMode::Param));
		h.walk_mode();
		expect(static_cast<int>(h.state().mode)).to_equal(static_cast<int>(perf::EditingMode::Off));
	});

	it("leaves an editing mode on BACK", _ {
		Harness h;
		h.walk_mode();
		h.press(ButtonId::Back);
		expect(static_cast<int>(h.state().mode)).to_equal(static_cast<int>(perf::EditingMode::Off));
	});

	it("edits the held row's value with SELECT in value editing, writing it to the param as it goes", _ {
		Harness h;
		h.walk_mode();
		const int32_t before = h.state().layout[kReverb].row_values[3];
		h.down(kReverb, 3);
		h.turn(5);
		expect(h.state().layout[kReverb].row_values[3]).to_equal(before + 5);
		expect(h.knob(gp::kReverbAmount)).to_equal(before + 5);
		h.turn(-2);
		expect(h.state().layout[kReverb].row_values[3]).to_equal(before + 3);
		h.up(kReverb, 3);
	});

	it("keeps an edited row's value from going past the top of the knob, or below the bottom", _ {
		Harness h;
		h.walk_mode();
		h.down(kBass, 7);
		h.turn(100);
		expect(h.state().layout[kBass].row_values[7]).to_equal(64);
		h.turn(-120);
		expect(h.state().layout[kBass].row_values[7]).to_be_between(-64, 64);
		h.up(kBass, 7);
	});

	it("ignores SELECT in value editing when no pad is held", _ {
		Harness h;
		h.walk_mode();
		const auto before = h.state().layout;
		h.turn(7);
		expect(h.state().layout[kReverb].row_values[3]).to_equal(before[kReverb].row_values[3]);
	});

	it("takes presses in one column only while a pad of it is held in value editing", _ {
		Harness h;
		h.walk_mode();
		h.down(kReverb, 3);
		h.params.writes.clear();
		h.down(kLpf, 3);
		expect(h.params.writes.empty()).to_be_true();
		h.up(kLpf, 3);
		h.up(kReverb, 3);
	});

	it("gives a column the param of the shortcut pad held in param editing, and keeps the other columns", _ {
		Harness h;
		h.walk_mode();
		h.walk_mode();
		for (size_t x = 0; x < perf::kColumns; ++x) {
			expect(h.state().layout[x].param.has_value()).to_be_true(); // entering value editing kept them
		}
		const perf::SongParam& lpf = perf::song_params()[0];
		h.down(static_cast<uint8_t>(lpf.x), static_cast<uint8_t>(lpf.y));
		h.down(5, 0);
		h.up(5, 0);
		h.up(static_cast<uint8_t>(lpf.x), static_cast<uint8_t>(lpf.y));
		expect(h.state().layout[5].param.value_or(ParamId{}).value).to_equal(lpf.param.value);
	});

	it("clears a column that already has the param when its shortcut and the column are pressed again", _ {
		Harness h;
		h.walk_mode();
		h.walk_mode();
		const perf::SongParam& lpf = perf::song_params()[0];
		for (int round = 0; round < 2; ++round) {
			h.down(static_cast<uint8_t>(lpf.x), static_cast<uint8_t>(lpf.y));
			h.down(5, 0);
			h.up(5, 0);
			h.up(static_cast<uint8_t>(lpf.x), static_cast<uint8_t>(lpf.y));
		}
		expect(h.state().layout[5].param.has_value()).to_be_false();
	});

	it("marks the layout changed when a row's value or a column's param is edited, and not before", _ {
		Harness h;
		expect(h.state().any_changes_to_save).to_be_false();
		h.walk_mode();
		expect(h.state().any_changes_to_save).to_be_false();
		h.down(kBass, 2);
		h.turn(1);
		h.up(kBass, 2);
		expect(h.state().any_changes_to_save).to_be_true();
	});

	it("lets every latched column go on entering value editing", _ {
		Harness h;
		h.params.knobs[gp::kReverbAmount.value] = 17;
		h.tap(kReverb, 2);
		h.walk_mode();
		expect(h.knob(gp::kReverbAmount)).to_equal(17);
		expect(h.state().press[kReverb].latched).to_be_false();
	});
});

describe performance_files("performance scene: the layout file", $ {
	it("asks for the card's layout file once, on the first visit of a boot", _ {
		Harness h;
		expect(h.layouts.reads).to_equal(1);
		h.scene().open(std::nullopt, nullptr);
		expect(h.layouts.reads).to_equal(1);
	});

	it("keeps the default layout when the card has no file or it is unreadable", _ {
		Harness h;
		expect(h.state().layout[kLpf].param.value_or(ParamId{}).value).to_equal(gp::kLpfFrequency.value);
	});

	it("takes the file's params and row values when it reads, and keeps a row the file leaves out", _ {
		Harness h;
		h.scene().reset();
		h.layouts.state = bind::LayoutRead::Ready;
		h.layouts.file.columns[0].param = gp::kTreble;
		h.layouts.file.columns[0].row_values[2] = -5;
		h.layouts.file.columns[0].rows_read[2] = true;
		const int32_t kept = h.state().layout[0].row_values[4];
		h.scene().open(std::nullopt, nullptr);
		h.poll();
		expect(h.state().layout[0].param.value_or(ParamId{}).value).to_equal(gp::kTreble.value);
		expect(h.state().layout[0].row_values[2]).to_equal(-5);
		expect(h.state().layout[0].row_values[4]).to_equal(kept);
		expect(h.state().any_changes_to_save).to_be_false();
	});

	it("puts a latched column's press back from the file, and sets its param to the row's value", _ {
		Harness h;
		h.scene().reset();
		h.layouts.state = bind::LayoutRead::Ready;
		auto& c = h.layouts.file.columns[kReverb];
		c.param = gp::kReverbAmount;
		c.row_values = {-64, -46, -27, -9, 9, 27, 46, 64};
		c.rows_read.fill(true);
		c.held = true;
		c.held_row = 6;
		c.previous_knob_pos = 3;
		h.scene().open(std::nullopt, nullptr);
		h.poll();
		expect(h.state().press[kReverb].latched).to_be_true();
		expect(h.state().press[kReverb].row.value_or(-1)).to_equal(6);
		expect(h.knob(gp::kReverbAmount)).to_equal(46);
	});

	it("folds a saved latched column's write on reading the file into the history, and wipes none", _ {
		Harness h;
		h.scene().reset();
		h.layouts.state = bind::LayoutRead::Ready;
		auto& c = h.layouts.file.columns[kReverb];
		c.param = gp::kReverbAmount;
		c.row_values = {-64, -46, -27, -9, 9, 27, 46, 64};
		c.rows_read.fill(true);
		c.held = true;
		c.held_row = 6;
		c.previous_knob_pos = 3;
		h.params.calls.clear();
		h.scene().open(std::nullopt, nullptr);
		h.poll();
		const std::vector<std::string> folded{"fold on", std::format("write {} 46", gp::kReverbAmount.value), "fold off"};
		expect(h.params.calls).to_equal(folded);
		expect(h.device.wipes).to_equal(0);
	});

	it("writes the layout on SAVE + KEYBOARD, says so, and clears the changes to save", _ {
		Harness h;
		h.walk_mode();
		h.down(kBass, 2);
		h.turn(4);
		h.up(kBass, 2);
		expect(h.state().any_changes_to_save).to_be_true();
		const int32_t edited = h.state().layout[kBass].row_values[2];
		(void)h.button(ButtonId::Save, true);
		(void)h.button(ButtonId::Keyboard, true);
		(void)h.button(ButtonId::Keyboard, false);
		(void)h.button(ButtonId::Save, false);
		expect(h.layouts.written.size()).to_equal(size_t{1});
		expect(h.layouts.written[0].columns[kBass].row_values[2]).to_equal(edited);
		expect(h.layouts.written[0].columns[kBass].param.value_or(ParamId{}).value).to_equal(gp::kBass.value);
		expect(h.state().any_changes_to_save).to_be_false();
	});

	it("shows a saved popup on SAVE + KEYBOARD", _ {
		Harness h;
		(void)h.button(ButtonId::Save, true);
		const auto r = h.button(ButtonId::Keyboard, true);
		expect(Harness::popped(r)).to_be_true();
		(void)h.button(ButtonId::Keyboard, false);
		(void)h.button(ButtonId::Save, false);
	});

	it("leaves the changes to save when the card refuses the write", _ {
		Harness h;
		h.layouts.accepts = false;
		h.walk_mode();
		h.down(kBass, 2);
		h.turn(4);
		h.up(kBass, 2);
		h.chord(ButtonId::Save);
		expect(h.layouts.written.empty()).to_be_true();
		expect(h.state().any_changes_to_save).to_be_true();
	});

	it("writes a latched column's hold, row and return value with the layout", _ {
		Harness h;
		h.params.knobs[gp::kReverbAmount.value] = 11;
		h.tap(kReverb, 3);
		h.chord(ButtonId::Save);
		expect(h.layouts.written.size()).to_equal(size_t{1});
		const auto& c = h.layouts.written[0].columns[kReverb];
		expect(c.held).to_be_true();
		expect(c.held_row.value_or(-1)).to_equal(3);
		expect(c.previous_knob_pos.value_or(-1000)).to_equal(11);
	});

	it("brings back the saved layout on LOAD + KEYBOARD, undoing edits made since", _ {
		Harness h;
		h.chord(ButtonId::Save); // the layout as it is
		h.walk_mode(); // value editing
		h.walk_mode(); // param editing
		h.down(8, 7);  // the filter's frequency shortcut
		h.down(kBass, 0);
		h.up(kBass, 0);
		h.up(8, 7);
		expect(h.state().layout[kBass].param.value_or(ParamId{}).value).to_equal(gp::kLpfFrequency.value);
		h.press(ButtonId::Back);
		(void)h.button(ButtonId::Load, true);
		(void)h.button(ButtonId::Keyboard, true);
		(void)h.button(ButtonId::Keyboard, false);
		(void)h.button(ButtonId::Load, false);
		expect(h.state().layout[kBass].param.value_or(ParamId{}).value).to_equal(gp::kBass.value);
		expect(h.state().any_changes_to_save).to_be_false();
	});

	it("brings back the saved row values on LOAD + KEYBOARD, undoing value edits made since", _ {
		// Main's load copies every row value back from the saved layout
		// (origin/main:src/deluge/gui/views/performance_view.cpp, readDefaultsFromBackedUpFile).
		Harness h;
		h.chord(ButtonId::Save);
		const int32_t saved = h.state().layout[kReverb].row_values[3];
		h.walk_mode(); // value editing
		h.down(kReverb, 3);
		h.turn(5);
		h.up(kReverb, 3);
		expect(h.state().layout[kReverb].row_values[3]).to_equal(saved + 5);
		h.press(ButtonId::Back);
		(void)h.button(ButtonId::Load, true);
		(void)h.button(ButtonId::Keyboard, true);
		(void)h.button(ButtonId::Keyboard, false);
		(void)h.button(ButtonId::Load, false);
		expect(h.state().layout[kReverb].row_values[3]).to_equal(saved);
		expect(h.state().any_changes_to_save).to_be_false();
	});

	it("loads the saved layout as one step: the step closed before and after its writes, and no history wiped", _ {
		Harness h;
		h.tap(kReverb, 6); // latched
		h.chord(ButtonId::Save);
		h.params.calls.clear();
		h.chord(ButtonId::Load);
		const std::string write = std::format("write {} {}", gp::kReverbAmount.value, h.state().layout[kReverb].row_values[6]);
		expect(h.params.calls).to_contain(write);
		expect(h.params.calls.front()).to_equal(std::string{"close"});
		expect(h.params.calls.back()).to_equal(std::string{"close"});
		expect(h.device.wipes).to_equal(0);
	});

	it("says it loaded on LOAD + KEYBOARD", _ {
		Harness h;
		(void)h.button(ButtonId::Load, true);
		const auto r = h.button(ButtonId::Keyboard, true);
		expect(Harness::popped(r)).to_be_true();
		(void)h.button(ButtonId::Keyboard, false);
		(void)h.button(ButtonId::Load, false);
	});
});

describe performance_release("performance scene: letting go and leaving", $ {
	it("lets every press go on BACK with the horizontal encoder held, restoring the params", _ {
		Harness h;
		h.params.knobs[gp::kReverbAmount.value] = 9;
		h.params.knobs[gp::kBass.value] = -3;
		h.tap(kReverb, 2);
		h.tap(kBass, 6);
		(void)h.button(ButtonId::XEnc, true);
		(void)h.button(ButtonId::Back, true);
		(void)h.button(ButtonId::Back, false);
		(void)h.button(ButtonId::XEnc, false);
		expect(h.state().press[kReverb].row.has_value()).to_be_false();
		expect(h.state().press[kBass].row.has_value()).to_be_false();
	});

	it("lets a held stutter go when PLAY is pressed", _ {
		Harness h;
		h.down(kStutter, 5);
		expect(h.params.stutter_on).to_be_true();
		(void)h.button(ButtonId::Play, true);
		expect(h.params.stutter_on).to_be_false();
		expect(h.knob(gp::kStutterRate)).to_equal(0);
		(void)h.button(ButtonId::Play, false);
	});

	it("forgets the presses on BACK, and leaves the params as they are", _ {
		Harness h;
		h.tap(kReverb, 2);
		const int32_t value = h.knob(gp::kReverbAmount);
		h.press(ButtonId::Back);
		expect(h.knob(gp::kReverbAmount)).to_equal(value);
		expect(h.state().last_press.active).to_be_false();
	});
});

describe performance_undo("performance scene: the columns after an undo", $ {
	it("lights the row whose value the param holds after an undo, latched there", _ {
		Harness h;
		h.params.knobs[gp::kReverbAmount.value] = 9;
		h.tap(kReverb, 6);
		h.params.undo_to(gp::kReverbAmount, h.state().layout[kReverb].row_values[2]);
		h.poll();
		expect(h.state().press[kReverb].row.value_or(-1)).to_equal(2);
		expect(h.state().press[kReverb].latched).to_be_true();
	});

	it("lights no row when an undo leaves the param on a value no row has", _ {
		Harness h;
		h.params.knobs[gp::kReverbAmount.value] = 9;
		h.tap(kReverb, 6);
		h.params.undo_to(gp::kReverbAmount, 10); // no row holds 10
		h.poll();
		expect(h.state().press[kReverb].row.has_value()).to_be_false();
	});

	it("brings the press back when a redo gives the param its value again", _ {
		Harness h;
		h.params.knobs[gp::kReverbAmount.value] = 9;
		h.tap(kReverb, 6);
		const int32_t value = h.knob(gp::kReverbAmount);
		h.params.undo_to(gp::kReverbAmount, 9);
		h.poll();
		h.params.undo_to(gp::kReverbAmount, value);
		h.poll();
		expect(h.state().press[kReverb].row.value_or(-1)).to_equal(6);
	});

	it("leaves a column alone when an outside write moves its param without an undo", _ {
		Harness h;
		h.tap(kReverb, 6);
		h.params.knobs[gp::kReverbAmount.value] = 5;
		h.poll();
		expect(h.state().press[kReverb].row.value_or(-1)).to_equal(6);
	});

	it("follows only the columns that were pressed", _ {
		Harness h;
		h.params.undo_to(gp::kReverbAmount, 3);
		h.poll();
		expect(h.state().press[kReverb].row.has_value()).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(performance_behaviour_spec, performance_pads, performance_modes, performance_files, performance_release,
            performance_undo)
