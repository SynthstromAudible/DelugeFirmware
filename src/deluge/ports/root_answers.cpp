/// @file
/// @brief The legacy answers a root scene's facts stand for, read from the model.

#include "ports/root_answers.h"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "ui/scenes/root_scene.h"
#include "util/menu_entry.h"
#include "util/sound_menu_open.h"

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

UIModControllableContext knobs_context(KnobsOn knobs) {
	return knobs == KnobsOn::Song ? UIModControllableContext::SONG : UIModControllableContext::CLIP;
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

} // namespace deluge::ports
