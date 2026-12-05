/// @file
/// @brief The song context menus, opened as the context menu scene through the guest. See `gui/ui/song_menus.h`.

#include "gui/ui/song_menus.h"
#include "util/launch_style_menu_open.h"
#include "util/scale_list_open.h"

#include "ui/scenes/context_menu/context_menu_scene.h"

#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "hid/display/display.h"
#include "model/clip/clip.h"
#include "model/song/song.h"

#include <utility>

namespace deluge::gui::ui {

namespace {

/// @return The context menu scene's descriptor for @p menu.
deluge::ui::scenes::context_menu::DescriptorId descriptor_of(SongMenu menu) {
	using deluge::ui::scenes::context_menu::DescriptorId;
	switch (menu) {
	case SongMenu::ClearSong:
		return DescriptorId::ClearSong;
	case SongMenu::CancelStemExport:
		return DescriptorId::CancelStemExport;
	case SongMenu::DoneStemExport:
		return DescriptorId::DoneStemExport;
	case SongMenu::MidiLearnMode:
		return DescriptorId::MidiLearnMode;
	case SongMenu::SongMacros:
		return DescriptorId::SongMacros;
	case SongMenu::SelectScale:
		return DescriptorId::SelectScale;
	}
	return DescriptorId::ClearSong;
}

} // namespace

namespace {

/// @brief Open the context menu @p id on @p ctx: over the open guest, in place of a context menu already up there, or
///        in a new guest over the view.
bool open_context_menu(deluge::ui::scenes::context_menu::DescriptorId id,
                       const deluge::ui::scenes::menu::MenuContext& ctx) {
	namespace cm = deluge::ui::scenes::context_menu;
	const deluge::ui::shell::SceneId scene{.kind = cm::kContextMenuSceneKind, .arg = std::to_underlying(id)};
	if (isUIOpen(&shellHostUI)) {
		deluge::ui::shell::SceneStack& stack = shellHostUI.shell().stack();
		// One context menu at a time: DONE takes the cancel window's place when the export ends under it. Only the
		// export's windows can be up then: MIDI learn and the song macros do not open while an export runs. The scene
		// is one object, and the remove's exit clears its context, so it is pointed at this one after.
		(void)stack.remove(cm::kContextMenuSceneKind);
		cm::context_menu_scene().open(ctx);
		const bool pushed = stack.push(scene);
		ShellRuntime::armTickSoon();
		return pushed;
	}
	cm::context_menu_scene().open(ctx);
	shellHostUI.setInitialScene(scene);
	// As every guest opens: whatever popup legacy's display holds does not stay over the menu.
	display->cancelPopup();
	if (!openUI(&shellHostUI)) {
		return false;
	}
	// Legacy opens the menu over the view with no editor: its close saves no settings and leaves the UI mode alone.
	shellHostUI.markVisitWithoutEditor();
	return true;
}

} // namespace

bool openSongMenu(SongMenu menu) {
	deluge::ui::scenes::menu::MenuContext ctx{};
	ctx.ports = deluge::gui::shell_host::host_ports();
	// The scale list reads the song's scales from its model
	ctx.model = currentSong != nullptr ? &currentSong->project : nullptr;
	return open_context_menu(descriptor_of(menu), ctx);
}

bool openClipSettings(const Clip& clip) {
	deluge::ui::scenes::menu::MenuContext ctx{};
	ctx.ports = deluge::gui::shell_host::host_ports();
	ctx.model = currentSong != nullptr ? &currentSong->project : nullptr;
	ctx.addresses.clip = deluge::project::ClipAddress{.clip_id = clip.id()};
	return open_context_menu(deluge::ui::scenes::context_menu::DescriptorId::ClipSettings, ctx);
}

bool scaleListOpen() {
	return contextMenuIsUp()
	       && deluge::ui::scenes::context_menu::context_menu_scene().descriptor_id()
	              == deluge::ui::scenes::context_menu::DescriptorId::SelectScale;
}

bool launchStyleMenuOpen() {
	return contextMenuIsUp()
	       && deluge::ui::scenes::context_menu::context_menu_scene().descriptor_id()
	              == deluge::ui::scenes::context_menu::DescriptorId::LaunchStyle;
}

bool contextMenuIsUp() {
	if (getCurrentUI()->getUIType() == UIType::CONTEXT_MENU) {
		return true;
	}
	return getCurrentUI() == &shellHostUI && shellHostUI.shell().stack().has_input_scene()
	       && shellHostUI.shell().stack().input_top().kind() == deluge::ui::scenes::context_menu::kContextMenuSceneKind;
}

} // namespace deluge::gui::ui
