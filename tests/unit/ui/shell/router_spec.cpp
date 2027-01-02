#include "libdeluge/control_surface.h"
#include "support/mocks/fake_surfaces.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.frame_context;
import deluge.ui.widgets.core.input;
import deluge.ui.shell.input_lowering;
import deluge.ui.shell.profile;
import deluge.ui.shell.router;
import deluge.ui.shell.scene;
import deluge.ui.shell.scene_stack;
import deluge.ui.shell.service;
using namespace deluge::ui::shell;
using deluge::ui::widgets::core::EncoderRole;
using deluge::ui::widgets::core::InputClaims;

namespace {

/// The two application kinds the test scenes register under -- mirrors scene_stack_spec.cpp's
/// choice of `FirstApp`/`FirstApp + 1` so a stray shell kind never collides with them.
constexpr SceneKind kA = SceneKind::FirstApp;
constexpr SceneKind kB = static_cast<SceneKind>(static_cast<uint8_t>(SceneKind::FirstApp) + 1);

/// @brief A scene that records its own name into a shared call-order log, remembers the last
///        `UiContext::shift` it was handed, and returns a configurable `Result`.
class RecordingScene final : public Scene {
public:
	RecordingScene(SceneKind k, std::vector<std::string>* log, std::string name)
	    : kind_(k), log_(log), name_(std::move(name)) {}

	SceneKind kind() const override { return kind_; }
	Result handle(const UiEvent&, const UiContext& ctx) override {
		calls++;
		last_shift = ctx.shift;
		log_->push_back(name_);
		return next_result;
	}

	bool select_acts_on_release() const override { return acts_on_release; }
	bool passes_scroll_to_root() const noexcept override { return passes_scroll; }

	Result next_result = Result::unhandled();
	int calls = 0;
	bool last_shift = false;
	bool acts_on_release = false;
	bool passes_scroll = false;

private:
	SceneKind kind_;
	std::vector<std::string>* log_;
	std::string name_;
};

/// @brief A `Service` on the same terms as `RecordingScene`: records its name, returns a
///        configurable `Result`.
class RecordingService final : public Service {
public:
	RecordingService(std::vector<std::string>* log, std::string name) : log_(log), name_(std::move(name)) {}
	Result handle(const UiEvent&, const UiContext&) override {
		calls++;
		log_->push_back(name_);
		return next_result;
	}

	Result next_result = Result::unhandled();
	int calls = 0;

private:
	std::vector<std::string>* log_;
	std::string name_;
};

/// A plain `Button` event (not one of the widget-owned shapes).
UiEvent button_event(ButtonId b, bool on) {
	UiEvent e{};
	e.kind = UiEvent::Kind::Button;
	e.button = b;
	e.on = on;
	return e;
}

/// A `DELUGE_EVENT_BUTTON` at matrix (x, y), for feeding `InputLowering::on_board_event` -- the
/// same shorthand `tests/unit/ui/shell/input_lowering_spec.cpp` uses.
DelugeInputEvent board_button(uint8_t x, uint8_t y, bool on) {
	return DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(on ? 255 : 0)};
}

/// A `Result` that reports `handled` and carries no actions.
Result handled_no_actions() {
	Result r;
	r.handled = true;
	return r;
}

/// @brief A `UiContext` built from an `InputLowering`'s live state, as a shell (rather than a
///        hand-built spec context) would build one.
UiContext make_ctx(const InputLowering& lowering) {
	return UiContext{lowering.held(),    lowering.held_pads(),       lowering.shift(),
	                 lowering.sticky(),  lowering.snapshot().now_ms, lowering.profile(),
	                 lowering.presses(), lowering.hold_time_ms()};
}

