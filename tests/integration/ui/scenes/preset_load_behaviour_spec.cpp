/// @file
/// @brief What the preset load browser asks of the loader and the card through the board: what typing and turning
///        load, what a keep commits, how folders and BACK walk, the long press and its CLONE, the delete, and a type
///        switch whose folder cannot be listed. The listings are a fake lister's, the loader a recorder.

#include "support/browser_behaviour.h"

#include "definitions_cxx.hpp"
#include "support/fake_song_ports.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/preset_load.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/preset_load/preset_load_scene.h"

#include "fakes.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.grid.keyboard;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace cm = deluge::ui::scenes::context_menu;
namespace pl = deluge::ui::scenes::preset_load;
using deluge::ui::scenes::spec::BoardDriver;
using deluge::ui::scenes::spec::FakePresetLoad;
using deluge::ui::shell::ButtonId;

/// @brief The synth load browser open on a `SYNTHS` folder holding the presets BASS, LEAD, SYNT000 and SYNT001 and the
///        folder OLD, landed on SYNT000.
struct PresetRig : BoardDriver {
	FakePresetLoad load;
	bind::test::FakeLister lister;
	bind::test::RecordingCardActions cards;

	PresetRig() {
		lister.answers["SYNTHS"] = presets();
		load.opens = {.dir = "SYNTHS", .search_name = "SYNT000.XML"};
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.lister = &lister;
		ctx.ports.preset_load = &load;
		ctx.ports.card_actions = &cards;
		pl::preset_load_scene().open(ctx);
		shell.init(deluge::ui::shell::SceneId{pl::kPresetLoadSceneKind, 0});
		run(300);
		drain_notices();
	}
	~PresetRig() { unwind(); }

	static std::vector<bind::test::FakeEntry> presets() {
		return {{.name = "BASS.XML"},
		        {.name = "LEAD.XML"},
		        {.name = "SYNT000.XML"},
		        {.name = "SYNT001.XML"},
		        {.name = "OLD", .folder = true}};
	}
	void land(const std::string& dir, const std::vector<bind::test::FakeEntry>& entries) {
		lister.land_entries(dir, entries);
		run(300);
	}
	/// @brief Select turns until the selection reads @p text.
	void select(const std::string& text, int limit = 8) {
		for (int i = 0; i < limit && pl::preset_load_scene().entered_text() != text; ++i) {
			turn(1);
		}
	}
	bool open() { return shell.stack().depth() > 0 && top_kind() == pl::kPresetLoadSceneKind; }
	/// @return How many of the loader's calls start with @p prefix.
	std::size_t calls_of(const std::string& prefix) const {
		return static_cast<std::size_t>(
		    std::ranges::count_if(load.calls, [&](const std::string& c) { return c.starts_with(prefix); }));
	}
};

} // namespace

