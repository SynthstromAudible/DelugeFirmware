/// @file
/// @brief A root view's facts (`ui/scenes/root_scene.h`): each root scene says what it is, and the services read the
///        stack's root when they act, so a fact is never older than the root's own state.

#include "support/spec_root.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/audio_clip/audio_clip_scene.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/automation_root.h"
#include "ui/scenes/bind/ports/instrument_clip_root.h"
#include "ui/scenes/bind/ports/performance_root.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_steps.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/shell/scene_stack.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::ui::shell::Result;
using deluge::ui::shell::Scene;
using deluge::ui::shell::SceneKind;
using deluge::ui::shell::SceneRegistry;
using deluge::ui::shell::SceneStack;
using deluge::ui::shell::UiContext;
using deluge::ui::shell::UiEvent;
using RootGreyout = menu::MenuContext::RootGreyout;

namespace {

/// @brief A scene over the root that takes input: a menu or a browser, as the services see one.
class Cover final : public Scene {
public:
	SceneKind kind() const override { return static_cast<SceneKind>(std::to_underlying(SceneKind::FirstApp) + 1); }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }
};

/// @brief A passive layer over the root: a popup, which takes no input.
class Passive final : public Scene {
public:
	SceneKind kind() const override { return static_cast<SceneKind>(std::to_underlying(SceneKind::FirstApp) + 2); }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }
	bool input_transparent() const override { return true; }
};

/// @brief A scene at the bottom that is no root view.
class Bottom final : public Scene {
public:
	SceneKind kind() const override { return static_cast<SceneKind>(std::to_underlying(SceneKind::FirstApp) + 3); }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }
};

/// @brief A stack over a spec root, a cover, a passive layer and a non-root bottom scene.
struct Stack {
	spec::SpecRoot root;
	Cover cover;
	Passive passive;
	Bottom bottom;
	std::array<Scene*, deluge::ui::shell::kMaxSceneKinds> table{};
	SceneRegistry reg{};
	SceneStack stack{reg};

	Stack() {
		table[static_cast<size_t>(spec::SpecRoot::kKind)] = &root;
		table[static_cast<size_t>(cover.kind())] = &cover;
		table[static_cast<size_t>(passive.kind())] = &passive;
		table[static_cast<size_t>(bottom.kind())] = &bottom;
		reg.by_kind = std::span<Scene* const>{table};
	}
	Stack(const Stack&) = delete;
	Stack& operator=(const Stack&) = delete;
	~Stack() {
		while (stack.depth() > 0) {
			stack.pop(SceneKind::Null);
		}
	}
};

/// @brief The performance view's port, recording the steps the scene asks of it.
class RecordingPerformanceRoot final : public bind::PerformanceRoot {
public:
	bool arranger = false;
	int focus = 0;
	int frames = 0;
	uint8_t stutter_which = 0xFF;

	[[nodiscard]] bool over_arranger() const override { return arranger; }
	[[nodiscard]] bool sidebar_taken() const override { return false; }
	[[nodiscard]] std::optional<bind::VuLevels> arranger_vu_meter() const override { return std::nullopt; }
	[[nodiscard]] bool sidebar_pad_leaves(uint8_t, uint8_t) const override { return false; }
	void to_session_with_pad(uint8_t, uint8_t, bool) override {}
	void session_button(bool, bool, bool) override {}
	void show_root_note_and_scale() override {}
	[[nodiscard]] bool clip_may_leave() const override { return false; }
	void to_view_for_clip() override {}
	void leave() override {}
	void end_save_load_hold() override {}
	[[nodiscard]] bool holding_save() const override { return false; }
	[[nodiscard]] bool holding_load() const override { return false; }
	void open_menu() override {}
	void focus_regained() override { ++focus; }
	void frame() override { ++frames; }
	[[nodiscard]] bool stutter_knob(uint8_t which) const override { return which == stutter_which; }
};

