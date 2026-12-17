/// @file
/// @brief The session's clip settings and launch style as context-menu descriptors, on the context menu scene over
///        the eight-clip song: their titles and options as legacy's `ClipSettingsMenu` and `LaunchStyleMenu` list
///        them, Clip Mode opening inside the window and BACK returning to Clip Settings, the launch style following
///        the cursor, Convert to Audio, and Clip Name opening the rename scene on the clip.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "libdeluge/control_surface.h"
#include "modulation/action/action_type.h"
#include "project/clip_address.h"
#include "project/launch_style.h"
#include "support/session_rig.h"

#include "gui/l10n/strings.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/launch_actions.h"
#include "gui/ui/ui.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "support/session_song.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/rename/rename_scene.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"

#include "support/mocks/fake_surfaces.h"

#include "gui/ui/shell_runtime.h"
#include "gui/views/session_root.h"
#include "ui/scenes/session/session_scene.h"

#include <array>
#include <cstddef>
#include <cstdint>

#include "board_layout.hpp"
#include "cppspec.hpp"
#include "definitions_cxx.hpp"
#include "modulation/action/action_type.h"
#include "project/clip_address.h"
#include "project/launch_style.h"
#include "project/note_address.h"
#include "support/spec_main.h"
#include "ui/scenes/bind/ports/launch_actions.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/target.h"
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

namespace ss = deluge::ui::test::session;
namespace cm = deluge::ui::scenes::context_menu;
using deluge::l10n::String;
using deluge::project::LaunchStyle;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::SceneId;

namespace {

constexpr uint8_t kSelectEncoder = 3;

struct ShellRig {
	uitest::FakeSurfaceSet fake{deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()};
	deluge::ui::shell::Shell shell{fake, deluge::ui::scenes::deluge_profile(), deluge::ui::scenes::scene_registry(),
	                               deluge::ui::shell::Services{}, deluge::ui::shell::ShellConfig{}};
	uint32_t at = 100;
	~ShellRig() {
		while (shell.stack().depth() > 0) {
			shell.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
	}
	void open(const MenuContext& ctx, cm::DescriptorId id) {
		cm::context_menu_scene().open(ctx);
		shell.init(SceneId{cm::kContextMenuSceneKind, static_cast<uint16_t>(id)});
		step();
	}
	void step() {
		at += 50;
		shell.tick(at);
	}
	void tap(ButtonId b) {
		const auto [x, y] = ss::matrix_xy(b);
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, 255}, at);
		step();
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, 0}, at);
		step();
	}
	void turn(int32_t detents) {
		shell.on_board_event(
		    DelugeInputEvent{DELUGE_EVENT_ENCODER, kSelectEncoder, 0, static_cast<int16_t>(detents * 2)}, at);
		step();
	}
	[[nodiscard]] bool menu_up() {
		return shell.stack().depth() > 0 && shell.stack().input_top().kind() == cm::kContextMenuSceneKind;
	}
};

/// A menu over the root view: an undo step a legacy menu edit asks for under it is refused.
class MenuStub final : public UI {
public:
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& /*canvas*/) override {}
	UIType getUIType() override { return UIType::NONE; }
};

MenuContext clip_context(int32_t index) {
	MenuContext ctx{};
	ctx.ports = deluge::gui::shell_host::host_ports();
	ctx.model = &currentSong->project;
	ctx.addresses.clip = deluge::project::ClipAddress{.clip_id = currentSong->live.clips.session_clips[index]->id()};
	return ctx;
}

} // namespace

