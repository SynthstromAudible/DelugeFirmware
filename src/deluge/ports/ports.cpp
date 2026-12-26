#include "ui/scenes/bind/ports/ports.h"
#include "base/error.h"
#include "ports/arrangement_edits.h"
#include "ports/arrangement_rows.h"
#include "ports/arrangement_scroll.h"
#include "ports/audio_facts.h"
#include "ports/audition_voices.h"
#include "ports/automation_edits.h"
#include "ports/automation_facts.h"
#include "ports/automation_root.h"
#include "ports/card_actions.h"
#include "ports/card_facts.h"
#include "ports/clip_commands.h"
#include "ports/clip_edits.h"
#include "ports/clip_facts.h"
#include "ports/clip_notes.h"
#include "ports/clip_rows.h"
#include "ports/clip_screen.h"
#include "ports/clip_writes.h"
#include "ports/control_facts.h"
#include "ports/device_actions.h"
#include "ports/device_settings.h"
#include "ports/drum_creator.h"
#include "ports/edit_sink.h"
#include "ports/favourites.h"
#include "ports/indicators.h"
#include "ports/instrument_clip_root.h"
#include "ports/keyboard_columns.h"
#include "ports/keyboard_facts.h"
#include "ports/knob_holds.h"
#include "ports/launch_actions.h"
#include "ports/learn_sink.h"
#include "ports/lister.h"
#include "ports/midi_devices.h"
#include "ports/midi_feedback.h"
#include "ports/note_edits.h"
#include "ports/note_row_edits.h"
#include "ports/note_writes.h"
#include "ports/pattern_load.h"
#include "ports/performance_layouts.h"
#include "ports/performance_params.h"
#include "ports/performance_root.h"
#include "ports/played_automation.h"
#include "ports/ports.h"
#include "ports/preset_load.h"
#include "ports/preset_save.h"
#include "ports/root_steps.h"
#include "ports/root_views.h"
#include "ports/session_edits.h"
#include "ports/session_facts.h"
#include "ports/session_macros.h"
#include "ports/song_browser_ports.h"
#include "ports/sound_facts.h"
#include "ports/sound_writes.h"
#include "ports/take_actions.h"
#include "ports/track_audition.h"
#include "ports/track_edits.h"
#include "ports/track_facts.h"
#include "ports/transport.h"
#include "ports/transport_actions.h"
#include "ports/ui_facts.h"
#include "ports/velocity_edits.h"
#include "ports/view_actions.h"
#include "ports/view_leds.h"
#include "ports/waveforms.h"

#include "base/error.h"
#include "board_config.h"
#include "gui/ui/shell_guest_follow.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/views/arranger_root.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_step.h"
#include "model/song/song.h"
#include "ports/audition_voices.h"
#include "ports/host_ports.h"
#include "ports/note_clipboard.h"
#include "ports/song_actions.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/audio_clip/audio_clip_scene.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/overlay/screensaver_scene.h"
#include "ui/scenes/overlay/stem_export_scene.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/services/record_arming.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/scenes/slicing/slicer_scene.h"

