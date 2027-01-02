/// @file
/// @brief What the song save browser does to the card and the song through the board: a typed name is what gets saved,
///        a save's three endings, the folders it walks, the long press and the delete. The folder listings are a
///        fake lister's, the saver and the card actions are recorders: nothing reads or writes the card.

#include "support/browser_behaviour.h"

#include "support/fake_song_ports.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/song_save.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/save/save_scene.h"

#include "fakes.h"

#include <cstddef>
#include <cstdint>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.grid.keyboard;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace cm = deluge::ui::scenes::context_menu;
namespace sv = deluge::ui::scenes::save;
using deluge::ui::scenes::spec::BoardDriver;
using deluge::ui::shell::ButtonId;

/// @brief The save browser open on the song `SONG001` in a `SONGS` folder holding the files SONG001, SONG002 and
///        MY_SONG and the folder LIVE, on a shell over fake surfaces.
struct SaveRig : BoardDriver {
	deluge::ui::scenes::spec::FakeSongSave save;
	bind::test::FakeLister lister;
	bind::test::RecordingCardActions cards;

	~SaveRig() { unwind(); }
	explicit SaveRig(std::string name = "SONG001") {
		save.name = std::move(name);
		lister.answers["SONGS"] = songs();
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.lister = &lister;
		ctx.ports.song_save = &save;
		ctx.ports.card_actions = &cards;
		sv::save_scene().open(ctx);
		shell.init(deluge::ui::shell::SceneId{sv::kSaveSceneKind, std::to_underlying(sv::SaveTarget::Song)});
		run(100);
		drain_notices();
	}

	static std::vector<bind::test::FakeEntry> songs() {
		return {{.name = "SONG001.XML"},
		        {.name = "SONG002.XML"},
		        {.name = "MY_SONG.XML"},
		        {.name = "LIVE", .folder = true}};
	}
	/// @brief The browser's folder listing request lands with @p entries, and a few ticks pass.
	void land(const std::string& dir, const std::vector<bind::test::FakeEntry>& entries) {
		lister.land_entries(dir, entries);
		run(40);
	}
	/// @brief Select turns until the selection reads @p text (at most @p limit turns), so a file is chosen by name.
	void select(const std::string& text, int limit = 8) {
		for (int i = 0; i < limit && sv::save_scene().entered_text() != text; ++i) {
			turn(1);
		}
	}
	/// @brief The running save ends with its queued answer, and the browser notices.
	void finish_save() {
		save.land();
		run(40);
	}
	bool open() { return shell.stack().depth() > 0 && top_kind() == sv::kSaveSceneKind; }
	bool menu_is(cm::DescriptorId id) {
		return top_kind() == cm::kContextMenuSceneKind && cm::context_menu_scene().descriptor_id() == id;
	}
};

} // namespace

