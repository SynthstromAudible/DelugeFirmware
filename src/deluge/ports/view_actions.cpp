#include "ui/scenes/bind/ports/view_actions.h"
#include "definitions_cxx.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "ports/view.h"
#include "ports/view_actions.h"
#include "ui/scenes/bind/ports/view_actions.h"
#include "ui/scenes/root_kinds.h"
#include "ui/shell/gesture.h"
#include "ui/shell/scene.h"
import std.compat;

namespace deluge::ports {
namespace {

/// The root view's actions, each as the legacy opener it names performs it.
class HostViewActions final : public deluge::ui::scenes::bind::ViewActions {
public:
	void end_audition(deluge::ui::scenes::bind::AuditionEnd how) override {
		using deluge::ui::scenes::bind::AuditionEnd;
		switch (how) {
		// Auditioning alone: a record count-in held its own mode beside the audition in `main`.
		case AuditionEnd::ClipViewWhenAuditioning:
			if (deluge::ports::view::held_only(deluge::ui::shell::Gesture::Auditioning)
			    && !gui::ui::engine_mode_active()) {
				instrumentClipCancelAllAuditioning();
			}
			break;
		case AuditionEnd::ClipViewForInstrumentClip:
			if (::Clip* clip = getCurrentClip(); clip != nullptr && clip->type == ClipType::INSTRUMENT) {
				instrumentClipCancelAllAuditioning();
			}
			break;
		case AuditionEnd::KeyboardWhenAuditioning:
			if (deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kKeyboard)
			    && deluge::ports::view::held_only(deluge::ui::shell::Gesture::Auditioning)
			    && !gui::ui::engine_mode_active()) {
				keyboardExitAuditionMode();
			}
			break;
		}
	}

	void release_pad_beneath(uint8_t x, uint8_t y) override {
		RootUI* const root = getRootUI();
		if (root == nullptr) {
			return;
		}
		// A root scene on the shell the menu is on: its own release, at once. Through `RootUI::padAction` it would be
		// fed to the shell again, whose input top is the menu that hands it here.
		gui::ui::ShellRuntime& rt = gui::ui::shellRuntime();
		if (static_cast<const ::UI*>(root) == rt.rootHost()) {
			const uint32_t now = rt.nowMs();
			if (!rt.shell().release_live_pad(x, y, now)) {
				(void)rt.shell().route_to_root(
				    deluge::ui::shell::UiEvent{
				        .kind = deluge::ui::shell::UiEvent::Kind::Pad, .x = x, .y = y, .on = false},
				    now);
			}
			gui::ui::ShellRuntime::armTickSoon();
			return;
		}
		(void)root->padAction(x, y, 0);
	}
};

} // namespace

deluge::ui::scenes::bind::ViewActions& view_actions() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostViewActions host;
	return host;
}

} // namespace deluge::ports
