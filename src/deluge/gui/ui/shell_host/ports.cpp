#include "ui/scenes/bind/ports/ports.h"
#include "base/error.h"
#include "gui/ui/root_ui.h" // IWYU pragma: keep — host-app: comparison of distinct pointer types ('UI *' and 'RootUI *')
#include "gui/ui/shell_host/arrangement_edits.h"
#include "gui/ui/shell_host/arrangement_rows.h"
#include "gui/ui/shell_host/arrangement_scroll.h"
#include "gui/ui/shell_host/audio_facts.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/automation_edits.h"
#include "gui/ui/shell_host/automation_facts.h"
#include "gui/ui/shell_host/card_actions.h"
#include "gui/ui/shell_host/card_facts.h"
#include "gui/ui/shell_host/clip_commands.h"
#include "gui/ui/shell_host/clip_edits.h"
#include "gui/ui/shell_host/clip_facts.h"
#include "gui/ui/shell_host/clip_notes.h"
#include "gui/ui/shell_host/clip_rows.h"
#include "gui/ui/shell_host/clip_screen.h"
#include "gui/ui/shell_host/clip_writes.h"
#include "gui/ui/shell_host/control_facts.h"
#include "gui/ui/shell_host/device_actions.h"
#include "gui/ui/shell_host/device_settings.h"
#include "gui/ui/shell_host/drum_creator.h"
#include "gui/ui/shell_host/edit_sink.h"
#include "gui/ui/shell_host/favourites.h"
#include "gui/ui/shell_host/indicators.h"
#include "gui/ui/shell_host/keyboard_columns.h"
#include "gui/ui/shell_host/keyboard_facts.h"
#include "gui/ui/shell_host/knob_holds.h"
#include "gui/ui/shell_host/launch_actions.h"
#include "gui/ui/shell_host/learn_sink.h"
#include "gui/ui/shell_host/lister.h"
#include "gui/ui/shell_host/midi_devices.h"
#include "gui/ui/shell_host/midi_feedback.h"
#include "gui/ui/shell_host/note_edits.h"
#include "gui/ui/shell_host/note_row_edits.h"
#include "gui/ui/shell_host/note_writes.h"
#include "gui/ui/shell_host/pattern_load_port.h"
#include "gui/ui/shell_host/performance_layouts.h"
#include "gui/ui/shell_host/performance_params.h"
#include "gui/ui/shell_host/performance_root.h"
#include "gui/ui/shell_host/played_automation.h"
#include "gui/ui/shell_host/ports.h"
#include "gui/ui/shell_host/preset_load_port.h"
#include "gui/ui/shell_host/preset_save_port.h"
#include "gui/ui/shell_host/root_views.h"
#include "gui/ui/shell_host/session_edits.h"
#include "gui/ui/shell_host/session_facts.h"
#include "gui/ui/shell_host/session_macros.h"
#include "gui/ui/shell_host/song_browser_ports.h"
#include "gui/ui/shell_host/sound_facts.h"
#include "gui/ui/shell_host/sound_writes.h"
#include "gui/ui/shell_host/take_actions.h"
#include "gui/ui/shell_host/track_audition.h"
#include "gui/ui/shell_host/track_edits.h"
#include "gui/ui/shell_host/track_facts.h"
#include "gui/ui/shell_host/transport.h"
#include "gui/ui/shell_host/transport_actions.h"
#include "gui/ui/shell_host/ui_facts.h"
#include "gui/ui/shell_host/velocity_edits.h"
#include "gui/ui/shell_host/view_actions.h"
#include "gui/ui/shell_host/view_leds.h"
#include "gui/ui/shell_host/waveforms.h"
#include "gui/ui/ui.h"
#include "model/action/action_logger.h"
#include "modulation/action/action_type.h"

#include "base/error.h"
#include "board_config.h"
#include "gui/ui/shell_guest_follow.h"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/audition_voices.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/note_clipboard.h"
#include "gui/ui/shell_host/song_actions_port.h"
#include "gui/views/arranger_root.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/audio_clip/audio_clip_scene.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/overlay/count_in_scene.h"
#include "ui/scenes/overlay/screensaver_scene.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/services/record_arming.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/scenes/slicing/slicer_scene.h"

