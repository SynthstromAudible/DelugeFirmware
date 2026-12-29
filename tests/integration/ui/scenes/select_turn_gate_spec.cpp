/// @file
/// @brief The guest's select-encoder gate under the menu: `SoundEditor::selectEncoderAction` edits only in the
/// UI
///        modes `selectEncoderUIModes` lists, and not while LEARN holds learn mode.
///
/// The menu is opened on the global guest over the instrument clip view, as `openMenu` leaves it, and every turn
/// arrives through `ShellHostUI::selectEncoderAction`, the hook the firmware calls. The page is the MIDI follow
/// CHANNEL list: a turn moves its cursor, and its first row, CHANNEL A, allows learn.

#include "gui/ui/root_ui.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/ui.h"
#include "support/root_input.h"

#include "support/held_gestures.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/settings.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/root_kinds.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"

#include "support/global_guest_menu.h"
#include "support/song_fixture.h"

#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace menu = deluge::ui::scenes::menu;
namespace nodes = deluge::ui::scenes::menu::nodes;
namespace spec = deluge::ui::scenes::spec;
using deluge::ui::scenes::menu_scene;

/// @brief Stage nothing held however an example ends.
struct UiModeGuard {
	UiModeGuard() = default;
	UiModeGuard(const UiModeGuard&) = delete;
	UiModeGuard& operator=(const UiModeGuard&) = delete;
	~UiModeGuard() { deluge::ui::scenes::spec::stage({}); }
};

/// @brief Open the follow CHANNEL list on the global guest over the instrument clip view, and let it draw.
bool open_follow_list(spec::SongFixture& fx) {
	seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
	(void)menu::assign_node_ids(nodes::kAllRoots);
	menu_scene().open(nodes::midi_follow_channel, spec::menu_context_at(fx, menu::MenuContext::Root::Settings));
	shellHostUI.setInitialScene(
	    deluge::ui::shell::SceneId{deluge::ui::shell::SceneKind::FirstApp, menu::node_id(nodes::midi_follow_channel)});
	if (!deluge::gui::ui::openGuest()) {
		return false;
	}
	for (int32_t i = 0; i < 4; i++) {
		deluge::ui::test::root_input::tick();
	}
	return true;
}

int32_t cursor() {
	return menu_scene().state().list[menu_scene().state().depth].cursor;
}

/// @brief One select detent through the guest, and the tick that acts on it.
void select_turn() {
	deluge::ui::test::root_input::select(1);
	deluge::ui::test::root_input::tick();
}

} // namespace

// clang-format off
describe select_turn_gate("gui::ui::ShellHostUI::selectEncoderAction under the menu scene", $ {
	it("moves the menu with no UI mode on", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_follow_list(fx)).to_be_true();
		deluge::ui::scenes::spec::stage({});
		const int32_t before = cursor();
		select_turn();
		expect(cursor()).to_equal(before + 1);
	});

	it("moves the menu while auditioning, which selectEncoderUIModes lists", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_follow_list(fx)).to_be_true();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Auditioning});
		const int32_t before = cursor();
		select_turn();
		expect(cursor()).to_equal(before + 1);
	});

	it("leaves the menu alone with the horizontal encoder's button held, which selectEncoderUIModes does not list", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_follow_list(fx)).to_be_true();
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::XEncoderHeld});
		const int32_t before = cursor();
		select_turn();
		expect(cursor()).to_equal(before);
	});

	it("leaves the menu alone while LEARN is held, and moves it once LEARN is released", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		UiModeGuard mode_guard;
		spec::SongFixture fx = spec::make_synth_song();
		expect(open_follow_list(fx)).to_be_true();
		deluge::ui::scenes::spec::stage({});
		const int32_t before = cursor();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Learn, true);
		deluge::ui::test::root_input::tick();
		expect(menu_scene().learn_mode()).to_be_true();
		select_turn();
		expect(cursor()).to_equal(before);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::Learn, false);
		deluge::ui::test::root_input::tick();
		expect(menu_scene().learn_mode()).to_be_false();
		select_turn();
		expect(cursor()).to_equal(before + 1);
	});
});
// clang-format on

DELUGE_SPEC(select_turn_gate_spec, select_turn_gate)
