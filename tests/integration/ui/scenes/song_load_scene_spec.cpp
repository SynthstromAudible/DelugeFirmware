/// @file
/// @brief The song browser's arms the song-browser differential does not reach: what it refuses while a song stages,
///        that it waits for the loader once the load has begun, and BACK dropping a load still staging. On
///        `tests/fixtures/card-song-browsers.card`, through the app's own catalogue.

#include "base/error.h"
#include "base/notify/dirty_set.h"
#include "libdeluge/control_surface.h"
#include "support/board_buttons.h"
#include "support/fake_song_ports.h"
#include "support/mocks/fake_surfaces.h"
#include "support/popup_capture.h"

#include "ports/lister.h"
#include "ui/scenes/bind/ports/card_actions.h"
#include "ui/scenes/bind/ports/favourites.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/song_load.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/song_load/song_load_scene.h"

#include "fakes.h"
#include <cstddef>
#include <cstdint>
#include <string>

#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/song_load.h"
#include "ui/scenes/menu/context.h"
#include <optional>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.l10n.id;
import deluge.ui.shell.input_lowering;
import deluge.ui.shell.profile;
import deluge.ui.shell.profiles.deluge;
import deluge.ui.shell.router;
import deluge.ui.shell.scene;
import deluge.ui.shell.shell;

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace sl = deluge::ui::scenes::song_load;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::UiEvent;

/// @brief The song browser opened over fakes on a shell over the fake surfaces, past its opening slide.
struct Opened {
	/// A lister the next fixture binds in place of the host's, which lands at once: one that holds the opening listing
	/// out. Reset by each fixture.
	inline static deluge::ui::scenes::bind::Lister* held_lister = nullptr;
	deluge::ui::scenes::spec::FakeSongLoad load;
	deluge::ui::scenes::spec::FakeSongPreview preview;
	deluge::ui::scenes::spec::FakeSongSave song;
	deluge::ui::scenes::bind::test::RecordingCardActions cards;
	deluge::ui::shell::SceneRegistry reg = deluge::ui::scenes::scene_registry();
	uitest::FakeSurfaceSet fake{deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()};
	deluge::ui::shell::Shell shell{fake, deluge::ui::scenes::deluge_profile(), reg, deluge::ui::shell::Services{},
	                               deluge::ui::shell::ShellConfig{}};
	uint32_t now = 1000;
	explicit Opened(deluge::ui::scenes::bind::Favourites* favourites = nullptr) {
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.favourites = favourites;
		ctx.ports.lister = held_lister != nullptr ? held_lister : &deluge::ports::lister();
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
	/// @brief A pad pressed and let go, the shell ticking between.
	void tap(uint8_t x, uint8_t y) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_PAD, x, y, 64}, now);
		run(20);
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_PAD, x, y, 0}, now);
		run(20);
	}
	void turn(int16_t detents) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_ENCODER, 3, 0, static_cast<int16_t>(detents * 2)}, now);
		run(20);
	}
};

/// @brief Shift+SAVE delivered to @p scene directly, so the popup it asks for can be read off its result.
template <class SceneT>
deluge::ui::shell::Result shift_save(SceneT& scene) {
	const deluge::ui::shell::InputLowering lowering{deluge::ui::scenes::deluge_profile(), {}};
	const deluge::ui::shell::UiContext ctx{
	    lowering.held(),    lowering.held_pads(),   true, false, 0, lowering.profile(),
	    lowering.presses(), lowering.hold_time_ms()};
	return scene.handle(deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Button,
	                                               .on = true,
	                                               .button = deluge::ui::shell::ButtonId::Save},
	                    ctx);
}

/// @return The popup string @p r asks the shell to show, or -1.
int popup_of(const deluge::ui::shell::Result& r) {
	for (const deluge::ui::shell::Action& a : r.actions) {
		if (a.kind == deluge::ui::shell::Action::Kind::Popup) {
			return a.popup_string;
		}
	}
	return -1;
}

} // namespace