/// @brief The performance scene over a recording port, for one example; its own ports put back after.
struct PerformanceOverPort {
	RecordingPerformanceRoot port;
	bind::Ports ports{};
	const bind::Ports* kept = performance::performance_scene().ports();

	PerformanceOverPort() {
		ports.performance_root = &port;
		performance::performance_scene().set_ports(&ports);
	}
	PerformanceOverPort(const PerformanceOverPort&) = delete;
	PerformanceOverPort& operator=(const PerformanceOverPort&) = delete;
	~PerformanceOverPort() { performance::performance_scene().set_ports(kept); }
};

/// @brief The host's half of the root views' steps, recording which ran.
class RecordingRootSteps final : public bind::RootSteps {
public:
	std::vector<std::string> ran;

	void session_focus(bool clip_held) override {
		ran.emplace_back(clip_held ? "session focus, held" : "session focus");
	}
	void session_frame() override { ran.emplace_back("session frame"); }
	void arranger_focus(bool instance_held) override {
		ran.emplace_back(instance_held ? "arranger focus, held" : "arranger focus");
	}
	void arranger_frame_begin(bool rendered) override {
		ran.emplace_back(rendered ? "arranger frame, rendered" : "arranger frame");
	}
	void arranger_tempo_readout(bool alone) override {
		ran.emplace_back(alone ? "arranger tempo, alone" : "arranger tempo");
	}
	void keyboard_focus() override { ran.emplace_back("keyboard focus"); }
	void audio_clip_focus() override { ran.emplace_back("audio clip focus"); }
};

/// @brief The session, keyboard and audio clip scenes over a recording port, their own ports put back after.
struct ClipViewsOverSteps {
	RecordingRootSteps steps;
	bind::Ports ports{};
	const bind::Ports* session_kept = session::session_scene().ports();
	const bind::Ports* keyboard_kept = keyboard::keyboard_scene().ports();
	const bind::Ports* audio_kept = audio_clip::audio_clip_scene().ports();
	const bind::Ports* arranger_kept = arranger::arranger_scene().ports();

	ClipViewsOverSteps() {
		ports.root_steps = &steps;
		session::session_scene().set_ports(&ports);
		keyboard::keyboard_scene().set_ports(&ports);
		audio_clip::audio_clip_scene().set_ports(&ports);
		arranger::arranger_scene().set_ports(&ports);
	}
	ClipViewsOverSteps(const ClipViewsOverSteps&) = delete;
	ClipViewsOverSteps& operator=(const ClipViewsOverSteps&) = delete;
	~ClipViewsOverSteps() {
		session::session_scene().set_ports(session_kept);
		keyboard::keyboard_scene().set_ports(keyboard_kept);
		audio_clip::audio_clip_scene().set_ports(audio_kept);
		arranger::arranger_scene().set_ports(arranger_kept);
	}
};

/// @brief The host's half of the automation view's steps, recording which ran and answering as it is told.
class RecordingAutomationRoot final : public bind::AutomationRoot {
public:
	std::vector<std::string> ran;
	bool learn_takes = false;

	void opening(bool from_arrangement) override {
		ran.emplace_back(from_arrangement ? "opening, arrangement" : "opening, clip");
	}
	void focus() override { ran.emplace_back("focus"); }
	bool frame() override {
		ran.emplace_back("frame");
		return true;
	}
	bool param_knob_turned(int32_t which, int32_t offset) override {
		ran.push_back("knob " + std::to_string(which) + " turned " + std::to_string(offset));
		return true;
	}
	bool knob_pushed(uint8_t which, bool on) override {
		ran.push_back("knob " + std::to_string(which) + (on ? " pushed" : " let go"));
		return learn_takes;
	}
	bool audition_pad(int32_t y, int32_t velocity, bool overview_idle) override {
		ran.push_back("audition row " + std::to_string(y) + " at " + std::to_string(velocity)
		              + (overview_idle ? ", idle" : ""));
		return true;
	}
};

