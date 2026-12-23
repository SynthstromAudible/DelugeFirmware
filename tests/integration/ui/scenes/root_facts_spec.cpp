/// @file
/// @brief A root view's facts (`ui/scenes/root_scene.h`): each root scene says what it is, and the services read the
///        stack's root when they act, so a fact is never older than the root's own state.

#include "support/spec_root.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/audio_clip/audio_clip_scene.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/session/session_scene.h"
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

	it("says what each root view is", _ {
		const RootFacts performance = performance::performance_scene().root_facts();
		expect(performance.performance).to_equal(true);
		expect(performance.clip_minder).to_equal(false);

		const RootFacts keyboard = keyboard::keyboard_scene().root_facts();
		expect(keyboard.clip_minder).to_equal(true);
		expect(keyboard.timeline).to_equal(false);
		expect(keyboard.greyout).to_equal(RootGreyout::Nothing);

		const RootFacts audio = audio_clip::audio_clip_scene().root_facts();
		expect(audio.clip_minder).to_equal(true);
		expect(audio.timeline).to_equal(true);
		expect(audio.greyout).to_equal(RootGreyout::Menu);

		const RootFacts clip = instrument_clip::instrument_clip_scene().root_facts();
		expect(clip.clip_minder).to_equal(true);
		expect(clip.timeline).to_equal(true);
		expect(clip.greyout).to_equal(RootGreyout::InstrumentClip);

		const RootFacts session = session::session_scene().root_facts();
		expect(session.song_or_arranger).to_equal(true);
		expect(session.song_screen).to_equal(true);
		expect(session.timeline).to_equal(false);

		const RootFacts arranger = arranger::arranger_scene().root_facts();
		expect(arranger.song_or_arranger).to_equal(true);
		expect(arranger.song_screen).to_equal(true); // holding no instance
		expect(arranger.timeline).to_equal(true);
		expect(arranger.clip_minder).to_equal(false);
	});
});
// clang-format on

DELUGE_SPEC(root_facts_spec, root_facts_spec_body)