/// @brief Two registered scenes (`kA` on top by default), the mod-knob and global-controls
///        services, a real `InputLowering`, and the `Router` under test wired over all of them.
struct Rig {
	std::vector<std::string> log;
	RecordingScene scene_a{kA, &log, "scene"};
	RecordingScene scene_b{kB, &log, "scene_b"};
	std::array<Scene*, 18> table{};
	SceneRegistry reg{};
	SceneStack stack{reg};
	RecordingService mod_knobs{&log, "mod"};
	RecordingService global_controls{&log, "global"};
	InputLowering lowering{uitest::test_profile_input(), {}};
	Router router{stack, Services{&mod_knobs, &global_controls}, lowering};

	Rig() {
		table[16] = &scene_a;
		table[17] = &scene_b;
		reg.by_kind = std::span<Scene* const>{table};
		stack.push({kA});
	}

	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
};

/// @brief `Rig` with the third slot filled too -- the full chain.
///
/// A separate struct rather than a field on `Rig`: every example above was written against a chain
/// whose fourth step contributes nothing, and `Services::midi_learn` defaulting to
/// `null_service()` is a real configuration (it is what an application without a MIDI-learn service
/// builds). Adding a fourth logged step to `Rig` would rewrite a dozen `log.size()` assertions that
/// are about a different question.
struct FullRig {
	std::vector<std::string> log;
	RecordingScene scene_a{kA, &log, "scene"};
	std::array<Scene*, 18> table{};
	SceneRegistry reg{};
	SceneStack stack{reg};
	RecordingService mod_knobs{&log, "mod"};
	RecordingService global_controls{&log, "global"};
	RecordingService midi_learn{&log, "learn"};
	InputLowering lowering{uitest::test_profile_input(), {}};
	Router router{stack, Services{&mod_knobs, &global_controls, &midi_learn}, lowering};

	FullRig() {
		table[16] = &scene_a;
		reg.by_kind = std::span<Scene* const>{table};
		stack.push({kA});
	}

	FullRig(const FullRig&) = delete;
	FullRig& operator=(const FullRig&) = delete;
};

} // namespace