namespace deluge::ports {

const deluge::ui::scenes::bind::Ports& host_ports() {
	// Only the UI tier reads it, so it sits in SDRAM, off the audio tier's SRAM budget.
	PLACE_SDRAM_BSS static const deluge::ui::scenes::bind::Ports ports{
	    .audio = &deluge::ports::audio_facts(),
	    .card = &deluge::ports::card_facts(),
	    .ui = &deluge::ports::ui_facts(),
	    .sound = &deluge::ports::sound_facts(),
	    .clips = &deluge::ports::clip_facts(),
	    .tracks = &deluge::ports::track_facts(),
	    .controls = &deluge::ports::control_facts(),
	    .clip_writes = &deluge::ports::clip_writes(),
	    .sound_writes = &deluge::ports::sound_writes(),
	    .learn = &deluge::ports::learn_sink(),
	    .midi = &deluge::ports::midi_devices(),
	    .writes = &deluge::ports::edit_sink(),
	    .controls_sink = &deluge::ports::edit_sink(),
	    .device = &deluge::ports::device_settings(),
	    .device_actions = &deluge::ports::device_actions(),
	    .song_actions = &deluge::ports::song_actions(),
	    .song_load = &deluge::ports::song_load(),
	    .song_save = &deluge::ports::song_save(),
	    .preset_save = &deluge::ports::preset_save(),
	    .preset_load = &deluge::ports::preset_load(),
	    .pattern_load = &deluge::ports::pattern_load(),
	    .song_preview = &deluge::ports::song_preview(),
	    .midi_feedback = &deluge::ports::midi_feedback(),
	    .played_automation = &deluge::ports::played_automation(),
	    .transport = &deluge::ports::transport(),
	    .transport_actions = &deluge::ports::transport_actions(),
	    .waveforms = &deluge::ports::waveforms(),
	    .take_actions = &deluge::ports::take_actions(),
	    .indicators = &deluge::ports::indicators(),
	    .knob_holds = &deluge::ports::knob_holds(),
	    .view_actions = &deluge::ports::view_actions(),
	    .view_leds = &deluge::ports::view_leds(),
	    .root_views = &deluge::ports::root_views(),
	    .macros = &deluge::ports::session_macros(),
	    .performance = &deluge::ports::performance_params(),
	    .performance_layouts = &deluge::ports::performance_layouts(),
	    .performance_root = &deluge::ports::performance_root(),
	    .root_steps = &deluge::ports::root_steps(),
	    .automation_root = &deluge::ports::automation_root(),
	    .instrument_clip_root = &deluge::ports::instrument_clip_root(),
	    .lister = &deluge::ports::lister(),
	    .card_actions = &deluge::ports::card_actions(),
	    .favourites = &deluge::ports::favourites(),
	    .clip_notes = &deluge::ports::clip_notes(),
	    .clip_edits = &deluge::ports::clip_edits(),
	    .keyboard = &deluge::ports::keyboard_facts(),
	    .clip_screen = &deluge::ports::clip_screen(),
	    .keyboard_columns = &deluge::ports::keyboard_columns(),
	    .session = &deluge::ports::session_facts(),
	    .launch = &deluge::ports::launch_actions(),
	    .session_edits = &deluge::ports::session_edits(),
	    .track_edits = &deluge::ports::track_edits(),
	    .session_menus = &deluge::ports::session_menus(),
	    .note_edits = &deluge::ports::note_edits(),
	    .note_row_edits = &deluge::ports::note_row_edits(),
	    .note_writes = &deluge::ports::note_writes(),
	    .clip_commands = &deluge::ports::clip_commands(),
	    .drum_creator = &deluge::ports::drum_creator(),
	    .note_clipboard = &deluge::ports::note_clipboard(),
	    .arrangement = &deluge::ports::arrangement_rows(),
	    .arrangement_scroll = &deluge::ports::arrangement_scroll(),
	    .arrangement_edits = &deluge::ports::arrangement_edits(),
	    .track_audition = &deluge::ports::track_audition(),
	    .note_session = &gui::ui::shared_note_edit_session(),
	    .automation = &deluge::ports::automation_facts(),
	    .automation_selection = &deluge::ports::automation_selection(),
	    .automation_edits = &deluge::ports::automation_edits(),
	    .automation_arrangement = &deluge::ports::automation_arrangement(),
	    .velocity_facts = &deluge::ports::velocity_facts(),
	    .velocity_edits = &deluge::ports::velocity_edits(),
	    .note_holds = &deluge::ports::note_holds(),
	    .audition_voices = &deluge::ports::audition_voices(),
	    .follow = &gui::shared_arrangement_follow(),
	    .record_arming = &deluge::ports::shared_record_arming(),
	    .automation_leaves = &deluge::ports::automation_leaves(),
	    .clip_rows = &deluge::ports::clip_row_facts(),
	};
	return ports;
}

deluge::ui::scenes::services::RecordArming& shared_record_arming() {
	// Only the UI tier reads it, so it sits in SDRAM, off the audio tier's SRAM budget; it is constant-initialised to
	// all zeros there, its first state with no hook.
	PLACE_SDRAM_BSS static deluge::ui::scenes::services::RecordArming arming;
	return arming;
}

void install_scene_ports() {
	const deluge::ui::scenes::bind::Ports& ports = deluge::ports::host_ports();
	shared_record_arming().set_change_hook(&arrangerArmingModeFollows);
	deluge::ui::scenes::overlay::screensaver_scene().set_device(ports.device);
	deluge::ui::scenes::overlay::stem_export_scene().set_audio(ports.audio);
	deluge::ui::scenes::slicing::slicer_scene().set_ports(&ports);
	deluge::ui::scenes::audio_clip::audio_clip_scene().set_ports(&ports);
	deluge::ui::scenes::performance::performance_scene().set_ports(&ports);
	deluge::ui::scenes::keyboard::keyboard_scene().set_ports(&ports);
	deluge::ui::scenes::session::session_scene().set_ports(&ports);
	deluge::ui::scenes::arranger::arranger_scene().set_ports(&ports);
	deluge::ui::scenes::automation::automation_scene().set_ports(&ports);
	deluge::ui::scenes::instrument_clip::instrument_clip_scene().set_ports(&ports);
}

bool applied(edits::Edit& edit) {
	edits::Context ctx{*currentSong, currentSong->project};
	return edits::apply(ctx, edit) == Error::NONE;
}

bool applied(edits::ReversibleEdit& edit, edits::StepOpening opening) {
	edits::Context ctx{*currentSong, currentSong->project};
	return edits::apply(ctx, edit, opening) == Error::NONE;
}

bool applied(edits::Edit& edit, edits::StepOpening opening) {
	edits::Context ctx{*currentSong, currentSong->project};
	return edits::apply(ctx, edit, opening) == Error::NONE;
}

Error setting_apply(edits::Context& ctx, edits::Edit& edit, uint64_t run) {
	return edits::apply(ctx, edit, edits::setting_step(run));
}

bool setting_applied(edits::Edit& edit, uint64_t run) {
	edits::Context ctx{*currentSong, currentSong->project};
	return setting_apply(ctx, edit, run) == Error::NONE;
}

} // namespace deluge::ports
