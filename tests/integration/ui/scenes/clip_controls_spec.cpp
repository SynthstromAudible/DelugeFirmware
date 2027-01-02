/// @file
/// @brief `services::ClipControls` takes the arm legacy's `InstrumentClipMinder` takes for each press: the arms are
///        pinned here against recording ports, case by case from the minder's `buttonAction` and `selectEncoderAction`;
///        their bodies are the host's, which the legacy minder calls too.

#include "project/clip_address.h"
#include "project/drum_type.h"
#include "project/keyboard_state.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/services/clip_controls.h"
#include "ui/scenes/services/global_controls.h"

#include <array>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "support/spec_main.h"

import deluge.music.core;

#include "cppspec.hpp"
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.shell.input_lowering;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;
import deluge.ui.shell.scene_stack;

using deluge::ui::scenes::deluge_profile;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::ButtonSet;
using deluge::ui::shell::UiContext;
namespace bind = deluge::ui::scenes::bind;
using deluge::project::TrackKind;

namespace {

/// @brief Logs every arm body a press runs.
struct Log {
	std::vector<std::string> calls;
	void add(std::string s) { calls.push_back(std::move(s)); }
};

struct RecordingScreen final : bind::ClipScreen {
	Log& log;
	bool selecting = false;
	explicit RecordingScreen(Log& l) : log(l) {}
	/// The host's screen reads the hold the global controls keep; this one leaves it to them.
	[[nodiscard]] bind::SaveLoadHold hold() const override { return bind::SaveLoadHold::None; }
	bool open_preset_save() override { return log.add("preset_save"), true; }
	std::expected<bool, bind::PatternRefusal> open_pattern_save(bool /*affect_entire*/) override {
		return log.add("pattern_save"), true;
	}
	bool open_midi_device_browser(bool save) override { return log.add(save ? "device_save" : "device_load"), true; }
	std::expected<bool, bind::PatternRefusal> open_pattern_load(bind::PatternPaste p, bool /*affect_entire*/) override {
		return log.add("pattern_load:" + std::to_string(static_cast<int>(p))), true;
	}
	bool open_preset_load(TrackKind k) override {
		return log.add("preset_load:" + std::to_string(static_cast<int>(k))), true;
	}
	bool open_menu(bind::MenuOpening opening) override {
		return log.add(std::format("menu:{}{}", opening.arrangement ? 1 : 0, opening.note_editor ? 1 : 0)), true;
	}
	bind::ClearedWhat clear_clip() override { return log.add("clear"), bind::ClearedWhat::Everything; }
	void navigate_presets(int8_t offset) override { log.add("presets:" + std::to_string(offset)); }
	[[nodiscard]] bool selecting_midi_cc() const override { return selecting; }
	bind::MidiCcTurn turn_midi_cc(int8_t offset, bool select_held) override {
		log.add("cc:" + std::to_string(offset) + (select_held ? ":unused" : ""));
		return std::nullopt;
	}
	[[nodiscard]] bind::ClipScreenName name(deluge::project::ClipAddress) const override { return {}; }
	[[nodiscard]] bool wrap_editing(deluge::project::ClipAddress) const override { return true; }
	[[nodiscard]] std::string key_name() const override { return "C MAJOR"; }
	bool open_scale_list() override { return false; }
};

struct RecordingEdits final : bind::ClipEdits {
	Log& log;
	explicit RecordingEdits(Log& l) : log(l) {}
	bind::ScaleOutcome enter_scale_mode(deluge::project::ClipAddress, bind::ScaleEntry) override {
		return {.ran = true};
	}
	bool exit_scale_mode(deluge::project::ClipAddress, bind::ScalePresentation) override { return true; }
	bool hold_scale_button(deluge::project::ClipAddress) override { return true; }
	bind::ScaleOutcome root_from_row(deluge::project::ClipAddress, uint8_t) override { return {.ran = true}; }
	bind::ScaleOutcome learn_user_scale(deluge::project::ClipAddress) override { return {.ran = true}; }
	bool change_root_note(deluge::project::ClipAddress, int8_t) override { return true; }
	bool cycle_scale() override { return true; }
	bool set_scale(deluge::music::ScaleChoice) override { return true; }
	bool change_device(deluge::project::ClipAddress, TrackKind k) override {
		return log.add("device:" + std::to_string(static_cast<int>(k))), true;
	}
	std::expected<bool, deluge::ui::scenes::bind::ErrorCode> add_kit_row(deluge::project::ClipAddress) override {
		return true;
	}
	void set_affect_entire(deluge::project::ClipAddress, bool on) override {
		log.add(std::string{"affect_entire:"} + (on ? "1" : "0"));
	}
	void toggle_wrap_editing(deluge::project::ClipAddress, std::optional<deluge::project::RowAddress>) override {}
	void set_on_keyboard(deluge::project::ClipAddress, bool) override {}
	void set_on_automation(deluge::project::ClipAddress, bool) override {}
	void shift_colour(deluge::project::ClipAddress, int32_t) override {}
	void set_keyboard_state(deluge::project::ClipAddress, const deluge::project::KeyboardState&) override {}
	std::vector<deluge::project::NoteRowAddress>
	quantize(deluge::project::ClipAddress, std::optional<std::span<const deluge::project::NoteRowAddress>>, int8_t,
	         uint32_t) override {
		return {};
	}
	bool transpose_screen(deluge::project::ClipAddress, int32_t, int32_t, int8_t, bool) override { return false; }
	std::expected<bool, bind::ErrorCode> create_drum(deluge::project::NoteRowAddress,
	                                                 deluge::project::DrumType) override {
		return false;
	}
	std::expected<std::optional<deluge::project::NoteRowAddress>, bind::ErrorCode>
	create_drum_row(deluge::project::ClipAddress, bind::KitRowEnd, deluge::project::DrumType) override {
		return std::nullopt;
	}
	bool delete_kit_row(deluge::project::NoteRowAddress) override { return false; }
	bind::RowSweep delete_unused_kit_rows(deluge::project::ClipAddress) override { return bind::RowSweep::NotAKit; }
	bool move_kit_row(deluge::project::NoteRowAddress, int32_t) override { return false; }
	bool reorder_kit_row(deluge::project::NoteRowAddress, deluge::project::NoteRowAddress) override { return false; }
	std::expected<std::optional<deluge::project::KitRowId>, bind::ErrorCode> flip_drum(deluge::project::NoteRowAddress,
	                                                                                   int8_t) override {
		return std::nullopt;
	}
	void remove_drum(deluge::project::ClipAddress, deluge::project::KitRowId) override {}
};

/// @brief A root view that claims nothing, so the global controls take SAVE and LOAD as the root view's buttons.
class SpecRoot final : public deluge::ui::scenes::RootScene {
public:
	deluge::ui::shell::SceneKind kind() const override { return deluge::ui::shell::SceneKind::FirstApp; }
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent& /*event*/, const UiContext& /*ctx*/) override {
		return deluge::ui::shell::Result::unhandled();
	}
	[[nodiscard]] deluge::ui::scenes::RootFacts root_facts() const override { return {}; }
	void open(std::optional<deluge::project::ClipAddress> /*clip*/, const deluge::project::Song* /*model*/) override {}
	[[nodiscard]] std::optional<deluge::project::ClipAddress> clip() const override { return std::nullopt; }
};