namespace deluge::gui::shell_host {

const deluge::ui::scenes::bind::Ports& host_ports() {
	// Only the UI tier reads it, so it sits in SDRAM, off the audio tier's SRAM budget.
	PLACE_SDRAM_BSS static const deluge::ui::scenes::bind::Ports ports{
	    .audio = &gui::shell_host::audio_facts(),
	    .card = &gui::shell_host::card_facts(),
	    .ui = &gui::shell_host::ui_facts(),
	    .sound = &gui::shell_host::sound_facts(),
	    .clips = &gui::shell_host::clip_facts(),
	    .tracks = &gui::shell_host::track_facts(),
	    .controls = &gui::shell_host::control_facts(),
	    .clip_writes = &gui::shell_host::clip_writes(),
	    .sound_writes = &gui::shell_host::sound_writes(),
	    .learn = &gui::shell_host::learn_sink(),
	    .midi = &gui::shell_host::midi_devices(),
	    .writes = &gui::shell_host::edit_sink(),
	    .controls_sink = &gui::shell_host::edit_sink(),
	    .device = &gui::shell_host::device_settings(),
	    .device_actions = &gui::shell_host::device_actions(),
	    .song_actions = &gui::shell_host::song_actions(),
	    .song_load = &gui::shell_host::song_load(),
	    .song_save = &gui::shell_host::song_save(),
	    .preset_save = &gui::shell_host::preset_save(),
	    .preset_load = &gui::shell_host::preset_load(),
	    .pattern_load = &gui::shell_host::pattern_load(),
	    .song_preview = &gui::shell_host::song_preview(),
	    .midi_feedback = &gui::shell_host::midi_feedback(),
	    .played_automation = &gui::shell_host::played_automation(),
	    .transport = &gui::shell_host::transport(),
	    .transport_actions = &gui::shell_host::transport_actions(),
	    .waveforms = &gui::shell_host::waveforms(),
	    .take_actions = &gui::shell_host::take_actions(),
	    .indicators = &gui::shell_host::indicators(),
	    .knob_holds = &gui::shell_host::knob_holds(),
	    .view_actions = &gui::shell_host::view_actions(),
	    .view_leds = &gui::shell_host::view_leds(),
	    .root_views = &gui::shell_host::root_views(),
	    .macros = &gui::shell_host::session_macros(),
	    .performance = &gui::shell_host::performance_params(),
	    .performance_layouts = &gui::shell_host::performance_layouts(),
	    .performance_root = &gui::shell_host::performance_root(),
	    .lister = &gui::shell_host::lister(),
	    .card_actions = &gui::shell_host::card_actions(),
	    .favourites = &gui::shell_host::favourites(),
	    .clip_notes = &gui::shell_host::clip_notes(),
	    .clip_edits = &gui::shell_host::clip_edits(),
	    .keyboard = &gui::shell_host::keyboard_facts(),
	    .clip_screen = &gui::shell_host::clip_screen(),
	    .keyboard_columns = &gui::shell_host::keyboard_columns(),
	    .session = &gui::shell_host::session_facts(),
	    .launch = &gui::shell_host::launch_actions(),
	    .session_edits = &gui::shell_host::session_edits(),
	    .track_edits = &gui::shell_host::track_edits(),
	    .session_menus = &gui::shell_host::session_menus(),
	    .note_edits = &gui::shell_host::note_edits(),
	    .note_row_edits = &gui::shell_host::note_row_edits(),
	    .note_writes = &gui::shell_host::note_writes(),
	    .clip_commands = &gui::shell_host::clip_commands(),
	    .drum_creator = &gui::shell_host::drum_creator(),
	    .note_clipboard = &gui::shell_host::note_clipboard(),
	    .arrangement = &gui::shell_host::arrangement_rows(),
	    .arrangement_scroll = &gui::shell_host::arrangement_scroll(),
	    .arrangement_edits = &gui::shell_host::arrangement_edits(),
	    .track_audition = &gui::shell_host::track_audition(),
	    .note_session = &gui::ui::shared_note_edit_session(),
	    .automation = &gui::shell_host::automation_facts(),
	    .automation_selection = &gui::shell_host::automation_selection(),
	    .automation_edits = &gui::shell_host::automation_edits(),
	    .automation_arrangement = &gui::shell_host::automation_arrangement(),
	    .velocity_facts = &gui::shell_host::velocity_facts(),
	    .velocity_edits = &gui::shell_host::velocity_edits(),
	    .note_holds = &gui::shell_host::note_holds(),
	    .audition_voices = &gui::shell_host::audition_voices(),
	    .follow = &gui::shared_arrangement_follow(),
	    .record_arming = &gui::shell_host::shared_record_arming(),
	    .automation_leaves = &gui::shell_host::automation_leaves(),
	    .clip_rows = &gui::shell_host::clip_row_facts(),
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
	const deluge::ui::scenes::bind::Ports& ports = deluge::gui::shell_host::host_ports();
	shared_record_arming().set_change_hook(&arrangerArmingModeFollows);
	deluge::ui::scenes::overlay::count_in_scene().set_transport(ports.transport);
	deluge::ui::scenes::overlay::screensaver_scene().set_device(ports.device);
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

uint64_t next_setting_run() {
	static uint64_t next = 0;
	return ++next;
}

Error setting_apply(edits::Context& ctx, edits::Edit& edit, uint64_t run) {
	if (getCurrentUI() == getRootUI()) {
		return edits::apply(ctx, edit); // no menu up: a knob's push or a root view's write, which records no step
	}
	return edits::apply(ctx, edit,
	                    edits::StepOpening{.type = ActionType::SETTING_EDIT,
	                                       .addition = ActionAddition::ALLOWED,
	                                       .join_same_scope_only = true,
	                                       .from_menu = true,
	                                       .run = edits::RunKey{.key = edits::MergeKey::SETTING_RUN, .scope = run}});
}

bool setting_applied(edits::Edit& edit, uint64_t run) {
	edits::Context ctx{*currentSong, currentSong->project};
	return setting_apply(ctx, edit, run) == Error::NONE;
}

} // namespace deluge::gui::shell_host