/// @brief The automation scene over a recording host half, its own ports back after.
struct AutomationOverHost {
	RecordingAutomationRoot host;
	bind::Ports ports{};
	const bind::Ports* kept = automation::automation_scene().ports();

	AutomationOverHost() {
		ports.automation_root = &host;
		automation::automation_scene().reset();
		automation::automation_scene().set_ports(&ports);
	}
	AutomationOverHost(const AutomationOverHost&) = delete;
	AutomationOverHost& operator=(const AutomationOverHost&) = delete;
	~AutomationOverHost() { automation::automation_scene().set_ports(kept); }
};

/// @brief The host's half of the instrument clip view's steps, recording which ran and answering as it is told.
class RecordingInstrumentClipRoot final : public bind::InstrumentClipRoot {
public:
	mutable std::vector<std::string> ran;
	bool refusing = false;
	bool recorder = false;
	bool learn_takes = false;

	void opening() override { ran.emplace_back("opening"); }
	void focus() override { ran.emplace_back("focus"); }
	void frame() override { ran.emplace_back("frame"); }
	[[nodiscard]] bool pads_refused() const override {
		ran.emplace_back("pads refused?");
		return refusing;
	}
	void playback_changed() override { ran.emplace_back("playback changed"); }
	[[nodiscard]] bool record_opens_drum_recorder() const override {
		ran.emplace_back("drum recorder?");
		return recorder;
	}
	void drum_knob_turned(int32_t which, int32_t offset) override {
		ran.push_back("drum knob " + std::to_string(which) + " turned " + std::to_string(offset));
	}
	bool learn_knob_pushed(uint8_t which, bool on) override {
		ran.push_back("knob " + std::to_string(which) + (on ? " pushed" : " let go"));
		return learn_takes;
	}
};

/// @brief The instrument clip scene over a recording host half, its own ports back after.
struct InstrumentClipOverHost {
	RecordingInstrumentClipRoot host;
	bind::Ports ports{};
	const bind::Ports* kept = instrument_clip::instrument_clip_scene().ports();

	InstrumentClipOverHost() {
		ports.instrument_clip_root = &host;
		instrument_clip::instrument_clip_scene().set_ports(&ports);
	}
	InstrumentClipOverHost(const InstrumentClipOverHost&) = delete;
	InstrumentClipOverHost& operator=(const InstrumentClipOverHost&) = delete;
	~InstrumentClipOverHost() { instrument_clip::instrument_clip_scene().set_ports(kept); }
};

} // namespace

