/// @file
/// @brief What the pattern load browser asks of the loader and the card through the board: which pattern it previews
///        and pastes, how PLAY, BACK and the sidebar undo the visit, folder walking, the delete, and the input it
///        refuses under a UI mode. The listings are a fake lister's, the loader a recorder.

#include "support/browser_behaviour.h"

#include "definitions_cxx.hpp"
#include "support/fake_song_ports.h"
#include "ui/scenes/bind/ports/card_actions.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/pattern_load/pattern_load_scene.h"

#include "fakes.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace cm = deluge::ui::scenes::context_menu;
namespace pt = deluge::ui::scenes::pattern_load;
using deluge::ui::scenes::spec::BoardDriver;
using deluge::ui::scenes::spec::FakePatternLoad;
using deluge::ui::shell::ButtonId;

constexpr const char* kDir = "PATTERNS/MELODIC";

/// @brief The melodic pattern browser open on a folder holding the patterns ARP1 and ARP2 and the folder BASS.
struct PatternRig : BoardDriver {
	FakePatternLoad load;
	bind::test::FakeLister lister;
	bind::test::RecordingCardActions cards;

	explicit PatternRig(std::vector<bind::test::FakeEntry> entries = patterns()) {
		lister.answers[kDir] = std::move(entries);
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.lister = &lister;
		ctx.ports.pattern_load = &load;
		ctx.ports.card_actions = &cards;
		pt::pattern_load_scene().open(ctx);
		shell.init(deluge::ui::shell::SceneId{pt::kPatternLoadSceneKind, 0});
		run(300);
		drain_notices();
	}
	~PatternRig() { unwind(); }

	static std::vector<bind::test::FakeEntry> patterns() {
		return {{.name = "ARP1.XML"}, {.name = "ARP2.XML"}, {.name = "BASS", .folder = true}};
	}
	void land(const std::string& dir, const std::vector<bind::test::FakeEntry>& entries) {
		lister.land_entries(dir, entries);
		run(300);
	}
	void select(const std::string& text, int limit = 8) {
		for (int i = 0; i < limit && pt::pattern_load_scene().entered_text() != text; ++i) {
			turn(1);
		}
	}
	bool open() { return shell.stack().depth() > 0 && top_kind() == pt::kPatternLoadSceneKind; }
	std::size_t calls_of(const std::string& prefix) const {
		return static_cast<std::size_t>(
		    std::ranges::count_if(load.calls, [&](const std::string& c) { return c.starts_with(prefix); }));
	}
};

} // namespace

