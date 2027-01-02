/// @file
/// @brief The legacy answers a root scene's facts stand for, read from the model.

#include "ports/root_answers.h"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "ports/view.h"
#include "project/topology/ids.h"
#include "ui/scenes/root_kinds.h"
#include "ui/scenes/root_scene.h"
#include "util/menu_entry.h"
#include "util/sound_menu_open.h"
import deluge.ui.shell.scene;
import deluge.ui.shell.scene_stack;

namespace deluge::ports {

using deluge::ui::scenes::AffectEntireFrom;
using deluge::ui::scenes::KnobsOn;
using deluge::ui::scenes::RootContext;

UIType ui_context_type(RootContext context) {
	switch (context) {
	case RootContext::Session:
		return UIType::SESSION;
	case RootContext::Arranger:
		return UIType::ARRANGER;
	case RootContext::InstrumentClip:
		return UIType::INSTRUMENT_CLIP;
	case RootContext::AudioClip:
		return UIType::AUDIO_CLIP;
	case RootContext::Keyboard:
		return UIType::KEYBOARD_SCREEN;
	case RootContext::Automation:
		return UIType::AUTOMATION;
	case RootContext::Performance:
		return UIType::PERFORMANCE;
	}
	return UIType::NONE;
}

namespace {

bool clip_affect_entire() {
	const InstrumentClip* const clip = getCurrentInstrumentClip();
	return clip != nullptr && clip->affectEntire;
}

} // namespace

bool affect_entire(AffectEntireFrom from) {
	switch (from) {
	case AffectEntireFrom::Song:
		return currentSong->persistentView.affectEntire;
	case AffectEntireFrom::Clip:
		return clip_affect_entire();
	case AffectEntireFrom::KitMenuOrClip:
		if (getCurrentOutputType() == OutputType::KIT && gui::ui::soundMenuOpen()) {
			return gui::ui::menuKitGlobalFx();
		}
		return clip_affect_entire();
	case AffectEntireFrom::Always:
		return true;
	}
	return false;
}

UIType root_ui_type() {
	namespace kinds = deluge::ui::scenes::root_kind;
	const std::optional<deluge::ui::shell::SceneKind> kind = view::root_kind();
	if (!kind) {
		return UIType::NONE;
	}
	if (*kind == kinds::kSession) {
		return UIType::SESSION;
	}
	if (*kind == kinds::kArranger) {
		return UIType::ARRANGER;
	}
	if (*kind == kinds::kKeyboard) {
		return UIType::KEYBOARD_SCREEN;
	}
	if (*kind == kinds::kPerformance) {
		return UIType::PERFORMANCE;
	}
	if (*kind == kinds::kAudioClip) {
		return UIType::AUDIO_CLIP;
	}
	if (*kind == kinds::kInstrumentClip) {
		return UIType::INSTRUMENT_CLIP;
	}
	if (*kind == kinds::kAutomation) {
		return UIType::AUTOMATION;
	}
	return UIType::NONE;
}

UIType root_ui_context_type() {
	return view::root_kind() ? ui_context_type(view::root().view) : UIType::NONE;
}

bool root_affect_entire() {
	return view::root_kind() && affect_entire(view::root().affect_entire);
}

uint32_t root_rows_not_showing(const Output* output) {
	deluge::ui::shell::SceneStack* const stack = view::stack();
	deluge::ui::shell::Scene* const root = stack != nullptr ? stack->root() : nullptr;
	if (root == nullptr || !root->is_root()) {
		return 0;
	}
	return static_cast<deluge::ui::scenes::RootScene*>(root)->rows_not_showing(
	    output != nullptr && output->id() ? std::optional{deluge::project::TrackId{*output->id()}} : std::nullopt);
}

} // namespace deluge::ports
