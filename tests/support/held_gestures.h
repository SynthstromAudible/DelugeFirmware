#pragma once

/// @file
/// @brief Gestures a spec holds without driving their owners (`deluge::ports::view::stage`), put back however the
///        example ends. Each staging ends as a UI pass does: the engine is sent its decisions
///        (`send_engine_decisions`).

#include "base/notify/outcome.h"
#include "ports/clip_transition_running.h"
#include "ports/engine_host.h"
#include "ports/legacy_ui_modes.h"
#include "ports/view.h"

#include <cstdint>
#include <string_view>
import deluge.ui.shell.gesture;

namespace deluge::ui::scenes::spec {

/// @brief The engine host's load gate closed (@p closed) or opened, whatever load holds it.
inline void set_load_gate(bool closed) {
	namespace notify = deluge::base::notify;
	deluge::ports::handleOutcome(
	    {notify::OutcomeKind::GateChanged, notify::GateOutcome{closed, notify::GateOwner::ClearSong}});
}

/// @return What is staged, `Loading` with the load gate closed: what `stage` puts back.
[[nodiscard]] inline deluge::ui::shell::Gestures staged() {
	deluge::ui::shell::Gestures held = deluge::ports::view::staged();
	held.set(deluge::ui::shell::Gesture::Loading, deluge::ports::load_gate_closed());
	return held;
}

/// @brief @p held staged in place of what was, and the decisions sent. `Loading` is the load gate's own: staged by
///        closing the gate, and staging without it opens the gate. Staging without `ClipTransition` ends a clip
///        transition's hold, its tween dropped.
inline void stage(deluge::ui::shell::Gestures held) {
	if (!held.has(deluge::ui::shell::Gesture::ClipTransition)) {
		deluge::gui::end_clip_transition_hold();
	}
	set_load_gate(held.has(deluge::ui::shell::Gesture::Loading));
	held.set(deluge::ui::shell::Gesture::Loading, false);
	deluge::ports::view::stage(held);
	deluge::gui::ui::send_engine_decisions();
}

/// @brief @p held staged for the guard's lifetime in place of what was, then what was staged put back.
struct HeldGestures {
	deluge::ui::shell::Gestures saved = staged();
	explicit HeldGestures(deluge::ui::shell::Gestures held = {}) { stage(held); }
	~HeldGestures() { stage(saved); }
	HeldGestures(const HeldGestures&) = delete;
	HeldGestures& operator=(const HeldGestures&) = delete;
};

/// @return The clip view's transition in a digest's word, `-` for none.
[[nodiscard]] inline std::string_view transition_name(deluge::gui::ClipTransitionHold hold) {
	using enum deluge::gui::ClipTransitionHold;
	switch (hold) {
	case Explode:
		return "explode";
	case Implode:
		return "implode";
	case InstrumentClipExpanding:
		return "expand";
	case InstrumentClipCollapsing:
		return "collapse";
	case AudioClipExpanding:
		return "audio-expand";
	case AudioClipCollapsing:
		return "audio-collapse";
	case Fade:
		return "fade";
	case None:
		return "-";
	}
	return "-";
}

/// @return Whether a clip collapses or implodes away from its view: the transition owns the pads, as legacy's
///         `renderMainPads` answered by drawing nothing then.
[[nodiscard]] inline bool transition_leaving() {
	const deluge::gui::ClipTransitionHold hold = deluge::gui::clip_transition_hold();
	return hold == deluge::gui::ClipTransitionHold::InstrumentClipCollapsing
	       || hold == deluge::gui::ClipTransitionHold::Implode;
}

/// @brief @p g staged besides what is.
inline void hold(deluge::ui::shell::Gesture g) {
	stage(staged() | deluge::ui::shell::Gestures{g});
}

/// @brief @p g no longer staged.
inline void let_go(deluge::ui::shell::Gesture g) {
	deluge::ui::shell::Gestures held = staged();
	held.set(g, false);
	stage(held);
}

} // namespace deluge::ui::scenes::spec
