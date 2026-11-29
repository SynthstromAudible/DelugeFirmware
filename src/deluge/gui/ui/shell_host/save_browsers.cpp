/// @file
/// @brief The preset save browsers, opened as the save browser scene through the guest. See
///        `gui/ui/save_browsers.h`.

#include "gui/ui/save_browsers.h"

#include "gui/ui/root_ui.h"
#include "gui/ui/save/document_jobs.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "hid/display/display.h"
#include "model/clip/clip.h"
#include "model/instrument/instrument.h"
#include "model/song/song.h"
#include "ui/scenes/save/save_scene.h"

#include <optional>
#include <utility>

namespace deluge::gui::ui {

namespace {

namespace sv = deluge::ui::scenes::save;

/// @return The row that saves an instrument of @p type, or none for a type with no preset.
[[nodiscard]] std::optional<sv::SaveTarget> row_for(OutputType type) {
	switch (type) {
	case OutputType::SYNTH:
		return sv::SaveTarget::Synth;
	case OutputType::KIT:
		return sv::SaveTarget::Kit;
	case OutputType::MIDI_OUT:
		return sv::SaveTarget::MidiPreset;
	case OutputType::CV:
	case OutputType::AUDIO:
	case OutputType::NONE:
		return std::nullopt;
	}
	return std::nullopt;
}

/// @brief Bind the preset saver to @p job and open the save browser on @p row: over the open guest, or in a new guest
///        over the view.
bool open_row(sv::SaveTarget row, const deluge::gui::save::DocumentJob& job) {
	deluge::gui::shell_host::bind_preset_save(job);
	deluge::ui::scenes::menu::MenuContext ctx{};
	ctx.ports = deluge::gui::shell_host::host_ports();
	sv::save_scene().open(ctx);
	const deluge::ui::shell::SceneId scene{.kind = sv::kSaveSceneKind, .arg = std::to_underlying(row)};
	if (isUIOpen(&shellHostUI)) {
		const bool pushed = shellHostUI.shell().stack().push(scene);
		if (!pushed) {
			sv::save_scene().cancel_open();
		}
		ShellRuntime::armTickSoon();
		return pushed;
	}
	shellHostUI.setInitialScene(scene);
	// As every guest opens: whatever popup legacy's display holds does not stay over the browser.
	display->cancelPopup();
	if (!openUI(&shellHostUI)) {
		sv::save_scene().cancel_open();
		return false;
	}
	// Opened over the view with no editor: its close saves no settings and leaves the UI mode alone.
	shellHostUI.markVisitWithoutEditor();
	return true;
}

} // namespace

bool openPresetSaveBrowser() {
	Instrument* const instrument = getCurrentInstrument();
	if (instrument == nullptr) {
		return false;
	}
	const std::optional<sv::SaveTarget> row = row_for(instrument->type);
	if (!row.has_value()) {
		return false;
	}
	return open_row(*row, {.kind = deluge::gui::save::DocumentKind::InstrumentPreset,
	                       .output_type = instrument->type,
	                       .instrument = instrument,
	                       .clip = getCurrentClip()});
}

bool openPatternSaveBrowser() {
	Instrument* const instrument = getCurrentInstrument();
	Clip* const clip = getCurrentClip();
	if (instrument == nullptr || clip == nullptr || instrument->type == OutputType::AUDIO) {
		return false;
	}
	// `SavePatternUI::opened`: a kit's pattern is the whole kit's under affect-entire, else the selected drum's.
	const bool kit = instrument->type == OutputType::KIT;
	const bool drum_only = kit && !getRootUI()->getAffectEntire();
	const sv::SaveTarget row = !kit        ? sv::SaveTarget::MelodicPattern
	                           : drum_only ? sv::SaveTarget::DrumPattern
	                                       : sv::SaveTarget::KitPattern;
	return open_row(row, {.kind = deluge::gui::save::DocumentKind::Pattern,
	                      .output_type = instrument->type,
	                      .instrument = instrument,
	                      .clip = clip,
	                      .selected_drum_only = drum_only});
}

bool openMidiDeviceSaveBrowser() {
	Instrument* const instrument = getCurrentInstrument();
	if (instrument == nullptr || instrument->type != OutputType::MIDI_OUT) {
		return false;
	}
	return open_row(sv::SaveTarget::MidiDevice, {.kind = deluge::gui::save::DocumentKind::MidiDevice,
	                                             .output_type = OutputType::MIDI_OUT,
	                                             .instrument = instrument});
}

bool openKitRowSaveBrowser(SoundDrum& drum, ParamManagerForTimeline& params) {
	return open_row(sv::SaveTarget::KitRow, {.kind = deluge::gui::save::DocumentKind::KitRow,
	                                         .output_type = OutputType::SYNTH,
	                                         .drum = &drum,
	                                         .params = &params});
}

} // namespace deluge::gui::ui