/// @brief A rig: the service over the two recording ports and the global controls, which keep SAVE's and LOAD's
///        holds over a root view, and a clip of @p kind.
struct Rig {
	Log log;
	RecordingScreen screen{log};
	RecordingEdits edits{log};
	bind::Ports ports{};
	SpecRoot root;
	std::array<deluge::ui::shell::Scene*, 17> table{};
	deluge::ui::shell::SceneRegistry reg{};
	deluge::ui::shell::SceneStack stack{reg};
	deluge::ui::shell::InputLowering lowering{deluge_profile(), {}};
	deluge::ui::scenes::services::GlobalControls gc{stack, lowering};
	deluge::ui::scenes::services::ClipControls controls;
	bind::KeyboardClip clip{};
	ButtonSet held{};
	deluge::ui::widgets::core::PadMask pads{};
	explicit Rig(TrackKind kind = TrackKind::SYNTH) {
		ports.clip_screen = &screen;
		ports.clip_edits = &edits;
		controls.set_ports(&ports);
		gc.set_ports(&ports);
		controls.set_controls(&gc);
		table[std::to_underlying(deluge::ui::shell::SceneKind::FirstApp)] = &root;
		reg.by_kind = std::span<deluge::ui::shell::Scene* const>{table};
		(void)stack.push({deluge::ui::shell::SceneKind::FirstApp});
		clip.kind = kind;
		clip.clip = {.clip_id = 7};
	}
	/// @brief SAVE or LOAD (@p b) pressed and held on the global controls.
	void hold(ButtonId b) {
		const UiContext ctx{held, pads, false, false, 0, deluge_profile()};
		(void)gc.handle(
		    deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Button, .on = true, .button = b}, ctx);
		held.set(b, true);
	}
	/// @brief Whether SAVE or LOAD is still held, waiting for the press that says what it acts on.
	[[nodiscard]] bool holding() const { return gc.holding_save() || gc.holding_load(); }
	/// @brief Press @p b with what is held: returns whether an arm took it.
	bool press(ButtonId b, bool shift = false, bool idle = true) {
		held.set(b, true);
		const UiContext ctx{held, pads, shift, false, 0, deluge_profile()};
		const bool taken = controls.button(b, true, ctx, clip, idle);
		held.set(b, false);
		return taken;
	}
	std::string calls() const {
		std::string out;
		for (const std::string& c : log.calls) {
			out += c + " ";
		}
		return out;
	}
};

} // namespace