// clang-format off
describe pattern_load_behaviour("the pattern load browser, through the board", $ {
	it("previews the pattern its opening listing lands on, and nothing when that is a folder", _ {
		{
			PatternRig r;
			expect(r.load.calls.size()).to_be_greater_than(std::size_t{1});
			expect(r.load.calls[0]).to_equal(std::string{"begin"});
			expect(r.calls_of("preview(")).to_equal(std::size_t{1});
			expect(r.load.calls[1]).to_equal(std::string{"preview(PATTERNS/MELODIC/ARP1.XML)"});
		}
		PatternRig r{{{.name = "AFOLDER", .folder = true}, {.name = "ARP1.XML"}}};
		expect(r.calls_of("preview(")).to_equal(std::size_t{0});
	});

	it("previews nothing as the selection moves, and tells the loader it moved", _ {
		PatternRig r;
		const std::size_t previews = r.calls_of("preview(");
		r.turn(1);
		expect(r.calls_of("preview(")).to_equal(previews);
		expect(r.load.calls.back()).to_equal(std::string{"scrolled"});
		r.type('B');
		expect(r.calls_of("preview(")).to_equal(previews);
		expect(r.load.calls.back()).to_equal(std::string{"scrolled"});
	});

	it("pastes the selected pattern on select, and closes", _ {
		PatternRig r;
		r.select("ARP2");
		r.press(ButtonId::SelectEnc);
		expect(r.calls_of("paste(")).to_equal(std::size_t{1});
		bool pasted = false;
		for (const std::string& c : r.load.calls) {
			pasted = pasted || c == "paste(PATTERNS/MELODIC/ARP2.XML)";
		}
		expect(pasted).to_be_true();
		expect(r.open()).to_be_false();
	});

	it("goes into a folder on select, pasting nothing, and BACK goes up, keeping the browser", _ {
		PatternRig r;
		r.select("BASS");
		r.press(ButtonId::SelectEnc);
		expect(r.lister.requested.back().step).to_equal(bind::ListingStep::INTO_FOLDER);
		expect(r.calls_of("paste(")).to_equal(std::size_t{0});
		r.land("PATTERNS/MELODIC/BASS", {{.name = "LOW.XML"}});
		expect(std::string{pt::pattern_load_scene().current_dir()}).to_equal(std::string{"PATTERNS/MELODIC/BASS"});
		r.press(ButtonId::Back);
		expect(r.lister.requested.back().step).to_equal(bind::ListingStep::UP_LEVEL);
		expect(r.calls_of("undo_all")).to_equal(std::size_t{0});
		r.land(kDir, PatternRig::patterns());
		expect(r.open()).to_be_true();
	});

	it("undoes the visit and closes on BACK in the pattern folder", _ {
		PatternRig r;
		r.press(ButtonId::Back);
		expect(r.calls_of("undo_all")).to_equal(std::size_t{1});
		expect(r.open()).to_be_false();
	});

	it("undoes the visit and closes on a press of a sidebar pad", _ {
		PatternRig r;
		r.pad(17, 3, true);
		r.pad(17, 3, false);
		expect(r.calls_of("undo_all")).to_equal(std::size_t{1});
		expect(r.open()).to_be_false();
	});

	it("previews the selected pattern on PLAY and sounds the clip on its press and release", _ {
		PatternRig r;
		r.select("ARP2");
		const std::size_t previews = r.calls_of("preview(");
		const std::size_t auditions = r.calls_of("audition");
		r.button(ButtonId::Play, true);
		expect(r.calls_of("preview(")).to_equal(previews + 1);
		expect(r.load.calls.back()).to_equal(std::string{"audition"});
		r.button(ButtonId::Play, false);
		expect(r.calls_of("preview(")).to_equal(previews + 1, "the release previews nothing");
		expect(r.calls_of("audition")).to_equal(auditions + 2);
	});

	it("only sounds the clip on PLAY over a folder", _ {
		PatternRig r;
		r.select("BASS");
		const std::size_t previews = r.calls_of("preview(");
		r.button(ButtonId::Play, true);
		r.button(ButtonId::Play, false);
		expect(r.calls_of("preview(")).to_equal(previews);
	});

	it("offers a pattern's file for deletion on Shift+SAVE, and deletes it only when confirmed", _ {
		PatternRig r;
		r.select("ARP2");
		r.button(ButtonId::Shift, true);
		r.press(ButtonId::Save);
		r.button(ButtonId::Shift, false);
		expect(static_cast<int>(r.top_kind())).to_equal(static_cast<int>(cm::kContextMenuSceneKind));
		r.press(ButtonId::Back);
		expect(r.cards.removed.empty()).to_be_true();
		r.button(ButtonId::Shift, true);
		r.press(ButtonId::Save);
		r.button(ButtonId::Shift, false);
		r.press(ButtonId::SelectEnc);
		expect(r.cards.removed.size()).to_equal(std::size_t{1});
		expect(r.cards.removed[0]).to_equal(std::string{"PATTERNS/MELODIC/ARP2.XML"});
	});

	it("refuses to delete a folder, offering no menu", _ {
		PatternRig r;
		r.select("BASS");
		r.button(ButtonId::Shift, true);
		r.press(ButtonId::Save);
		r.button(ButtonId::Shift, false);
		expect(r.open()).to_be_true();
		expect(r.cards.removed.empty()).to_be_true();
	});

	it("takes no BACK, select, turn or delete while a UI mode is set beneath", _ {
		PatternRig r;
		r.load.mode_set = true;
		const std::size_t calls = r.load.calls.size();
		r.press(ButtonId::Back);
		r.press(ButtonId::SelectEnc);
		r.turn(1);
		r.button(ButtonId::Shift, true);
		r.press(ButtonId::Save);
		r.button(ButtonId::Shift, false);
		expect(r.load.calls.size()).to_equal(calls);
		expect(r.open()).to_be_true();
		r.load.mode_set = false;
		r.press(ButtonId::Back);
		expect(r.open()).to_be_false();
	});

	it("closes when its folder cannot be listed", _ {
		PatternRig r;
		r.select("BASS");
		r.press(ButtonId::SelectEnc);
		r.lister.fail(static_cast<int16_t>(Error::SD_CARD));
		r.run(800);
		expect(r.open()).to_be_false();
	});

	it("tells the loader the selection moved when the selected pattern leaves the list", _ {
		PatternRig r;
		r.select("ARP2");
		const std::size_t moved = r.calls_of("scrolled");
		pt::pattern_load_scene().file_delete_done("PATTERNS/MELODIC/ARP2.XML", bind::FileDeleteOutcome::Removed);
		r.run(100);
		expect(r.calls_of("scrolled")).to_equal(moved + 1);
		expect(std::string{pt::pattern_load_scene().entered_text()}).not_().to_equal(std::string{"ARP2"});
	});
});
// clang-format on

DELUGE_SPEC(pattern_load_behaviour_spec, pattern_load_behaviour)
