#include "app/app.h"

#include "board_controls.hpp"  // kDelugeControls
#include "definitions_cxx.hpp" // kSampleRate
#include "gui/ui/ui.h"         // send_engine_decisions
#include "libdeluge/control_surface.h"
#include "libdeluge/encoder_io.h"
#include "model/edits/clip_address_for.h"
#include "model/song/song.h"
#include "ports/board.h"
#include "ports/knob_focus.h"
#include "ports/view.h"
#include "project/clip_address.h"
#include "storage/flash_storage.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/audio_clip/audio_clip_scene.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/overlay/param_popup_scene.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/input.h"

namespace deluge::app {

App::App(deluge::ui::shell::Shell& shell)
    : shell_(shell), learn_(shell.stack()),
      knobs_(deluge::ui::scenes::overlay::param_popup_scene(), shell.stack(), shell.lowering(), kDelugeControls),
      controls_(shell.stack(), shell.lowering(), learn_) {
	// The knobs' focus requests and owners resolve against the app's song, and they are the knobs that speak for the UI
	// to the model.
	deluge::ports::install_knob_resolvers(knobs_);
	// What the ports read of the board is what the shell holds.
	deluge::ports::board::install(&shell.lowering());
	deluge::ports::view::install(&shell);
	knobs_.set_publishing(true);
	// Which note surface owns edits is part of what the engine's decisions are made of (a menu's note editor).
	note_edits_.set_owner_observer(&deluge::gui::ui::send_engine_decisions);
}

App::~App() {
	deluge::ports::board::install(nullptr);
	deluge::ports::view::install(nullptr);
}

std::optional<uint32_t> App::ui_pass(uint32_t now_ms) {
	// The device's hold time, which the settings menu may have moved since the last pass.
	shell_.lowering().set_hold_time_ms(
	    static_cast<uint16_t>(static_cast<uint32_t>(FlashStorage::holdTime) * 1000u / kSampleRate));
	if (board_host_ != nullptr && board_host_(shell_, now_ms)) {
		deluge::gui::ui::send_engine_decisions();
		return std::nullopt;
	}
	shell_.lowering().set_exporting(exporting_ != nullptr && exporting_());
	bool fed = false;
	DelugeInputEvent event;
	while (deluge_control_poll_event(&event)) {
		fed = true;
		if (board_observer_ != nullptr) {
			board_observer_(event);
		}
		shell_.on_board_event(event, now_ms);
	}
	// The board's encoder ordinals are the profile's: each run of edges at the time the board decoded it.
	const std::span<const deluge::ui::widgets::core::EncoderRole> roles = shell_.lowering().profile().encoder_by_index;
	for (size_t i = 0; i < roles.size(); ++i) {
		std::array<DelugeEncoderEdges, DELUGE_ENCODER_EDGE_RUNS> runs{};
		const uint8_t n = deluge_encoder_take_timed_quadrature_edges(static_cast<uint8_t>(i), runs.data(),
		                                                             static_cast<uint8_t>(runs.size()));
		fed = fed || n != 0;
		for (uint8_t r = 0; r < n; ++r) {
			if (board_observer_ != nullptr) {
				board_observer_(DelugeInputEvent{
				    .kind = DELUGE_EVENT_ENCODER, .x = static_cast<uint8_t>(i), .y = 0, .value = runs[r].edges});
			}
			shell_.on_encoder_edges(static_cast<uint8_t>(i), runs[r].edges, now_ms, runs[r].time_us);
		}
	}
	const std::optional<uint32_t> wake = tick_(shell_, now_ms, fed);
	// What the pass left held decides what the engine may do until the next.
	deluge::gui::ui::send_engine_decisions();
	return wake;
}

namespace {

/// @brief The song's current clip, where the root views open.
std::optional<deluge::project::ClipAddress> current_clip() {
	const ::Clip* const clip = currentSong != nullptr ? currentSong->getCurrentClip() : nullptr;
	return clip != nullptr ? deluge::edits::clipAddressFor(*clip) : std::nullopt;
}

} // namespace

bool App::open_root(deluge::ui::shell::SceneKind kind) {
	return deluge::ui::scenes::open_root(shell_.stack(), kind, current_clip(),
	                                     currentSong != nullptr ? &currentSong->project : nullptr);
}

bool App::open_root_beneath(deluge::ui::shell::SceneKind kind) {
	return deluge::ui::scenes::open_root(shell_.stack(), kind, current_clip(),
	                                     currentSong != nullptr ? &currentSong->project : nullptr, true);
}

std::optional<uint32_t> App::shell_tick(deluge::ui::shell::Shell& shell, uint32_t now_ms, bool /*fed*/) {
	shell.tick(now_ms);
	return shell.next_wake(now_ms);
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