// clang-format off
describe shell_router("shell::Router", $ {
	it("gives a scroll encoder to the root scene when the cover passes the scroll to it", _ {
		Rig r;
		r.stack.push({kB});
		r.scene_b.passes_scroll = true;
		r.scene_a.next_result = handled_no_actions();
		UiEvent turn{.kind = UiEvent::Kind::Encoder, .encoder = EncoderRole::Horizontal, .delta = 1};
		r.router.route(turn, make_ctx(r.lowering));
		turn.encoder = EncoderRole::Vertical;
		r.router.route(turn, make_ctx(r.lowering));
		expect(r.log).to_equal(std::vector<std::string>{"scene", "scene"});
		expect(r.scene_b.calls).to_equal(0);
	});

	it("keeps a scroll encoder on the cover when it does not pass it, and the select turn on the cover always", _ {
		Rig r;
		r.stack.push({kB});
		r.scene_b.next_result = handled_no_actions();
		r.router.route(UiEvent{.kind = UiEvent::Kind::Encoder, .encoder = EncoderRole::Horizontal, .delta = 1},
		               make_ctx(r.lowering));
		r.scene_b.passes_scroll = true;
		r.router.route(UiEvent{.kind = UiEvent::Kind::Encoder, .encoder = EncoderRole::Select, .delta = 1},
		               make_ctx(r.lowering));
		expect(r.log).to_equal(std::vector<std::string>{"scene_b", "scene_b"});
		expect(r.scene_a.calls).to_equal(0);
	});

	it("gives a select turn with CLIP or RECORD held to the global controls alone, ahead of the scene", _ {
		Rig r;
		r.scene_a.next_result = handled_no_actions();
		const UiEvent turn{.kind = UiEvent::Kind::Encoder, .encoder = EncoderRole::Select, .delta = 1};
		for (const ButtonId held_button : {ButtonId::Record, ButtonId::Clip}) {
			r.log.clear();
			ButtonSet held{};
			held.set(held_button, true);
			const UiContext ctx{held,
			                    r.lowering.held_pads(),
			                    r.lowering.shift(),
			                    r.lowering.sticky(),
			                    r.lowering.snapshot().now_ms,
			                    r.lowering.profile(),
			                    r.lowering.presses(), r.lowering.hold_time_ms()};
			expect(r.router.route(turn, ctx)).to_be_true();
			expect(r.log).to_equal(std::vector<std::string>{"global"});
		}
		expect(r.scene_a.calls).to_equal(0);
	});

	it("gives a vertical turn with SHIFT and LEARN held to the global controls alone, and one with SHIFT alone to the "
	   "scene", _ {
		Rig r;
		r.scene_a.next_result = handled_no_actions();
		const UiEvent turn{.kind = UiEvent::Kind::Encoder, .encoder = EncoderRole::Vertical, .delta = -1};
		ButtonSet learn{};
		learn.set(ButtonId::Learn, true);
		const ButtonSet none{};
		// `UiContext::held` is a reference: each set outlives the context made over it.
		const auto ctx_with = [&r](const ButtonSet& held) {
			return UiContext{held, r.lowering.held_pads(), true, r.lowering.sticky(), r.lowering.snapshot().now_ms,
			                 r.lowering.profile(), r.lowering.presses(), r.lowering.hold_time_ms()};
		};
		expect(r.router.route(turn, ctx_with(learn))).to_be_true();
		expect(r.log).to_equal(std::vector<std::string>{"global"});
		r.log.clear();
		expect(r.router.route(turn, ctx_with(none))).to_be_true();
		expect(r.log).to_equal(std::vector<std::string>{"scene"});
	});

	it("routes in the legacy order and stops at the first handler", _ {
		Rig r;
		r.scene_a.next_result = handled_no_actions();
		// Mod0 sits at matrix (1, 0) in test_profile_input's table, but a bare UiEvent is enough --
		// the router only inspects its kind/button/encoder fields.
		UiEvent mod_event = button_event(ButtonId::Mod0, true);

		r.router.route(mod_event, make_ctx(r.lowering));

		expect(r.log.size()).to_equal(size_t(1));
		expect(r.log[0]).to_equal("scene");
		expect(r.scene_a.calls).to_equal(1);
		expect(r.mod_knobs.calls).to_equal(0);        // never reached: the scene already handled it
		expect(r.global_controls.calls).to_equal(0);  // nor this
	});

	// The two examples below prove the chain consults the top scene BEFORE `mod_knobs`. Legacy is
	// unambiguous about the order.
	// `interpretEncoders` calls
	// `getCurrentUI()->modEncoderAction(e, offset_accelerated)` (`origin/main:src/deluge/gui/ui/ui.h`)
	// (`origin/main:src/deluge/hid/encoder_input.cpp`) and `Buttons::buttonAction`'s
	// mod-button loop calls `getCurrentUI()->modButtonAction(i, on)` (`origin/main:src/deluge/hid/buttons.cpp`);
	// `UI::modEncoderAction` and `UI::modButtonAction` (`origin/main:src/deluge/gui/ui/ui.cpp`) are the BASE-class
	// implementations, whose whole body is a forward to `view`. So the current UI gets first
	// refusal and `View` -- which is what `services.mod_knobs` ports -- is the fallback. Six UIs
	// override the first (`SoundEditor`, `origin/main:src/deluge/gui/views/arranger_view.h`,
	// `origin/main:src/deluge/gui/views/automation_view.h`, `origin/main:src/deluge/gui/views/performance_view.h`,
	// `origin/main:src/deluge/gui/views/session_view.h`, `origin/main:src/deluge/gui/views/instrument_clip_view.h`)
	// and two override the
	// second (`origin/main:src/deluge/gui/views/session_view.h`,
	// `origin/main:src/deluge/gui/views/performance_view.h`).
	//
	// It has to be proved BOTH ways round, because either half alone passes on a broken chain: a
	// service-first router still lets a declining service fall through to the scene, and a router
	// that never consults the service at all still shows the scene winning.

	it("a scene that claims a gold-knob turn gets it, and mod_knobs never sees it", _ {
		Rig r;
		r.scene_a.next_result = handled_no_actions();   // the `SoundEditor::modEncoderAction` case
		UiEvent turn{};
		turn.kind = UiEvent::Kind::Encoder;
		turn.encoder = EncoderRole::GoldLower;
		turn.delta = 1;

		r.router.route(turn, make_ctx(r.lowering));

		expect(r.log.size()).to_equal(size_t(1));
		expect(r.log[0]).to_equal("scene");
		expect(r.mod_knobs.calls).to_equal(0);
		expect(r.global_controls.calls).to_equal(0);

		// The same for a mod BUTTON, legacy's other base-class-fallback hook.
		r.log.clear();
		r.router.route(button_event(ButtonId::Mod3, true), make_ctx(r.lowering));
		expect(r.log.size()).to_equal(size_t(1));
		expect(r.log[0]).to_equal("scene");
		expect(r.mod_knobs.calls).to_equal(0);
	});

	it("a gold-knob turn the scene declines falls through to mod_knobs, before global_controls", _ {
		Rig r;
		// The scene declines, exactly as a UI that does not override `modEncoderAction` does by
		// inheriting `UI`'s forward-to-`view` body.
		r.mod_knobs.next_result = handled_no_actions();
		UiEvent turn{};
		turn.kind = UiEvent::Kind::Encoder;
		turn.encoder = EncoderRole::GoldUpper;
		turn.delta = -1;

		r.router.route(turn, make_ctx(r.lowering));

		expect(r.log.size()).to_equal(size_t(2));
		expect(r.log[0]).to_equal("scene");      // asked first
		expect(r.log[1]).to_equal("mod");        // and only then the View fallback
		expect(r.global_controls.calls).to_equal(0);   // mod_knobs claimed it

		// Mod button, same order.
		r.log.clear();
		r.router.route(button_event(ButtonId::Mod7, true), make_ctx(r.lowering));
		expect(r.log.size()).to_equal(size_t(2));
		expect(r.log[0]).to_equal("scene");
		expect(r.log[1]).to_equal("mod");

		// And when nothing claims it, the chain ends at mod_knobs and the event drops: main's dispatch reaches nothing
		// past the current UI's hook for a gold turn, a mod button or a gold push.
		r.log.clear();
		r.mod_knobs.next_result = Result::unhandled();
		r.router.route(turn, make_ctx(r.lowering));
		r.router.route(button_event(ButtonId::Mod7, true), make_ctx(r.lowering));
		expect(r.log).to_equal(std::vector<std::string>{"scene", "mod", "scene", "mod"});
		expect(r.global_controls.calls).to_equal(0);
		expect(r.router.dropped_events()).to_equal(uint32_t(2));
	});

	it("midi_learn is the LAST step, after global_controls, and only for events nothing else took", _ {
		// The routing claim, and the three legacy facts behind it are on
		// `ui/scenes/services/midi_learn.h`:
		//
		//   1. `View` is the fallback AFTER the current UI in every MIDI learn offer -- `UI`'s base
		//      answers are `View`'s learn, and `SoundEditor` answers before falling back to them.
		//   2. The four `View::buttonAction` arms `MidiLearn` owns sit in the SAME `if`/`else if`
		//      chain as the ones `GlobalControls` owns (`origin/main:src/deluge/gui/views/view.cpp`),
		//      so their relative order is unobservable given that `GlobalControls` abstains from
		//      exactly those four (`ViewArm::LearnOwns`) and suppresses its own tail for them.
		//   3. LED composition REQUIRES last: `View::midiLearnFlash` (`origin/main:src/deluge/gui/views/view.cpp`)
		//      overwrites the PLAY/RECORD/TAP_TEMPO LEDs `PlaybackHandler::setLedStates` had just
		//      set, and `LedCompose::compose` runs services in `Shell`'s own order, last writer
		//      winning.
		FullRig r;

		r.router.route(button_event(ButtonId::Play, true), make_ctx(r.lowering));
		expect(r.log.size()).to_equal(size_t(3));
		expect(r.log[0]).to_equal("scene");
		expect(r.log[1]).to_equal("global");
		expect(r.log[2]).to_equal("learn");
		expect(r.mod_knobs.calls).to_equal(0); // Play is not a mod/gold-knob event
		expect(r.router.dropped_events()).to_equal(uint32_t(1));

		// `global_controls` claiming it means `midi_learn` never sees it -- which is what makes
		// `GlobalControls`'s abstention load-bearing rather than decorative.
		r.log.clear();
		r.global_controls.next_result = handled_no_actions();
		r.router.route(button_event(ButtonId::Play, true), make_ctx(r.lowering));
		expect(r.log.size()).to_equal(size_t(2));
		expect(r.log[1]).to_equal("global");
		expect(r.midi_learn.calls).to_equal(1); // still just the first route's call
		expect(r.router.dropped_events()).to_equal(uint32_t(1));

		// And when it does reach `midi_learn` and is claimed there, nothing is dropped.
		r.log.clear();
		r.global_controls.next_result = Result::unhandled();
		r.midi_learn.next_result = handled_no_actions();
		r.router.route(button_event(ButtonId::Learn, true), make_ctx(r.lowering));
		expect(r.log.size()).to_equal(size_t(3));
		expect(r.log[2]).to_equal("learn");
		expect(r.router.dropped_events()).to_equal(uint32_t(1));
	});

	it("skips mod_knobs entirely for a plain button, and applies actions from unhandled steps too", _ {
		Rig r;
		Result scene_result;
		scene_result.handled = false;
		Action push;
		push.kind = Action::Kind::Push;
		push.id = SceneId{kB};
		scene_result.actions.try_push_back(push);
		r.scene_a.next_result = scene_result;
		r.global_controls.next_result = handled_no_actions();

		expect(r.stack.depth()).to_equal(size_t(1));
		r.router.route(button_event(ButtonId::Back, true), make_ctx(r.lowering));

		expect(r.mod_knobs.calls).to_equal(0);          // Back is not a mod/gold-knob event
		expect(r.log.size()).to_equal(size_t(2));
		expect(r.log[0]).to_equal("scene");
		expect(r.log[1]).to_equal("global");
		expect(r.stack.depth()).to_equal(size_t(2));    // Push applied even though the scene said unhandled
		expect(r.stack.top().kind()).to_equal(kB);
	});

	it("Pop, ReplaceRoot, LockInput, and Repaint actions all take effect", _ {
		Rig r;
		expect(r.stack.push({kB})).to_be_true();
		expect(r.stack.depth()).to_equal(size_t(2));

		Action pop;
		pop.kind = Action::Kind::Pop; // default pop_to (Null) means "just the top" -- a blind pop of
		// whatever is CURRENTLY topmost. Fine for a scene that really does expect to be the top; a
		// scene that wants to close ITSELF specifically (an overlay may legitimately have been
		// pushed above it since it rendered) wants `Action::Kind::Remove` instead, which excises a
		// named kind wherever it sits and leaves everything else alone -- see `Action`'s own doc
		// comment and `MenuScene::handle`'s root-`Back` case 
		Action lock;
		lock.kind = Action::Kind::LockInput;
		lock.lock = true;
		Action repaint;
		repaint.kind = Action::Kind::Repaint;
		repaint.surface = SurfaceRole::Main;
		Result res;
		res.handled = true;
		res.actions.try_push_back(pop);
		res.actions.try_push_back(lock);
		res.actions.try_push_back(repaint);
		r.scene_b.next_result = res;

		r.router.route(button_event(ButtonId::Back, true), make_ctx(r.lowering));

		expect(r.stack.depth()).to_equal(size_t(1));
		expect(r.stack.top().kind()).to_equal(kA);       // kB popped off
		expect(r.lowering.input_locked()).to_be_true();
		expect(r.router.repaint_requested(SurfaceRole::Main)).to_be_true();
		expect(r.router.repaint_requested(SurfaceRole::Aux)).to_be_false();
		r.router.clear_repaint_requests();
		expect(r.router.repaint_requested(SurfaceRole::Main)).to_be_false();

		// ReplaceRoot, exercised separately now that kA (depth 1) is back on top.
		Action replace_root;
		replace_root.kind = Action::Kind::ReplaceRoot;
		replace_root.id = SceneId{kB};
		Result res2;
		res2.handled = true;
		res2.actions.try_push_back(replace_root);
		r.scene_a.next_result = res2;

		r.router.route(button_event(ButtonId::Back, true), make_ctx(r.lowering));
		expect(r.stack.depth()).to_equal(size_t(1));
		expect(r.stack.top().kind()).to_equal(kB);
	});

	it("a scene that acts on Select's release uses the held press up the moment it takes the input", _ {
		// `SoundEditor::opened` / `focusRegained` set `selectButtonPressUsedUp` then and there
		// (`origin/main:src/deluge/gui/ui/sound_editor.cpp`), so a release later in the same tick does not act.
		Rig r;
		r.scene_a.acts_on_release = true;
		expect(r.stack.push({kB})).to_be_true();
		r.lowering.on_board_event(board_button(4, 3, true), 10); // SelectEnc
		expect(r.lowering.press_used_up(ButtonId::SelectEnc)).to_be_false();

		Action pop;
		pop.kind = Action::Kind::Pop;
		Result res;
		res.handled = true;
		res.actions.try_push_back(pop);
		r.scene_b.next_result = res;
		r.router.route(button_event(ButtonId::Back, true), make_ctx(r.lowering));
		expect(r.stack.top().kind()).to_equal(kA);
		expect(r.lowering.press_used_up(ButtonId::SelectEnc)).to_be_true();
	});

	it("a scene that acts on Select's press leaves the held press alone when it takes the input", _ {
		Rig r;
		expect(r.stack.push({kB})).to_be_true();
		r.lowering.on_board_event(board_button(4, 3, true), 10); // SelectEnc
		Action pop;
		pop.kind = Action::Kind::Pop;
		Result res;
		res.handled = true;
		res.actions.try_push_back(pop);
		r.scene_b.next_result = res;
		r.router.route(button_event(ButtonId::Back, true), make_ctx(r.lowering));
		expect(r.lowering.press_used_up(ButtonId::SelectEnc)).to_be_false();
	});

	it("a Remove action excises only the named kind, leaving an overlay above it in place", _ {
		// The reason `Remove` exists at all: unlike `Pop(kind)`, which
		// also takes everything ABOVE `kind` down with it, `Remove(kind)` must leave `kB` -- pushed
		// above `kA` here to stand in for a `Notices` overlay legitimately shown over an app scene --
		// exactly where it was.
		Rig r;
		expect(r.stack.push({kB})).to_be_true();
		expect(r.stack.depth()).to_equal(size_t(2));

		Action remove;
		remove.kind = Action::Kind::Remove;
		remove.pop_to = kA;
		Result res;
		res.handled = true;
		res.actions.try_push_back(remove);
		r.scene_b.next_result = res;

		r.router.route(button_event(ButtonId::Back, true), make_ctx(r.lowering));

		expect(r.stack.depth()).to_equal(size_t(1)); // only kA is gone
		expect(r.stack.top().kind()).to_equal(kB);
	});

	it("a RepaintAll action marks every surface", _ {
		Rig r;
		Action repaint_all;
		repaint_all.kind = Action::Kind::RepaintAll;
		Result res;
		res.handled = true;
		res.actions.try_push_back(repaint_all);
		r.scene_a.next_result = res;

		r.router.route(button_event(ButtonId::Back, true), make_ctx(r.lowering));

		expect(r.router.repaint_requested(SurfaceRole::Main)).to_be_true();
		expect(r.router.repaint_requested(SurfaceRole::Aux)).to_be_true();
		expect(r.router.repaint_requested(SurfaceRole::Param0)).to_be_true();
	});

	it("a Repaint action with surface None is a no-op, not an all-surfaces sentinel", _ {
		Rig r;
		Action repaint_none;
		repaint_none.kind = Action::Kind::Repaint;
		repaint_none.surface = SurfaceRole::None;
		Result res;
		res.handled = true;
		res.actions.try_push_back(repaint_none);
		r.scene_a.next_result = res;

		r.router.route(button_event(ButtonId::Back, true), make_ctx(r.lowering));

		expect(r.router.repaint_requested(SurfaceRole::Main)).to_be_false();
		expect(r.router.repaint_requested(SurfaceRole::Aux)).to_be_false();
		expect(r.router.repaint_requested(SurfaceRole::Param0)).to_be_false();
		expect(r.router.repaint_requested(SurfaceRole::None)).to_be_false();
	});

	it("ButtonId::ModEnc0/ModEnc1 presses reach the scene first and mod_knobs second, "
	   "like every other View fallback", _ {
		// The gold-knob PUSH is the third hook with this shape.
		// `Buttons::buttonAction` (`origin/main:src/deluge/hid/buttons.h`) handles `MOD_ENCODER_0`/`MOD_ENCODER_1` in
		// its TAIL (`origin/main:src/deluge/hid/buttons.cpp`), i.e. after `getCurrentUI()->buttonAction` -- and what it
		// runs there is `getCurrentUI()->modEncoderButtonAction(n, on)` (`origin/main:src/deluge/gui/ui/ui.h`), whose
		// base implementation (`UI::modEncoderButtonAction`, `origin/main:src/deluge/gui/ui/ui.cpp`) is another bare
		// forward to `view`, overridden by five UIs (`origin/main:src/deluge/gui/views/instrument_clip_view.h`,
		// `SoundEditor::modEncoderButtonAction` in `origin/main:src/deluge/gui/ui/sound_editor.h`,
		// `origin/main:src/deluge/gui/views/session_view.h`, `origin/main:src/deluge/gui/views/performance_view.h`,
		// `origin/main:src/deluge/gui/views/automation_view.h`).
		//
		// `mod_knobs` must not exclude these two on the observation that legacy reaches them only after the current UI:
		// with the scene first, "after the UI" and "not a `mod_knobs` event" are different statements, and excluding
		// them would leave `View::modEncoderButtonAction` (`origin/main:src/deluge/gui/views/view.cpp`) with no route
		// to it at all.
		Rig r;
		UiEvent mod_enc_event{};
		mod_enc_event.kind = UiEvent::Kind::EncoderButton;
		mod_enc_event.button = ButtonId::ModEnc0;
		mod_enc_event.on = true;

		r.router.route(mod_enc_event, make_ctx(r.lowering));

		// The scene sees it first, then View's port; unhandled by both, it goes no further: the tail's arm for it is
		// the hook itself.
		expect(r.log).to_equal(std::vector<std::string>{"scene", "mod"});

		// A scene that claims it -- one of the five overriding UIs -- ends the chain there.
		r.log.clear();
		r.scene_a.next_result = handled_no_actions();
		r.router.route(mod_enc_event, make_ctx(r.lowering));
		expect(r.log.size()).to_equal(size_t(1));
		expect(r.log[0]).to_equal("scene");
		expect(r.mod_knobs.calls).to_equal(1);          // still just the one call, from before

		// ModEnc1 (the other gold knob's push) follows the same rule.
		r.log.clear();
		r.scene_a.next_result = Result::unhandled();
		UiEvent mod_enc1_event{};
		mod_enc1_event.kind = UiEvent::Kind::EncoderButton;
		mod_enc1_event.button = ButtonId::ModEnc1;
		mod_enc1_event.on = true;
		r.router.route(mod_enc1_event, make_ctx(r.lowering));
		expect(r.log).to_equal(std::vector<std::string>{"scene", "mod"});

		// `EncoderButton{SelectEnc}` is NOT one of these: legacy's tail handles it itself, and its
		// hook has no `view` fallback at all. It must still go scene -> global_controls.
		r.log.clear();
		UiEvent select_press{};
		select_press.kind = UiEvent::Kind::EncoderButton;
		select_press.button = ButtonId::SelectEnc;
		select_press.on = true;
		r.router.route(select_press, make_ctx(r.lowering));
		expect(r.log.size()).to_equal(size_t(2));
		expect(r.log[0]).to_equal("scene");
		expect(r.log[1]).to_equal("global");
	});

	it("Popup actions store both popup_string and popup_type, cleared together", _ {
		Rig r;
		Action popup;
		popup.kind = Action::Kind::Popup;
		popup.popup_string = 42;
		popup.popup_type = 7;
		popup.popup_if_free = true;
		Result res;
		res.handled = true;
		res.actions.try_push_back(popup);
		r.scene_a.next_result = res;

		r.router.route(button_event(ButtonId::Back, true), make_ctx(r.lowering));

		expect(r.router.pending_popup_string()).to_equal(uint16_t(42));
		expect(r.router.pending_popup_type()).to_equal(uint8_t(7));
		expect(r.router.pending_popup_if_free()).to_be_true();
		r.router.clear_pending_popup();
		expect(r.router.pending_popup_string()).to_equal(uint16_t(0));
		expect(r.router.pending_popup_type()).to_equal(uint8_t(0));
		expect(r.router.pending_popup_if_free()).to_be_false();
	});

	it("Shift and mod buttons are modifiers: consumed by bookkeeping, scenes still see them", _ {
		Rig r;

		r.lowering.begin_tick(0);
		r.lowering.on_board_event(board_button(8, 0, true), 0); // Shift, test_profile_input's matrix
		r.lowering.end_tick(0);
		UiEvent shift_event;
		expect(r.lowering.next(shift_event)).to_be_true();
		expect(shift_event.kind).to_equal(UiEvent::Kind::Button);
		expect(shift_event.button).to_equal(ButtonId::Shift);

		UiContext ctx = make_ctx(r.lowering);
		expect(ctx.shift).to_be_true();  // the lowering already latched the physical hold
		r.router.route(shift_event, ctx);
		expect(r.scene_a.calls).to_equal(1);   // the scene saw the Shift button event itself
		expect(r.scene_a.last_shift).to_be_true();

		// A later, unrelated event: the lowering still reports shift held, and a ctx built from it
		// for *this* event reflects that -- bookkeeping (the latch) ran on the Shift press, but the
		// scene sees every event's own ctx.shift, this one included.
		r.lowering.begin_tick(10);
		r.lowering.on_board_event(board_button(5, 0, true), 10); // Synth, a plain button
		r.lowering.end_tick(10);
		UiEvent synth_event;
		expect(r.lowering.next(synth_event)).to_be_true();
		expect(synth_event.button).to_equal(ButtonId::Synth);

		UiContext ctx2 = make_ctx(r.lowering);
		expect(ctx2.shift).to_be_true();
		r.router.route(synth_event, ctx2);
		expect(r.scene_a.calls).to_equal(2);
		expect(r.scene_a.last_shift).to_be_true();
	});

	it("dropped_events counts an event nothing along the chain handled", _ {
		Rig r;
		expect(r.router.dropped_events()).to_equal(uint32_t(0));
		r.router.route(button_event(ButtonId::Back, true), make_ctx(r.lowering));
		expect(r.router.dropped_events()).to_equal(uint32_t(1));
		expect(r.log.size()).to_equal(size_t(2));   // scene, then global -- both default-unhandled
	});
});
// clang-format on

DELUGE_SPEC(router_spec, shell_router)