// clang-format off
describe save_behaviour("the song save browser, through the board", $ {
	it("saves the typed name, in the folder it is in, without overwriting or collecting media", _ {
		SaveRig r;
		// The offered name's own letters are walked over; a digit that differs replaces what follows
		// (origin/main:src/deluge/gui/ui/qwerty_ui.cpp padAction).
		r.type("SONG5");
		expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"SONG5"});
		r.press(ButtonId::SelectEnc);
		expect(r.save.requests.size()).to_equal(std::size_t{1});
		expect(r.save.requests[0].dir).to_equal(std::string{"SONGS"});
		expect(r.save.requests[0].name).to_equal(std::string{"SONG5"});
		expect(r.save.requests[0].may_overwrite).to_be_false();
		expect(r.save.requests[0].collect_media).to_be_false();
	});

	it("saves the file under the cursor when a turn has selected one", _ {
		SaveRig r;
		r.select("SONG002");
		expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"SONG002"});
		r.press(ButtonId::SelectEnc);
		expect(r.save.requests.size()).to_equal(std::size_t{1});
		expect(r.save.requests[0].name).to_equal(std::string{"SONG002"});
	});

	it("never saves over a folder: a name erased lands on the first entry, and saving there goes in", _ {
		SaveRig r;
		r.backspace();
		expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"LIVE"});
		r.press(ButtonId::SelectEnc);
		expect(r.save.requests.empty()).to_be_true();
		expect(r.lister.requested.back().step).to_equal(bind::ListingStep::INTO_FOLDER);
		r.land("SONGS/LIVE", {{.name = "SET1.XML"}});
		expect(r.open()).to_be_true();
	});

	it("saves on the keyboard's enter key as on the select button", _ {
		SaveRig r;
		const std::string offered{sv::save_scene().entered_text()};
		r.enter_key();
		expect(r.save.requests.size()).to_equal(std::size_t{1});
		expect(r.save.requests[0].name).to_equal(offered);
	});

	it("types at the cursor the horizontal encoder has walked to, dropping the text after it", _ {
		SaveRig r;
		r.scroll(4);
		r.type('5');
		expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"SONG5"});
	});

	it("appends at the end of the text, and a turn past either end moves nothing", _ {
		SaveRig r;
		r.scroll(-3); // already at the start
		r.scroll(40); // to the end, and past it
		r.type('9');
		expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"SONG001A9"});
	});

	it("erases a character on each backspace, and keeps erasing while the key is held", _ {
		{
			SaveRig r;
			r.type("Q5"); // no name starts with Q: the text stays as typed, selecting nothing
			r.backspace();
			expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"Q"});
		}
		SaveRig r;
		r.type("Q5555555"); // eight characters: more than the first delay's one erase and a slow repeat could reach
		const char bs = deluge::ui::widgets::grid::kTextKeyboardBackspace;
		r.key_down(bs);
		r.run(1500);
		r.key_up(bs);
		// Nothing left to erase: the empty text lands on the folder's first entry.
		expect(std::string{sv::save_scene().entered_text()}).to_equal(std::string{"LIVE"});
	});

	it("refuses every input while a save runs, then closes once it is saved", _ {
		SaveRig r;
		r.press(ButtonId::SelectEnc);
		expect(static_cast<int>(sv::save_scene().state())).to_equal(static_cast<int>(sv::SaveScene::State::Saving));
		const std::string text{sv::save_scene().entered_text()};
		r.turn(1);
		r.type('Q');
		r.press(ButtonId::Back);
		expect(std::string{sv::save_scene().entered_text()}).to_equal(text);
		expect(r.open()).to_be_true();
		expect(r.save.requests.size()).to_equal(std::size_t{1});
		r.finish_save();
		expect(r.shell.stack().depth()).to_equal(std::size_t{0});
		expect(sv::save_scene().is_open()).to_be_false();
	});

	it("asks before overwriting a taken name, and overwrites only when told to", _ {
		SaveRig r;
		r.save.answers = {bind::SaveOutcome{.result = bind::SaveResult::Exists}, bind::SaveOutcome{}};
		r.select("SONG002");
		r.press(ButtonId::SelectEnc);
		r.finish_save();
		expect(r.menu_is(cm::DescriptorId::OverwriteFile)).to_be_true();
		expect(r.save.requests.size()).to_equal(std::size_t{1});
		r.press(ButtonId::SelectEnc); // OK
		expect(r.save.requests.size()).to_equal(std::size_t{2});
		expect(r.save.requests[1].name).to_equal(std::string{"SONG002"});
		expect(r.save.requests[1].may_overwrite).to_be_true();
		r.finish_save();
		expect(r.shell.stack().depth()).to_equal(std::size_t{0}, "the menu and the browser close");
	});

	it("saves nothing more when the overwrite is called off, and stays on the browser", _ {
		SaveRig r;
		r.save.answers = {bind::SaveOutcome{.result = bind::SaveResult::Exists}};
		r.select("SONG002");
		r.press(ButtonId::SelectEnc);
		r.finish_save();
		expect(r.menu_is(cm::DescriptorId::OverwriteFile)).to_be_true();
		r.press(ButtonId::Back);
		expect(r.open()).to_be_true();
		expect(r.save.requests.size()).to_equal(std::size_t{1});
		expect(static_cast<int>(sv::save_scene().state())).to_equal(static_cast<int>(sv::SaveScene::State::Browsing));
	});

	it("stays open and takes another try when a save fails", _ {
		SaveRig r;
		r.save.answers = {bind::SaveOutcome{.result = bind::SaveResult::Failed, .error = 12}, bind::SaveOutcome{}};
		r.press(ButtonId::SelectEnc);
		r.finish_save();
		expect(r.open()).to_be_true();
		expect(static_cast<int>(sv::save_scene().state())).to_equal(static_cast<int>(sv::SaveScene::State::Browsing));
		r.press(ButtonId::SelectEnc);
		expect(r.save.requests.size()).to_equal(std::size_t{2});
		r.finish_save();
		expect(r.shell.stack().depth()).to_equal(std::size_t{0});
	});

	it("saves on a short press of select and opens the options on a long one, saving nothing", _ {
		{
			SaveRig r;
			r.hold_for(ButtonId::SelectEnc, 100);
			expect(r.save.requests.size()).to_equal(std::size_t{1});
		}
		SaveRig r;
		r.hold_for(ButtonId::SelectEnc, 700);
		expect(r.save.requests.empty()).to_be_true("the release after a long press saves nothing");
		expect(r.menu_is(cm::DescriptorId::SaveOptions)).to_be_true();
		r.press(ButtonId::Back);
		expect(r.open()).to_be_true();
		expect(r.save.requests.empty()).to_be_true();
	});

	it("offers a file for deletion on Shift+SAVE, and the card is asked only once it is confirmed", _ {
		SaveRig r;
		r.select("SONG002");
		r.button(ButtonId::Shift, true);
		r.press(ButtonId::Save);
		r.button(ButtonId::Shift, false);
		expect(r.menu_is(cm::DescriptorId::DeleteFile)).to_be_true();
		expect(r.cards.removed.empty()).to_be_true();
		r.press(ButtonId::Back);
		expect(r.cards.removed.empty()).to_be_true();
		r.button(ButtonId::Shift, true);
		r.press(ButtonId::Save);
		r.button(ButtonId::Shift, false);
		r.press(ButtonId::SelectEnc);
		expect(r.cards.removed.size()).to_equal(std::size_t{1});
		expect(r.cards.removed[0]).to_equal(std::string{"SONGS/SONG002.XML"});
	});

	it("goes into a folder on select, lists it, and out again on back, keeping the browser open", _ {
		SaveRig r;
		r.select("LIVE");
		r.press(ButtonId::SelectEnc);
		expect(r.lister.requested.back().step).to_equal(bind::ListingStep::INTO_FOLDER);
		expect(r.lister.requested.back().path).to_equal(std::string{"LIVE"});
		expect(r.save.requests.empty()).to_be_true("entering a folder saves nothing");
		r.land("SONGS/LIVE", {{.name = "SET1.XML"}});
		expect(std::string{sv::save_scene().current_dir()}).to_equal(std::string{"SONGS/LIVE"});
		r.press(ButtonId::Back);
		expect(r.lister.requested.back().step).to_equal(bind::ListingStep::UP_LEVEL);
		r.land("SONGS", SaveRig::songs());
	});
});
// clang-format on

DELUGE_SPEC(save_behaviour_spec, save_behaviour)