// clang-format off
describe preset_load_behaviour("the preset load browser, through the board", $ {
	it("loads the entry a typed name lands on, and the one a turn lands on", _ {
		PresetRig r;
		r.type('L');
		expect(std::string{pl::preset_load_scene().entered_text()}).to_equal(std::string{"LEAD"});
		expect(r.load.calls.back()).to_equal(std::string{"load(LEAD)"});
		r.turn(1);
		r.turn(1);
		expect(std::string{pl::preset_load_scene().entered_text()}).to_equal(std::string{"SYNT000"});
		expect(r.load.calls.back()).to_equal(std::string{"load(SYNT000)"});
	});

	it("commits the selected preset, from the folder it is in, on a click of select", _ {
		PresetRig r;
		r.select("LEAD");
		r.press(ButtonId::SelectEnc);
		expect(r.load.calls.back()).to_equal(std::string{"commit(LEAD)"});
		expect(r.load.targets.back().dir).to_equal(std::string{"SYNTHS"});
		expect(r.load.targets.back().entry.has_value()).to_be_true();
	});

	it("keeps the browser up while a commit runs, then closes it once the commit lands", _ {
		PresetRig r;
		r.press(ButtonId::SelectEnc);
		expect(r.open()).to_be_true();
		r.load.land();
		r.run(100);
		expect(r.shell.stack().depth()).to_equal(std::size_t{0});
	});

	it("goes into a folder on select without committing, and BACK drops its load, then goes up", _ {
		PresetRig r;
		r.select("OLD");
		r.press(ButtonId::SelectEnc);
		expect(r.lister.requested.back().step).to_equal(bind::ListingStep::INTO_FOLDER);
		expect(r.calls_of("commit")).to_equal(std::size_t{0});
		r.land("SYNTHS/OLD", {{.name = "OLD1.XML"}});
		expect(std::string{pl::preset_load_scene().current_dir()}).to_equal(std::string{"SYNTHS/OLD"});
		r.load.running.reset();
		r.press(ButtonId::Back);
		expect(r.lister.requested.back().step).to_equal(bind::ListingStep::UP_LEVEL);
		r.land("SYNTHS", PresetRig::presets());
		expect(std::string{pl::preset_load_scene().current_dir()}).to_equal(std::string{"SYNTHS"});
		expect(r.open()).to_be_true();
		expect(r.calls_of("revert")).to_equal(std::size_t{0});
	});

	it("puts back what was there and closes when BACK leaves from the top folder", _ {
		PresetRig r;
		r.load.running.reset();
		r.press(ButtonId::Back);
		expect(r.calls_of("revert")).to_equal(std::size_t{1});
		expect(r.shell.stack().depth()).to_equal(std::size_t{0});
	});

	it("opens LOAD PRESET on a long press of a preset, and loads a clone of it on CLONE", _ {
		PresetRig r;
		r.select("LEAD");
		r.hold_for(ButtonId::SelectEnc, 600);
		expect(static_cast<int>(r.top_kind())).to_equal(static_cast<int>(cm::kContextMenuSceneKind));
		expect(r.calls_of("commit")).to_equal(std::size_t{0}, "a long press commits nothing");
		r.press(ButtonId::SelectEnc);
		expect(r.load.calls.back()).to_equal(std::string{"clone(LEAD)"});
	});

	it("loads neither a copy nor a commit when the long press's menu is backed out of", _ {
		PresetRig r;
		r.select("LEAD");
		r.hold_for(ButtonId::SelectEnc, 600);
		r.press(ButtonId::Back);
		expect(r.open()).to_be_true();
		expect(r.calls_of("clone")).to_equal(std::size_t{0});
		expect(r.calls_of("commit")).to_equal(std::size_t{0});
	});

	it("offers no menu for a long press on a folder", _ {
		PresetRig r;
		r.select("OLD");
		r.hold_for(ButtonId::SelectEnc, 600);
		expect(r.open()).to_be_true();
		expect(r.calls_of("clone")).to_equal(std::size_t{0});
	});

	it("offers a preset's file for deletion on Shift+SAVE, and deletes it only when confirmed", _ {
		PresetRig r;
		r.select("LEAD");
		r.button(ButtonId::Shift, true);
		r.press(ButtonId::Save);
		r.button(ButtonId::Shift, false);
		expect(static_cast<int>(r.top_kind())).to_equal(static_cast<int>(cm::kContextMenuSceneKind));
		expect(r.cards.removed.empty()).to_be_true();
		r.press(ButtonId::Back);
		expect(r.cards.removed.empty()).to_be_true();
		r.button(ButtonId::Shift, true);
		r.press(ButtonId::Save);
		r.button(ButtonId::Shift, false);
		r.press(ButtonId::SelectEnc);
		expect(r.cards.removed.size()).to_equal(std::size_t{1});
		expect(r.cards.removed[0]).to_equal(std::string{"SYNTHS/LEAD.XML"});
	});

	it("refuses to delete a folder, offering no menu", _ {
		PresetRig r;
		r.select("OLD");
		r.button(ButtonId::Shift, true);
		r.press(ButtonId::Save);
		r.button(ButtonId::Shift, false);
		expect(r.open()).to_be_true();
		expect(r.cards.removed.empty()).to_be_true();
	});

	it("takes no type key while its folder lists", _ {
		PresetRig r;
		r.lister.polls_before_landing = 1000;
		r.land("SYNTHS", PresetRig::presets());
		r.lister.requested.clear();
		r.select("OLD");
		r.press(ButtonId::SelectEnc); // lists OLD, which stays out
		const std::size_t types = r.calls_of("type");
		r.press(ButtonId::Kit);
		expect(r.calls_of("type")).to_equal(types);
	});

	it("comes back to the previous type, listed again, when the new type's folder cannot be listed", _ {
		PresetRig r;
		r.load.opens = {.dir = "KITS"};
		r.press(ButtonId::Kit);
		expect(static_cast<int>(pl::preset_load_scene().row())).to_equal(static_cast<int>(bind::PresetLoadRow::Kit));
		r.lister.fail(static_cast<int16_t>(Error::SD_CARD));
		r.load.opens = {.dir = "SYNTHS", .search_name = "SYNT000.XML"};
		r.lister.answers["SYNTHS"] = PresetRig::presets();
		r.run(300);
		expect(static_cast<int>(pl::preset_load_scene().row())).to_equal(static_cast<int>(bind::PresetLoadRow::Synth));
		expect(r.open()).to_be_true();
	});

	it("erases a character on each backspace, and keeps erasing while the key is held", _ {
		{
			PresetRig r;
			r.type("LE");
			r.backspace();
			expect(std::string{pl::preset_load_scene().entered_text()}).to_equal(std::string{"LEAD"});
		}
		PresetRig r;
		r.type("LE");
		const char bs = deluge::ui::widgets::grid::kTextKeyboardBackspace;
		r.key_down(bs);
		r.run(1500);
		r.key_up(bs);
		// Everything erased: the empty text lands on the folder's first entry.
		expect(std::string{pl::preset_load_scene().entered_text()}).to_equal(std::string{"BASS"});
	});
});
// clang-format on

DELUGE_SPEC(preset_load_behaviour_spec, preset_load_behaviour)
