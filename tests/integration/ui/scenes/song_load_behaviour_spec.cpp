/// @file
/// @brief What the song load browser does to the loader, the preview reader and the card through the board: which
///        file a load begins on, what it refuses, how it walks folders and leaves, what typing selects, and how a
///        failed stage returns to browsing. The listings are a fake lister's; nothing reads or writes the card.

#include "libdeluge/control_surface.h"
#include "support/browser_behaviour.h"
#include "support/fake_song_ports.h"
#include "support/popup_capture.h"

#include "base/error.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/song_load.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/song_load/song_load_scene.h"

#include "fakes.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace cm = deluge::ui::scenes::context_menu;
namespace sl = deluge::ui::scenes::song_load;
using deluge::ui::scenes::spec::BoardDriver;
using deluge::ui::shell::ButtonId;

/// @brief The song browser open on `SONG001` in a `SONGS` folder holding the files SONG001, SONG002 and MY_SONG and
///        the folder LIVE, past its opening slide.
struct LoadRig : BoardDriver {
	deluge::ui::scenes::spec::FakeSongLoad load;
	deluge::ui::scenes::spec::FakeSongPreview preview;
	deluge::ui::scenes::spec::FakeSongSave song;
	bind::test::FakeLister lister;
	bind::test::RecordingCardActions cards;

	~LoadRig() { unwind(); }
	LoadRig() {
		lister.answers["SONGS"] = songs();
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.lister = &lister;
		ctx.ports.song_load = &load;
		ctx.ports.song_preview = &preview;
		ctx.ports.song_save = &song;
		ctx.ports.card_actions = &cards;
		sl::song_load_scene().open(ctx);
		shell.init(deluge::ui::shell::SceneId{sl::kSongLoadSceneKind, 0});
		run(500);
		drain_notices();
	}

	static std::vector<bind::test::FakeEntry> songs() {
		return {{.name = "SONG001.XML"},
		        {.name = "SONG002.XML"},
		        {.name = "MY_SONG.XML"},
		        {.name = "LIVE", .folder = true}};
	}
	void land(const std::string& dir, const std::vector<bind::test::FakeEntry>& entries) {
		lister.land_entries(dir, entries);
		run(500);
	}
	/// @brief Select turns until the selection reads @p text, so an entry is chosen by name.
	void select(const std::string& text, int limit = 8) {
		for (int i = 0; i < limit && sl::song_load_scene().entered_text() != text; ++i) {
			turn(1);
			run(500);
		}
	}
	bool open() { return shell.stack().depth() > 0 && top_kind() == sl::kSongLoadSceneKind; }
};

} // namespace

