/// @file
/// @brief The song browser's arms the song-browser differential does not reach: what it refuses while a song stages,
///        that it waits for the loader once the load has begun, and BACK dropping a load still staging. On
///        `tests/fixtures/card-song-browsers.card`, through the app's own catalogue.

#include "support/board_buttons.h"
#include "support/fake_song_ports.h"
#include "support/mocks/fake_surfaces.h"

#include "gui/ui/shell_host/shell_host.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/song_load/song_load_scene.h"
#include "ui/shell/shell.h"

#include "cppspec.hpp"
#include "fakes.h"

#include <cstdint>
#include <string>

#include "support/spec_main.h"

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace sl = deluge::ui::scenes::song_load;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::UiEvent;

/// @brief The song browser opened over fakes on a shell over the fake surfaces, past its opening slide.
struct Opened {
	deluge::ui::scenes::spec::FakeSongLoad load;
	deluge::ui::scenes::spec::FakeSongPreview preview;
	deluge::ui::scenes::spec::FakeSongSave song;
	deluge::ui::scenes::bind::test::RecordingCardActions cards;
	deluge::ui::shell::SceneRegistry reg = deluge::ui::scenes::scene_registry();
	uitest::FakeSurfaceSet fake{deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()};
	deluge::ui::shell::Shell shell{fake, deluge::ui::scenes::deluge_profile(), reg, deluge::ui::shell::Services{},
	                               deluge::ui::shell::ShellConfig{}};
	uint32_t now = 1000;
	Opened() {
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.catalogue = &deluge::gui::shell_host::catalogue();
		ctx.ports.song_load = &load;
		ctx.ports.song_preview = &preview;
		ctx.ports.song_save = &song;
		ctx.ports.card_actions = &cards;
		sl::song_load_scene().open(ctx);
		shell.init(deluge::ui::shell::SceneId{sl::kSongLoadSceneKind, 0});
		run(400);
	}
	~Opened() {
		while (shell.stack().depth() > 0) {
			shell.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
	}
	Opened(const Opened&) = delete;
	Opened& operator=(const Opened&) = delete;

	/// @brief Tick for @p ms, as the shell's own loop would.
	void run(uint32_t ms) {
		for (uint32_t t = 0; t < ms; t += 10) {
			shell.tick(now += 10);
		}
	}
	void press(ButtonId b) {
		const auto [x, y] = deluge::ui::scenes::spec::board_xy(b);
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, 255}, now);
		run(20);
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, 0}, now);
		run(20);
	}
	void hold(ButtonId b, bool on) {
		const auto [x, y] = deluge::ui::scenes::spec::board_xy(b);
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(on ? 255 : 0)}, now);
		run(20);
	}
	void turn(int16_t detents) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_ENCODER, 3, 0, static_cast<int16_t>(detents * 2)}, now);
		run(20);
	}
};

} // namespace

// clang-format off
describe song_load_scene("the song browser", $ {
	it("begins the load on Select's press, and takes nothing but BACK while the song stages", _ {
		Opened o;
		// The opening slide over: browsing.
		expect(static_cast<int>(sl::song_load_scene().state())).to_equal(static_cast<int>(sl::SongLoadScene::State::Browsing));
		expect(std::string{sl::song_load_scene().entered_text()}).to_equal(std::string{"SONG001"});
		o.press(ButtonId::SelectEnc);
		expect(o.load.begun.size()).to_equal(std::size_t{1});
		if (!o.load.begun.empty()) {
			expect(o.load.begun[0]).to_equal(std::string{"SONGS/SONG001.XML"});
		}
		expect(static_cast<int>(sl::song_load_scene().state())).to_equal(static_cast<int>(sl::SongLoadScene::State::Staging));
		o.turn(1);
		expect(std::string{sl::song_load_scene().entered_text()}).to_equal(std::string{"SONG001"});
		o.press(ButtonId::Load);
		expect(o.load.begun.size()).to_equal(std::size_t{1});
		o.press(ButtonId::Back);
		expect(o.load.cancels).to_equal(1);
		o.run(20);
		expect(static_cast<int>(sl::song_load_scene().state())).to_equal(static_cast<int>(sl::SongLoadScene::State::Browsing));
	});

	it("waits once the loader has begun: the load takes the UIs down", _ {
		Opened o;
		o.press(ButtonId::SelectEnc);
		o.load.now = bind::LoadState::Begun;
		o.run(20);
		expect(static_cast<int>(sl::song_load_scene().state())).to_equal(static_cast<int>(sl::SongLoadScene::State::Staging));
		o.press(ButtonId::Back);
		expect(o.load.cancels).to_equal(1); // asked, and the loader refuses past the stage
	});

	it("offers the selected song for deletion on Shift+SAVE, and drops it from the list once the card has", _ {
		Opened o;
		o.hold(ButtonId::Shift, true);
		o.press(ButtonId::Save);
		o.hold(ButtonId::Shift, false);
		expect(static_cast<int>(o.shell.stack().input_top().kind()))
		    .to_equal(static_cast<int>(deluge::ui::scenes::context_menu::kContextMenuSceneKind));
		sl::song_load_scene().delete_selected();
		expect(o.cards.removed.size()).to_equal(std::size_t{1});
		if (o.cards.removed.empty()) {
			return;
		}
		expect(o.cards.removed[0]).to_equal(std::string{"SONGS/SONG001.XML"});
		sl::song_load_scene().file_deleted(o.cards.removed[0]);
		expect(std::string{sl::song_load_scene().entered_text()}).to_equal(std::string{"SONG002"});
	});
});
// clang-format on

DELUGE_SPEC(song_load_scene_spec, song_load_scene)
