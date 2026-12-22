/// @file
/// @brief The preset load browser, opened as the load browser scene through the guest. See `gui/ui/load_browsers.h`.

#include "gui/ui/load_browsers.h"

#include "definitions_cxx.hpp"
#include "gui/ui/menu_view_of.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_host/guest_scenes.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/load_browsers.h"
#include "gui/ui/shell_host/pattern_load_port.h"
#include "gui/ui/shell_host/preset_load_port.h"
#include "gui/ui/ui.h"
#include "model/clip/clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "ui/scenes/bind/ports/pattern_load.h"
#include "ui/scenes/browser/browser_kind.h"
#include "ui/scenes/browser/browser_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/pattern_load/pattern_load_scene.h"
#include "ui/scenes/preset_load/preset_load_scene.h"

#include "model/edits/note_params.h"
#include "ui/scenes/bind/ports/pattern_load.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/menu/context.h"
import std;

namespace deluge::gui::ui {

namespace {

namespace pl = deluge::ui::scenes::preset_load;

namespace br = deluge::ui::scenes::browser;

/// @brief Open the load browser, its loader bound already.
bool open_browser() {
	deluge::ui::scenes::menu::MenuContext ctx{};
	ctx.ports = deluge::gui::shell_host::host_ports();
	pl::preset_load_scene().open(ctx);
	if (!deluge::gui::shell_host::open_guest_scene({.kind = pl::kPresetLoadSceneKind, .arg = 0})) {
		pl::preset_load_scene().cancel_open();
		return false;
	}
	return true;
}

} // namespace

bool openPresetLoadBrowser(OutputType type, Instrument& instrument, InstrumentClip* clip) {
	deluge::gui::shell_host::bind_preset_load_instrument(type, &instrument, clip);
	return open_browser();
}

bool openSynthToKitRowBrowser(Instrument& kit, InstrumentClip& clip, SoundDrum* drum, const NoteRow& row) {
	deluge::gui::shell_host::bind_preset_load_kit_row(&kit, &clip, drum, row);
	return open_browser();
}

bool openPatternLoadBrowser(PatternPaste paste) {
	namespace pt = deluge::ui::scenes::pattern_load;
	namespace bind = deluge::ui::scenes::bind;
	Output* const output = getCurrentOutput();
	if (output == nullptr || output->type == OutputType::AUDIO) {
		return false;
	}
	// `LoadPatternUI::opened`: a kit's pattern is the whole kit's under affect-entire, else the selected drum's.
	const bool kit = output->type == OutputType::KIT;
	const bind::PatternRow row = !kit                             ? bind::PatternRow::Melodic
	                             : getRootUI()->getAffectEntire() ? bind::PatternRow::Kit
	                                                              : bind::PatternRow::Drum;
	const bind::PasteMode mode = paste == PatternPaste::NoOverwrite ? bind::PasteMode::NoOverwrite
	                             : paste == PatternPaste::NoScaling ? bind::PasteMode::NoScaling
	                                                                : bind::PasteMode::Plain;
	deluge::gui::shell_host::bind_pattern_load(row, mode);
	deluge::ui::scenes::menu::MenuContext ctx{};
	ctx.ports = deluge::gui::shell_host::host_ports();
	pt::pattern_load_scene().open(ctx);
	if (!deluge::gui::shell_host::open_guest_scene({.kind = pt::kPatternLoadSceneKind, .arg = 0})) {
		pt::pattern_load_scene().cancel_open();
		// The refusal left no scene to clear the browser's context, and no UI write follows the clearing.
		deluge::gui::ui::send_engine_decisions();
		return false;
	}
	return true;
}

bool patternLoadOpen() {
	return deluge::ui::scenes::pattern_load::pattern_load_scene().is_open();
}

bool openMidiDeviceLoadBrowser() {
	br::browser_scene().open(deluge::gui::shell_host::midi_device_load_context());
	return deluge::gui::shell_host::open_guest_scene(
	    {.kind = br::kBrowserSceneKind, .arg = std::to_underlying(br::BrowserId::MidiDeviceDefinition)});
}

} // namespace deluge::gui::ui

namespace deluge::gui::shell_host {

deluge::ui::scenes::menu::MenuContext midi_device_load_context() {
	return deluge::ui::scenes::menu::context_for(currentSong->project, &host_ports(), menuViewOf(getCurrentClip()), 0,
	                                             false, false, false, false);
}

} // namespace deluge::gui::shell_host