// clang-format off
describe song_load_behaviour("the song load browser, through the board", $ {
	it("opens on the song's own file, and begins a load of exactly that path on select", _ {
		LoadRig r;
		expect(std::string{sl::song_load_scene().entered_text()}).to_equal(std::string{"SONG001"});
		r.press(ButtonId::SelectEnc);
		expect(r.load.begun.size()).to_equal(std::size_t{1});
		expect(r.load.begun[0]).to_equal(std::string{"SONGS/SONG001.XML"});
	});

	it("begins the load of the file a turn has moved to, on LOAD as on select", _ {
		LoadRig r;
		r.select("SONG002");
		r.press(ButtonId::Load);
		expect(r.load.begun.size()).to_equal(std::size_t{1});
		expect(r.load.begun[0]).to_equal(std::string{"SONGS/SONG002.XML"});
	});

	it("stays browsing when the loader refuses to begin", _ {
		LoadRig r;
		r.load.refuse = true;
		r.press(ButtonId::SelectEnc);
		expect(r.load.begun.empty()).to_be_true();
		expect(static_cast<int>(sl::song_load_scene().state())).to_equal(static_cast<int>(sl::SongLoadScene::State::Browsing));
		r.turn(1); // and still takes input
		expect(std::string{sl::song_load_scene().entered_text()}).not_().to_equal(std::string{"SONG001"});
	});

	it("goes back to browsing when the song stays unloaded after staging, and may be loaded again", _ {
		LoadRig r;
		r.press(ButtonId::SelectEnc);
		expect(static_cast<int>(sl::song_load_scene().state())).to_equal(static_cast<int>(sl::SongLoadScene::State::Staging));
		r.load.now = bind::LoadState::Idle;
		r.load.stage_failure = static_cast<int16_t>(deluge::Error::FILE_CORRUPTED);
		r.run(100);
		expect(static_cast<int>(sl::song_load_scene().state())).to_equal(static_cast<int>(sl::SongLoadScene::State::Browsing));
		expect(r.open()).to_be_true();
		r.press(ButtonId::SelectEnc);
		expect(r.load.begun.size()).to_equal(std::size_t{2});
	});

	it("begins nothing and says the file is missing when the folder holds no entry to select", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		LoadRig r;
		r.select("LIVE");
		r.press(ButtonId::SelectEnc);
		r.land("SONGS/LIVE", {});
		r.press(ButtonId::SelectEnc);
		expect(r.load.begun.empty()).to_be_true();
		expect(popups.last(deluge::ui::scenes::spec::PopupEvent::Kind::ERROR_CODE)).to_have_value();
		expect(r.open()).to_be_true();
	});

	it("goes into a folder on select without loading, and out on back, to the folder it left", _ {
		LoadRig r;
		r.select("LIVE");
		r.press(ButtonId::SelectEnc);
		expect(r.lister.requested.back().step).to_equal(bind::ListingStep::INTO_FOLDER);
		r.land("SONGS/LIVE", {{.name = "SET1.XML"}});
		expect(std::string{sl::song_load_scene().current_dir()}).to_equal(std::string{"SONGS/LIVE"});
		expect(r.load.begun.empty()).to_be_true();
		r.press(ButtonId::Back);
		expect(r.lister.requested.back().step).to_equal(bind::ListingStep::UP_LEVEL);
		r.land("SONGS", LoadRig::songs());
		expect(std::string{sl::song_load_scene().current_dir()}).to_equal(std::string{"SONGS"});
		expect(r.open()).to_be_true();
	});

	it("leaves on back at the top folder and when the vertical encoder turns down, but not up", _ {
		{
			LoadRig r;
			r.turn(0);
			r.shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_ENCODER, 0, 0, 2}, r.now); // vertical, up
			r.run(500);
			expect(r.open()).to_be_true();
			r.press(ButtonId::Back);
			r.run(800);
			expect(r.shell.stack().depth()).to_equal(std::size_t{0});
		}
		{
			LoadRig r;
			r.shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_ENCODER, 0, 0, -2}, r.now); // vertical, down
			r.run(800);
			expect(r.shell.stack().depth()).to_equal(std::size_t{0});
		}
	});

	it("closes when its folder cannot be listed", _ {
		LoadRig r;
		r.lister.requested.clear();
		r.select("LIVE");
		r.press(ButtonId::SelectEnc);
		r.lister.fail(static_cast<int16_t>(deluge::Error::SD_CARD));
		r.run(800);
		expect(r.open()).to_be_false();
	});

	it("asks the preview reader for the selected song, and for nothing on a folder", _ {
		LoadRig r;
		r.preview.requested.clear();
		r.select("SONG002");
		expect(r.preview.requested.back()).to_equal(std::string{"SONGS/SONG002.XML"});
		r.select("LIVE");
		expect(r.preview.requested.back()).to_equal(std::string{});
	});

	it("drops the preview still being read when a load begins", _ {
		LoadRig r;
		r.preview.requested.clear();
		r.press(ButtonId::SelectEnc);
		expect(r.preview.requested.size()).to_equal(std::size_t{1});
		expect(r.preview.requested.back()).to_equal(std::string{});
	});

	it("selects the first song a typed prefix starts, and leaves the selection when none does", _ {
		LoadRig r;
		r.type('Q'); // the first press brings the keys up
		r.type('M');
		expect(std::string{sl::song_load_scene().entered_text()}).to_equal(std::string{"MY_SONG"});
		r.type('Q');
		expect(std::string{sl::song_load_scene().entered_text()}).to_equal(std::string{"MY_SONG"});
		r.backspace();
		expect(sl::song_load_scene().entered_text().size()).to_be_less_than(std::size_t{7});
	});

	it("deletes a file only once the card is asked, and drops it from the list after", _ {
		LoadRig r;
		r.select("SONG002");
		r.button(ButtonId::Shift, true);
		r.press(ButtonId::Save);
		r.button(ButtonId::Shift, false);
		expect(static_cast<int>(r.top_kind())).to_equal(static_cast<int>(cm::kContextMenuSceneKind));
		expect(r.cards.removed.empty()).to_be_true("the menu only offers it");
		r.press(ButtonId::Back);
		expect(r.cards.removed.empty()).to_be_true("backing out deletes nothing");
		expect(r.open()).to_be_true();
		r.button(ButtonId::Shift, true);
		r.press(ButtonId::Save);
		r.button(ButtonId::Shift, false);
		r.press(ButtonId::SelectEnc);
		expect(r.cards.removed.size()).to_equal(std::size_t{1});
		expect(r.cards.removed[0]).to_equal(std::string{"SONGS/SONG002.XML"});
	});
});
// clang-format on

DELUGE_SPEC(song_load_behaviour_spec, song_load_behaviour)