// clang-format off
describe root_facts_spec_body("scenes::RootFacts", $ {

	it("answers a plain view's facts with no root view at the bottom", _ {
		Stack s;
		const RootFacts empty = root_facts_of(s.stack);
		expect(empty.performance).to_equal(false);
		expect(empty.clip_minder).to_equal(false);
		expect(empty.greyout).to_equal(RootGreyout::Menu);
		expect(root_takes_input(s.stack)).to_equal(false);

		expect(s.stack.push({s.bottom.kind()})).to_equal(true);
		expect(root_facts_of(s.stack).timeline).to_equal(false);
		expect(root_takes_input(s.stack)).to_equal(false);
	});

	it("reads the root's facts when asked, never a copy an event left behind", _ {
		Stack s;
		s.root.facts.performance = true;
		expect(s.stack.push({spec::SpecRoot::kKind})).to_equal(true);
		expect(root_facts_of(s.stack).performance).to_equal(true);

		s.root.facts = {.mode = RootMode::Auditioning, .clip_minder = true, .greyout = RootGreyout::InstrumentClip};
		const RootFacts now = root_facts_of(s.stack);
		expect(now.performance).to_equal(false);
		expect(now.mode).to_equal(RootMode::Auditioning);
		expect(now.clip_minder).to_equal(true);
		expect(now.greyout).to_equal(RootGreyout::InstrumentClip);
	});

	it("lets the root take input until a scene that takes input opens over it", _ {
		Stack s;
		expect(s.stack.push({spec::SpecRoot::kKind})).to_equal(true);
		expect(root_takes_input(s.stack)).to_equal(true);

		expect(s.stack.push({s.passive.kind()})).to_equal(true);
		expect(root_takes_input(s.stack)).to_equal(true);

		expect(s.stack.push({s.cover.kind()})).to_equal(true);
		expect(root_takes_input(s.stack)).to_equal(false);
		s.stack.pop(s.cover.kind());
		expect(root_takes_input(s.stack)).to_equal(true);
	});

	it("is answered by every root view the app registers", _ {
		const SceneRegistry app = scene_registry();
		int32_t roots = 0;
		for (Scene* const scene : app.by_kind) {
			if (scene != nullptr && scene->is_root()) {
				expect(dynamic_cast<const RootScene*>(scene)).not_().to_be_null();
				roots++;
			}
		}
		expect(roots).to_equal(7);
	});

	it("takes the performance view's steps to its port, and answers for the arranger it was entered from", _ {
		PerformanceOverPort p;
		auto& scene = performance::performance_scene();
		scene.root_focus_regained();
		scene.root_frame();
		scene.root_frame();
		expect(p.port.focus).to_equal(1);
		expect(p.port.frames).to_equal(2);
		expect(scene.root_facts().view).to_equal(RootContext::Session);
		p.port.arranger = true;
		expect(scene.root_facts().view).to_equal(RootContext::Arranger);
		expect(scene.root_facts().knobs).to_equal(KnobsOn::Song);
	});

	it("takes the session's, the keyboard's and the audio clip view's steps to the host's half", _ {
		ClipViewsOverSteps v;
		session::session_scene().root_focus_regained();
		session::session_scene().root_frame();
		keyboard::keyboard_scene().root_focus_regained();
		audio_clip::audio_clip_scene().root_focus_regained();
		expect(v.steps.ran).to_equal(std::vector<std::string>{"session focus", "session frame", "keyboard focus",
		                                                       "audio clip focus"});
	});

	it("takes the instrument clip view's steps to the host's half, its knob turns always the knobs' too", _ {
		InstrumentClipOverHost v;
		auto& scene = instrument_clip::instrument_clip_scene();
		scene.root_opening();
		scene.root_focus_regained();
		scene.root_frame();
		scene.root_playback_changed();
		expect(scene.root_knob_turn_claimed(2, -1)).to_equal(false);
		expect(scene.root_pad_claimed(0, 0, 64)).to_equal(false);
		v.host.refusing = true;
		expect(scene.root_pad_claimed(0, 0, 64)).to_equal(true);
		// RECORD's press is the drum recorder's only when it opens; its release and other buttons are never asked.
		expect(scene.root_button_claimed(deluge::ui::shell::ButtonId::Record, true)).to_equal(false);
		v.host.recorder = true;
		expect(scene.root_button_claimed(deluge::ui::shell::ButtonId::Record, true)).to_equal(true);
		expect(scene.root_button_claimed(deluge::ui::shell::ButtonId::Record, false)).to_equal(false);
		v.host.learn_takes = true;
		expect(scene.root_knob_push_claimed(0, true)).to_equal(true);
		expect(v.host.ran).to_equal(std::vector<std::string>{
		    "opening", "focus", "frame", "playback changed", "drum knob 2 turned -1", "pads refused?", "pads refused?",
		    "drum recorder?", "drum recorder?", "knob 0 pushed"});
	});

	it("takes the automation view's steps to the host's half, the knobs and pads only where the view takes them", _ {
		AutomationOverHost v;
		auto& scene = automation::automation_scene();
		scene.root_focus_regained();
		scene.root_frame();
		// Off the param editor the turn is the knobs', and the push too unless LEARN takes it.
		expect(scene.root_knob_turn_claimed(0, 1)).to_equal(false);
		expect(scene.root_knob_push_claimed(1, true)).to_equal(false);
		v.host.learn_takes = true;
		expect(scene.root_knob_push_claimed(1, true)).to_equal(true);
		// Only the audition column's pads are the arranger's to take.
		expect(scene.root_pad_claimed(3, 2, 64)).to_equal(false);
		expect(scene.root_pad_claimed(17, 2, 64)).to_equal(true);
		expect(v.host.ran).to_equal(std::vector<std::string>{
		    "focus", "frame", "knob 1 pushed", "knob 1 pushed", "audition row 2 at 64, idle"});
	});

	it("takes the arranger's focus and frame to the host's half, the frame's ends around the scene's own", _ {
		ClipViewsOverSteps v;
		arranger::arranger_scene().root_focus_regained();
		arranger::arranger_scene().root_frame();
		expect(v.steps.ran).to_equal(
		    std::vector<std::string>{"arranger focus", "arranger frame", "arranger tempo"});
	});

	it("says what each root view is", _ {
		const RootFacts performance = performance::performance_scene().root_facts();
		expect(performance.performance).to_equal(true);
		expect(performance.clip_minder).to_equal(false);
		expect(performance.view).to_equal(RootContext::Session); // entered from no arranger
		expect(performance.knobs).to_equal(KnobsOn::Song);
		expect(performance.affect_entire).to_equal(AffectEntireFrom::Song);

		const RootFacts keyboard = keyboard::keyboard_scene().root_facts();
		expect(keyboard.clip_minder).to_equal(true);
		expect(keyboard.timeline).to_equal(false);
		expect(keyboard.greyout).to_equal(RootGreyout::Nothing);
		expect(keyboard.view).to_equal(RootContext::InstrumentClip);
		expect(keyboard.knobs).to_equal(KnobsOn::Clip);
		expect(keyboard.affect_entire).to_equal(AffectEntireFrom::Song);

		const RootFacts audio = audio_clip::audio_clip_scene().root_facts();
		expect(audio.clip_minder).to_equal(true);
		expect(audio.timeline).to_equal(true);
		expect(audio.greyout).to_equal(RootGreyout::Menu);
		expect(audio.view).to_equal(RootContext::AudioClip);
		expect(audio.knobs).to_equal(KnobsOn::Clip);
		expect(audio.affect_entire).to_equal(AffectEntireFrom::Song);

		const RootFacts clip = instrument_clip::instrument_clip_scene().root_facts();
		expect(clip.clip_minder).to_equal(true);
		expect(clip.timeline).to_equal(true);
		expect(clip.greyout).to_equal(RootGreyout::InstrumentClip);
		expect(clip.view).to_equal(RootContext::InstrumentClip);
		expect(clip.knobs).to_equal(KnobsOn::Clip);
		expect(clip.affect_entire).to_equal(AffectEntireFrom::Clip);

		const RootFacts session = session::session_scene().root_facts();
		expect(session.song_or_arranger).to_equal(true);
		expect(session.song_screen).to_equal(true);
		expect(session.timeline).to_equal(false);
		expect(session.view).to_equal(RootContext::Session);
		expect(session.knobs).to_equal(KnobsOn::Song);

		const RootFacts arranger = arranger::arranger_scene().root_facts();
		expect(arranger.song_or_arranger).to_equal(true);
		expect(arranger.song_screen).to_equal(true); // holding no instance
		expect(arranger.timeline).to_equal(true);
		expect(arranger.clip_minder).to_equal(false);
		expect(arranger.view).to_equal(RootContext::Arranger);
		expect(arranger.knobs).to_equal(KnobsOn::Song);
	});
});
// clang-format on

DELUGE_SPEC(root_facts_spec, root_facts_spec_body)
