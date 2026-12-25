#include "app/app.h"

#include "board_controls.hpp" // kDelugeControls
#include "gui/ui/ui.h"        // send_engine_decisions
#include "ports/knob_focus.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/audio_clip/audio_clip_scene.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/overlay/param_popup_scene.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/shell/shell.h"

namespace deluge::app {

App::App(deluge::ui::shell::Shell& shell)
    : shell_(shell), learn_(shell.stack()),
      knobs_(deluge::ui::scenes::overlay::param_popup_scene(), shell.stack(), shell.lowering(), kDelugeControls),
      controls_(shell.stack(), shell.lowering(), learn_) {
	// The knobs' focus requests and owners resolve against the app's song, and they are the knobs that speak for the UI
	// to the model.
	deluge::ports::install_knob_resolvers(knobs_);
	knobs_.set_publishing(true);
	// Which note surface owns edits is part of what the engine's decisions are made of (a menu's note editor).
	note_edits_.set_owner_observer(&deluge::gui::ui::send_engine_decisions);
}

void App::install_services() {
	using namespace deluge::ui::scenes;
	// The clip-arm flash the audio clip view's macros column and the keyboard view's session column read and re-arm,
	// and the SAVE and LOAD holds the performance view's layout chords end.
	audio_clip::audio_clip_scene().set_global_controls(&controls_);
	performance::performance_scene().set_global_controls(&controls_);
	keyboard::keyboard_scene().set_global_controls(&controls_);
	// MIDI learn, which the root views' pads offer targets to, and the global controls, told each view's mode.
	session::session_scene().set_learn(&learn_);
	session::session_scene().set_controls(&controls_);
	arranger::arranger_scene().set_learn(&learn_);
	arranger::arranger_scene().set_controls(&controls_);
	automation::automation_scene().set_learn(&learn_);
	automation::automation_scene().set_controls(&controls_);
	instrument_clip::instrument_clip_scene().set_learn(&learn_);
	instrument_clip::instrument_clip_scene().set_controls(&controls_);

	shell_.set_services({.mod_knobs = &knobs_,
	                     .global_controls = &controls_,
	                     .midi_learn = &learn_,
	                     .load_save = &load_save_,
	                     .edits = &edits_});
}

} // namespace deluge::app