// clang-format off
describe context_menu_session("scenes/session the clip settings and launch style menus", $ {
	it("lists legacy's titles and options: Convert to Audio only for an instrument clip", _ {
		const cm::Descriptor& settings = cm::descriptor(cm::DescriptorId::ClipSettings);
		expect(static_cast<int>(settings.title)).to_equal(static_cast<int>(String::STRING_FOR_CLIP_SETTINGS));
		expect(settings.options.size()).to_equal(size_t{3});
		const cm::Descriptor& style = cm::descriptor(cm::DescriptorId::LaunchStyle);
		expect(static_cast<int>(style.title)).to_equal(static_cast<int>(String::STRING_FOR_CLIP_MODE));
		expect(static_cast<int>(style.options[1])).to_equal(static_cast<int>(String::STRING_FOR_FILL_LAUNCH));

		ss::Rig rig{ss::SongKind::EightClips};
		std::array<uint8_t, 8> out{};
		expect(settings.options_now(clip_context(0), out)).to_equal(size_t{3});
		expect(settings.options_now(clip_context(7), out)).to_equal(size_t{2});
		expect(static_cast<int>(out[0])).to_equal(1);
	});

	it("opens Clip Mode inside the window on the clip's style, follows the cursor, and BACK returns to Clip Settings", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		ShellRig r;
		r.open(clip_context(2), cm::DescriptorId::ClipSettings);
		r.turn(1);
		r.tap(ButtonId::SelectEnc);
		expect(r.menu_up()).to_equal(true);
		expect(static_cast<int>(cm::context_menu_scene().descriptor_id()))
		    .to_equal(static_cast<int>(cm::DescriptorId::LaunchStyle));
		r.turn(1);
		expect(static_cast<int>(currentSong->live.clips.session_clips[2]->launchStyle()))
		    .to_equal(static_cast<int>(LaunchStyle::FILL));
		r.turn(1);
		expect(static_cast<int>(currentSong->live.clips.session_clips[2]->launchStyle()))
		    .to_equal(static_cast<int>(LaunchStyle::ONCE));
		r.tap(ButtonId::Back);
		expect(r.menu_up()).to_equal(true);
		expect(static_cast<int>(cm::context_menu_scene().descriptor_id()))
		    .to_equal(static_cast<int>(cm::DescriptorId::ClipSettings));
		r.tap(ButtonId::Back);
		expect(r.menu_up()).to_equal(false);
	});

	it("makes a run of Clip Mode moves on one clip one undo step, back to the style it began with", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		ShellRig r;
		actionLogger.deleteAllLogs();
		const LaunchStyle before = currentSong->live.clips.session_clips[2]->launchStyle();
		r.open(clip_context(2), cm::DescriptorId::ClipSettings);
		r.turn(1);
		r.tap(ButtonId::SelectEnc);
		r.turn(1);
		r.turn(1);
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		expect(actionLogger.firstAction[BEFORE] != nullptr ? actionLogger.firstAction[BEFORE]->nextAction : nullptr)
		    .to_be_null();
		expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		expect(static_cast<int>(currentSong->live.clips.session_clips[2]->launchStyle()))
		    .to_equal(static_cast<int>(before));
		actionLogger.deleteAllLogs();
		r.tap(ButtonId::Back);
		r.tap(ButtonId::Back);
	});

	it("opens the step of a launch style set from its menu with a menu up, which a legacy menu edit's does not", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		changeRootUI(&sessionView);
		actionLogger.deleteAllLogs();
		MenuStub menu;
		expect(openUI(&menu)).to_equal(true);
		expect(actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED)).to_be_null();
		const deluge::project::ClipAddress address{.clip_id = currentSong->live.clips.session_clips[2]->id()};
		deluge::gui::shell_host::launch_actions().set_launch_style(address, LaunchStyle::FILL);
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		actionLogger.deleteAllLogs();
		changeRootUI(&sessionView); // the menu goes with the stack
	});

	it("hands the held status pad's release to the session view, which ends its hold", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		ShellRig r;
		// The status pad held on the session view, as SELECT with it held opens the menu.
		auto& session = deluge::ui::scenes::session::session_scene();
		setRootUILowLevel(&sessionView);
		(void)sessionView.opened();
		(void)sessionView.padAction(kDisplayWidth, 4, 64);
		(void)sessionView.timerCallback();
		expect(session.idle()).to_equal(false);
		r.open(clip_context(4), cm::DescriptorId::ClipSettings);
		r.shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_PAD, 16, 4, 0}, r.at);
		r.step();
		(void)sessionView.timerCallback();
		expect(session.idle()).to_equal(true);
		expect(r.menu_up()).to_equal(true);
		nullifyUIs();
		deluge::gui::ui::shellRuntime().shell().stack().reset();
	});

	it("converts an instrument clip to an audio clip and closes", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		ShellRig r;
		r.open(clip_context(5), cm::DescriptorId::ClipSettings);
		r.tap(ButtonId::SelectEnc);
		expect(ss::type_letter(*currentSong->live.clips.session_clips[5])).to_equal('a');
		expect(r.menu_up()).to_equal(false);
	});

	it("opens the rename scene on the clip for Clip Name, over the menu", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		ShellRig r;
		r.open(clip_context(3), cm::DescriptorId::ClipSettings);
		r.turn(2);
		r.tap(ButtonId::SelectEnc);
		expect(static_cast<int>(r.shell.stack().input_top().kind()))
		    .to_equal(static_cast<int>(deluge::ui::scenes::rename::kRenameSceneKind));
		expect(static_cast<int>(deluge::ui::scenes::rename::rename_scene().target_id()))
		    .to_equal(static_cast<int>(deluge::ui::scenes::rename::TargetId::Clip));
	});
});
// clang-format on

DELUGE_SPEC(context_menu_session_spec, context_menu_session)