// clang-format off
describe clip_controls("services::ClipControls, the instrument clip screen's minder buttons", $ {
	it("with SAVE held, saves what the next press names and ends the hold on any press", _ {
		Rig synth;
		synth.hold(ButtonId::Save);
		expect(synth.holding()).to_be_true();
		expect(synth.press(ButtonId::Synth)).to_equal(true);
		expect(synth.calls()).to_equal(std::string{"preset_save "});
		expect(synth.holding()).to_be_false();
		Rig kit{TrackKind::KIT};
		kit.hold(ButtonId::Save);
		expect(kit.press(ButtonId::Synth)).to_equal(true);
		expect(kit.calls()).to_equal(std::string{});
		expect(kit.holding()).to_be_false();
		Rig x;
		x.hold(ButtonId::Save);
		(void)x.press(ButtonId::XEnc);
		expect(x.calls()).to_equal(std::string{"pattern_save "});
		expect(x.holding()).to_be_false();
		Rig midi{TrackKind::MIDI_OUT};
		midi.hold(ButtonId::Save);
		(void)midi.press(ButtonId::ModEnc1);
		expect(midi.calls()).to_equal(std::string{"device_save "});
		expect(midi.holding()).to_be_false();
	});

	it("with LOAD held, ends the hold only for a load's own buttons", _ {
		Rig r;
		r.hold(ButtonId::Load);
		expect(r.press(ButtonId::Play)).to_equal(true);
		expect(r.calls()).to_equal(std::string{});
		expect(r.holding()).to_be_true();
		(void)r.press(ButtonId::Kit);
		expect(r.calls()).to_equal(std::string{"preset_load:1 "});
		expect(r.holding()).to_be_false();
		Rig p;
		p.hold(ButtonId::Load);
		p.held.set(ButtonId::Scale, true);
		(void)p.press(ButtonId::XEnc);
		expect(p.calls()).to_equal(std::string{"pattern_load:2 "});
		expect(p.holding()).to_be_false();
	});

	it("opens the menu on SELECT without SHIFT, and leaves SHIFT + SELECT to others", _ {
		Rig r;
		expect(r.press(ButtonId::SelectEnc)).to_equal(true);
		expect(r.calls()).to_equal(std::string{"menu:00 "});
		Rig s;
		expect(s.press(ButtonId::SelectEnc, true)).to_equal(false);
		Rig busy;
		expect(busy.press(ButtonId::SelectEnc, false, false)).to_equal(true);
		expect(busy.calls()).to_equal(std::string{});
	});

	it("toggles AFFECT ENTIRE on a kit only", _ {
		Rig kit{TrackKind::KIT};
		(void)kit.press(ButtonId::AffectEntire);
		expect(kit.calls()).to_equal(std::string{"affect_entire:1 "});
		Rig synth;
		expect(synth.press(ButtonId::AffectEntire)).to_equal(true);
		expect(synth.calls()).to_equal(std::string{});
	});

	it("clears the clip on BACK with the horizontal encoder held, and leaves a plain BACK to undo", _ {
		Rig r;
		r.held.set(ButtonId::XEnc, true);
		expect(r.press(ButtonId::Back)).to_equal(true);
		expect(r.calls()).to_equal(std::string{"clear "});
		Rig plain;
		expect(plain.press(ButtonId::Back)).to_equal(false);
	});

	it("changes the instrument from its buttons when idle", _ {
		Rig r;
		(void)r.press(ButtonId::Midi);
		(void)r.press(ButtonId::Cv);
		expect(r.calls()).to_equal(std::string{"device:2 device:3 "});
	});

	it("turns the select encoder through presets, or a MIDI CC while one is chosen", _ {
		Rig r;
		ButtonSet none{};
		deluge::ui::widgets::core::PadMask pads{};
		r.controls.select_turn(1, UiContext{none, pads, false, false, 0, deluge_profile()});
		r.screen.selecting = true;
		ButtonSet select{};
		select.set(ButtonId::SelectEnc, true);
		r.controls.select_turn(-1, UiContext{select, pads, false, false, 0, deluge_profile()});
		expect(r.calls()).to_equal(std::string{"presets:1 cc:-1:unused "});
	});

	it("lights the clip's kind, CROSS SCREEN for wrapping edits and SCALE for a scale-mode clip", _ {
		Rig r;
		r.clip.in_scale_mode = true;
		deluge::ui::widgets::core::LedFrame frame;
		r.controls.leds(frame, r.clip);
		const auto lit = [&](ButtonId b) {
			for (const auto& [id, state] : frame.entries()) {
				if (id == static_cast<deluge::ui::widgets::core::LedId>(b)) {
					return state.kind == deluge::ui::widgets::core::LedState::Kind::On;
				}
			}
			return false;
		};
		expect(lit(ButtonId::Synth)).to_equal(true);
		expect(lit(ButtonId::Kit)).to_equal(false);
		expect(lit(ButtonId::Scale)).to_equal(true);
		expect(lit(ButtonId::CrossScreen)).to_equal(true);
	});
});
// clang-format on

DELUGE_SPEC(clip_controls_spec, clip_controls)
