#include "ui/scenes/bind/ports/view_actions.h"
#include "definitions_cxx.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "ports/view.h"
#include "ports/view_actions.h"
#include "ui/scenes/bind/ports/view_actions.h"
#include "ui/scenes/root_kinds.h"
#include "ui/shell/gesture.h"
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
		// The root scene's own release, at once, under the UI that hands it here.
		if (gui::ui::shellRuntime().rootKind() == std::nullopt) {
			return;
		}
		gui::ui::padToRoot(x, y, 0);
	}
};

} // namespace

deluge::ui::scenes::bind::ViewActions& view_actions() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostViewActions host;
	return host;
}

} // namespace deluge::ports
