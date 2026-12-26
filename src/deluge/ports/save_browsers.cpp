/// @file
/// @brief The preset save browsers, opened as the save browser scene through the guest. See
///        `gui/ui/save_browsers.h`.

#include "gui/ui/save_browsers.h"

#include "gui/ui/root_ui.h"
#include "model/clip/clip.h"
#include "model/instrument/instrument.h"
#include "model/song/song.h"
#include "ports/guest_scenes.h"
#include "ports/host_ports.h"
#include "ports/preset_save.h"
#include "ports/root_answers.h"
#include "ports/view.h"
#include "storage/save/document_jobs.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/save/save_scene.h"

#include "definitions_cxx.hpp"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/menu/context.h"
import std;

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
bool open_row(sv::SaveTarget row, const deluge::storage::save::DocumentJob& job) {
	deluge::ports::bind_preset_save(job);
	deluge::ui::scenes::menu::MenuContext ctx{};
	ctx.ports = deluge::ports::host_ports();
	sv::save_scene().open(ctx);
	const deluge::ui::shell::SceneId scene{.kind = sv::kSaveSceneKind, .arg = std::to_underlying(row)};
	if (!deluge::ports::open_guest_scene(scene)) {
		sv::save_scene().cancel_open();
		return false;
	}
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
	return open_row(*row, {.kind = deluge::storage::save::DocumentKind::InstrumentPreset,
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
	const bool drum_only = kit && !deluge::ports::affect_entire(deluge::ports::view::root().affect_entire);
	const sv::SaveTarget row = !kit        ? sv::SaveTarget::MelodicPattern
	                           : drum_only ? sv::SaveTarget::DrumPattern
	                                       : sv::SaveTarget::KitPattern;
	return open_row(row, {.kind = deluge::storage::save::DocumentKind::Pattern,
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
	return open_row(sv::SaveTarget::MidiDevice, {.kind = deluge::storage::save::DocumentKind::MidiDevice,
	                                             .output_type = OutputType::MIDI_OUT,
	                                             .instrument = instrument});
}

bool openKitRowSaveBrowser(SoundDrum& drum, ParamManagerForTimeline& params) {
	return open_row(sv::SaveTarget::KitRow, {.kind = deluge::storage::save::DocumentKind::KitRow,
	                                         .output_type = OutputType::SYNTH,
	                                         .drum = &drum,
	                                         .params = &params});
}

} // namespace deluge::gui::ui