// clang-format off
describe song_load_scene("the song browser", $ {
	it("shows the screen beneath until its folder lands, then appears whole", _ {
		deluge::ui::scenes::bind::test::FakeLister held;
		Opened::held_lister = &held;
		Opened o;
		Opened::held_lister = nullptr;
		expect(sl::song_load_scene().oled_transparent(deluge::ui::shell::SurfaceRole::Main)).to_be_true();
		expect(sl::song_load_scene().greyout_mask().cols).to_equal(uint32_t{0});
		held.land("SONGS", {{"SONG000.XML", false}});
		(void)sl::song_load_scene().after_render();
		expect(sl::song_load_scene().oled_transparent(deluge::ui::shell::SurfaceRole::Main)).to_be_false();
	});

	it("defers input while its folder lists, and takes it once the folder lands", _ {
		deluge::ui::scenes::bind::test::FakeLister held;
		Opened::held_lister = &held;
		Opened o;
		Opened::held_lister = nullptr;
		expect(sl::song_load_scene().defers_input()).to_be_true();
		held.land("SONGS", {{"SONG000.XML", false}});
		(void)sl::song_load_scene().after_render();
		expect(sl::song_load_scene().defers_input()).to_be_false();
	});

	it("draws a bank applied under it afresh, its current favourite flashing from then", _ {
		deluge::ui::scenes::bind::test::FakeFavourites fake;
		fake.slots[4] = 2;
		fake.current = 4;
		Opened o{&fake};
		o.tap(9, 7); // a main pad with the keys hidden brings the keys and the favourites row up
		const size_t from = o.fake.flashes_sent.size();
		o.run(200);
		// The bank the card just loaded replaces what the row drew: the row flashes from the draw that follows.
		deluge::base::notify::raise(deluge::base::notify::Dirty::FavouritesBank);
		o.run(100);
		const size_t before = o.fake.flashes_sent.size();
		o.run(350);
		expect(o.fake.flashes_sent.size() - before).to_equal(size_t(0)); // the period the draw began has none to flash
		o.run(300);
		expect(o.fake.flashes_sent.size() - from).to_equal(size_t(1));
	});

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

	it("puts BACK and LOAD out while the song stages", _ {
		Opened o;
		o.press(ButtonId::SelectEnc);
		// A whole blink period or more, so a blink would show lit at some tick.
		bool lit = false;
		for (int i = 0; i < 60; i++) {
			o.run(10);
			lit = lit || o.fake.leds().desired_on[static_cast<size_t>(ButtonId::Back)];
			lit = lit || o.fake.leds().desired_on[static_cast<size_t>(ButtonId::Load)];
		}
		expect(lit).to_be_false();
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
		sl::song_load_scene().file_delete_done(o.cards.removed[0], deluge::ui::scenes::bind::FileDeleteOutcome::Removed);
		expect(std::string{sl::song_load_scene().entered_text()}).to_equal(std::string{"SONG002"});
	});

	it("moved onto a folder, slides the pads out and then waits on nothing", _ {
		Opened o;
		for (int i = 0; i < 5 && sl::song_load_scene().entered_text() != "LIVE"; ++i) {
			o.turn(-1);
		}
		expect(std::string{sl::song_load_scene().entered_text()}).to_equal(std::string{"LIVE"});
		o.run(500);
		expect(sl::song_load_scene().sliding()).to_be_false();
		expect(sl::song_load_scene().next_timer().has_value()).to_be_false();
	});

	it("shows the error a preview's read ran into", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		Opened o;
		o.preview.answer = std::unexpected(static_cast<int16_t>(deluge::Error::FILE_NOT_FOUND));
		o.run(100);
		expect(popups.last(deluge::ui::scenes::spec::PopupEvent::Kind::ERROR_CODE)).to_have_value();
	});

	it("goes into a folder and back out with the preview drawn in place, not slid", _ {
		Opened o;
		for (int i = 0; i < 5 && sl::song_load_scene().entered_text() != "LIVE"; ++i) {
			o.turn(-1);
		}
		o.run(500);
		o.press(ButtonId::SelectEnc);
		expect(std::string{sl::song_load_scene().current_dir()}).to_equal(std::string{"SONGS/LIVE"});
		expect(sl::song_load_scene().sliding()).to_be_false();
		o.press(ButtonId::Back);
		expect(std::string{sl::song_load_scene().current_dir()}).to_equal(std::string{"SONGS"});
		expect(sl::song_load_scene().sliding()).to_be_false();
	});

	it("refuses Shift+SAVE on a folder with a popup, and offers nothing for deletion", _ {
		Opened o;
		for (int i = 0; i < 5 && sl::song_load_scene().entered_text() != "LIVE"; ++i) {
			o.turn(-1);
		}
		expect(std::string{sl::song_load_scene().entered_text()}).to_equal(std::string{"LIVE"});
		o.run(500); // past the move's slide, which takes no buttons
		const deluge::ui::shell::Result r = shift_save(sl::song_load_scene());
		expect(popup_of(r)).to_equal(static_cast<int>(deluge::ui::l10n::TextId::FoldersCannotBeDeletedOnTheDeluge));
		expect(o.cards.removed.empty()).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(song_load_scene_spec, song_load_scene)
