#pragma once

/// @file
/// @brief A root scene, the view at the bottom of the scene stack, and what it tells the services over it about
///        itself.
///
/// The root views are the session, the arranger, the performance view, the keyboard, the instrument and audio clip
/// views and the automation view. The gold knobs, the global controls and the settings menu act differently over each,
/// and they ask the root its facts at the moment they act, so a fact is never older than the root's own state.

#include "ui/scenes/menu/context.h"
#include "ui/shell/scene.h"
#include "ui/shell/scene_stack.h"

import std.compat;

namespace deluge::ui::scenes {

/// @brief The hold a root scene has under way, as the global controls' gates read it.
enum class RootMode : uint8_t {
	None,        ///< no pad, audition or hold of the view's own is under way
	Auditioning, ///< an audition pad is held, and nothing else of the view's
	Other,       ///< some other hold of the view's own: a note pad, a row drag, a transition
};

/// @brief What a root scene says of itself. The defaults are a plain view's, with no hold under way.
struct RootFacts {
	RootMode mode{RootMode::None};
	/// The performance view: KEYBOARD held refuses SAVE and LOAD, and a mod button is taken whatever the mode.
	bool performance{false};
	/// A clip screen (the clip views, the keyboard, the automation view on a clip): the VU meter is not offered, and
	/// the SYNC_SCALING LED and arm follow the clip on screen.
	bool clip_minder{false};
	/// A timeline (the clip views, the automation view and the arranger): a knob turn that changes a sound's note
	/// tails repaints the view's pads.
	bool timeline{false};
	/// The session or the arranger: a TEMPO press shows no tempo popup.
	bool song_or_arranger{false};
	/// The song's own screen (the session, or the arranger not holding an instance alone): a tempo turn edits the
	/// tempo at once, with no popup first.
	bool song_screen{false};
	/// The automation view's param editor is up: the mod buttons are ignored, the knob indicators left as they are and
	/// every mod LED is off.
	bool automation_editor{false};
	/// The automation view is on the arrangement: mod button 0 still toggles the VU meter in its editor.
	bool automation_on_arranger{false};
	/// How the settings menu SHIFT + SELECT opens greys the view.
	menu::MenuContext::RootGreyout greyout{menu::MenuContext::RootGreyout::Menu};

	bool operator==(const RootFacts&) const = default;
};

/// @brief A scene that is a root view. Every scene that answers `is_root()` derives from this: the services read a
///        root's facts through it.
class RootScene : public shell::Scene {
public:
	[[nodiscard]] bool is_root() const final { return true; }
	/// @brief The view's facts now.
	[[nodiscard]] virtual RootFacts root_facts() const = 0;
};

/// @brief The facts of @p stack's root view; a plain view's with no root scene at the bottom.
[[nodiscard]] inline RootFacts root_facts_of(shell::SceneStack& stack) {
	const shell::Scene* const root = stack.root();
	if (root == nullptr || !root->is_root()) {
		return {};
	}
	return static_cast<const RootScene*>(root)->root_facts();
}

/// @brief Whether @p stack's root view is the scene that takes input: nothing that takes input is open over it.
[[nodiscard]] inline bool root_takes_input(const shell::SceneStack& stack) {
	return stack.depth() > 0 && stack.scenes()[0]->is_root() && !stack.has_input_scene_above_root();
}

} // namespace deluge::ui::scenes
