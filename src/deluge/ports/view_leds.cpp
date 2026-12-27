/// @file
/// @brief The host's ViewLeds: the root view's answers for the AFFECT ENTIRE, CLIP and SESSION LEDs, read off the
///        legacy views as main's `View::setModLedStates` (`origin/main:src/deluge/gui/views/view.cpp`) reads them.

#include "ui/scenes/bind/ports/view_leds.h"
#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_root_view.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/session_root.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "ports/view.h"
#include "ports/view_leds.h"
#include "ui/scenes/root_kinds.h"

namespace deluge::ports {
namespace {

using deluge::ui::scenes::bind::SessionLed;
using deluge::ui::scenes::bind::ViewLedFacts;

/// @brief Whether the clip the knobs are on shows automation, by the root that holds it.
bool clipShowsAutomation(UIType root) {
	switch (root) {
	case UIType::SESSION: {
		const Clip* clip = sessionClipForLayout();
		return clip != nullptr && clip->onAutomationClipView;
	}
	case UIType::ARRANGER: {
		// The held row's track may have no clip (a track made in the arranger), while the knobs are on another's.
		Output* const output = arrangerHeldRowOutput();
		const Clip* clip = output != nullptr ? currentSong->getClipWithOutput(output) : nullptr;
		return clip != nullptr && clip->onAutomationClipView;
	}
	case UIType::KEYBOARD_SCREEN: {
		const Clip* clip = getCurrentClip();
		return clip != nullptr && clip->onAutomationClipView;
	}
	case UIType::AUTOMATION:
		return true;
	default:
		return false;
	}
}

class HostViewLeds final : public deluge::ui::scenes::bind::ViewLeds {
public:
	[[nodiscard]] ViewLedFacts facts() const override {
		ViewLedFacts f;
		const std::optional<deluge::ports::view::RootKind> kind = deluge::ports::view::root_kind();
		RootUI* const root = kind ? &deluge::gui::ui::shellRootView : nullptr;
		if (root == nullptr || currentSong == nullptr) {
			return f;
		}
		const UIType type = root->getUIType();
		const UIType context = root->getUIContextType();
		f.song_affect_entire = root->getAffectEntire();

		// With the knobs on a clip: an instrument clip's own affect-entire, an audio clip's always on; the velocity
		// editor shows its fold, which only a kit's affect-entire makes.
		if (Clip* const clip = getCurrentClip(); clip != nullptr) {
			f.clip_affect_entire =
			    context == UIType::INSTRUMENT_CLIP ? static_cast<const InstrumentClip*>(clip)->affectEntire : true;
			if (deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kAutomation)
			    && automation_in_note_editor()) {
				f.clip_affect_entire =
				    clip->output->type == OutputType::KIT && static_cast<const InstrumentClip*>(clip)->affectEntire;
			}
		}

		f.clip_blinks_on_song =
		    type == UIType::AUTOMATION || (context == UIType::ARRANGER && automation_on_arranger_view());
		f.clip_shows_automation = clipShowsAutomation(type);

		if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
			f.session = SessionLed::FastBlink;
		}
		else if (context == UIType::ARRANGER) {
			f.session = SessionLed::Blink;
		}
		else if (context == UIType::SESSION) {
			f.session = SessionLed::On;
		}
		return f;
	}
};

} // namespace

deluge::ui::scenes::bind::ViewLeds& view_leds() {
	// Constant-initialised, so it links as `.data` into SDRAM with the host's other port objects (`sdram_sections.x`).
	static constinit HostViewLeds host;
	return host;
}

} // namespace deluge::ports
