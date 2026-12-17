/// @file
/// @brief The browse core on `tests/fixtures/card-song-browsers.card` (`scenes_spec_cards.txt`): what each call answers
///        and where it leaves the selection, the folder and the typed name. An entry is asked for by its filename,
///        extension and all.

// Before <cppspec.hpp>: it #defines `it`, which collides with locals named `it` in the headers this pulls in.
#include "support/card_access.h"

#include "gui/ui/shell_host/lister.h"
#include "ui/scenes/browser/core/file_browse.h"

#include "fakes.h"

#include <cstddef>
#include <format>
#include <utility>
#include <vector>

#include <cstdint>
#include <string>
#include <string_view>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "ui/scenes/bind/ports/lister.h"

using deluge::ui::scenes::browser::Browsed;
using deluge::ui::scenes::browser::BrowseEvent;
using deluge::ui::scenes::browser::FileBrowse;
using deluge::ui::scenes::spec::QuietAudio;

namespace {

int event_of(const Browsed& b) {
	return static_cast<int>(b.event);
}

constexpr int kArrived = static_cast<int>(BrowseEvent::Arrived);
constexpr int kMoved = static_cast<int>(BrowseEvent::Moved);
constexpr int kPredicted = static_cast<int>(BrowseEvent::Predicted);
constexpr int kRepaint = static_cast<int>(BrowseEvent::Repaint);

/// @brief A core over the app's lister, which lands each listing on its first poll before boot, as specs run.
struct Browse {
	FileBrowse core;
	/// @param slot_prefix As `FileBrowse::Config::slot_prefix`.
	explicit Browse(std::string_view slot_prefix = {}) {
		core.set_lister(&deluge::gui::shell_host::lister());
		core.begin(FileBrowse::Config{.slot_prefix = slot_prefix});
	}
	~Browse() { core.end(); }
	Browse(const Browse&) = delete;
	Browse& operator=(const Browse&) = delete;
	/// @brief Poll the listing in and apply it.
	Browsed land() {
		core.advance();
		return core.collect();
	}
};

} // namespace

// clang-format off
describe file_browse("the browse core", $ {
	it("waits while the listing is out and applies it on the tick it lands", _ {
		FileBrowse b;
		deluge::ui::scenes::bind::test::FakeLister lister;
		b.set_lister(&lister);
		b.begin({});
		b.open("SONGS", "", "SONGS");
		lister.polls_before_landing = 2;
		lister.land("SONGS", {{"SONG000.XML", false}, {"SONG001.XML", false}});
		b.advance();
		expect(b.waiting()).to_be_true();
		b.advance();
		expect(b.waiting()).to_be_true();
		expect(event_of(b.collect())).to_equal(static_cast<int>(BrowseEvent::None));
		b.advance();
		expect(b.waiting()).to_be_false();
		expect(event_of(b.collect())).to_equal(kArrived);
		expect(b.entry_count()).to_equal(2);
		expect(b.shown()).to_be_true();
		b.end();
	});

	it("walks past the twentieth entry without listing again", _ {
		FileBrowse b;
		deluge::ui::scenes::bind::test::FakeLister lister;
		b.set_lister(&lister);
		b.begin({});
		b.open("SAMPLES", "", "SAMPLES");
		std::vector<std::pair<std::string, bool>> many;
		for (int i = 0; i < 50; ++i) {
			many.emplace_back(std::format("S{:03}.WAV", i), false);
		}
		lister.land("SAMPLES", many);
		b.advance();
		(void)b.collect();
		(void)b.step(30);
		expect(b.file_index()).to_equal(30);
		(void)b.step(19);
		expect(b.file_index()).to_equal(49);
		(void)b.step(1);
		expect(b.file_index()).to_equal(0); // the walk wraps at the folder's end
		expect(lister.requested.size()).to_equal(std::size_t{1});
		b.end();
	});

	it("drops a listing still out when the visit ends", _ {
		FileBrowse b;
		deluge::ui::scenes::bind::test::FakeLister lister;
		b.set_lister(&lister);
		b.begin({});
		b.open("SONGS", "", "SONGS");
		b.end();
		expect(lister.dropped).to_equal(1);
		expect(b.waiting()).to_be_false();
		expect(b.shown()).to_be_false();
	});

	it("opens a folder on the entry asked for, and is busy until the listing is collected", _ {
		QuietAudio quiet;
		Browse b;
		b.core.open("SONGS", "SONG001.XML", "SONGS");
		expect(b.core.busy()).to_be_true();
		const Browsed arrived = b.land();
		expect(event_of(arrived)).to_equal(kArrived);
		expect(static_cast<int>(arrived.direction)).to_equal(0);
		expect(b.core.busy()).to_be_false();
		expect(b.core.file_index()).to_equal(2);
		expect(std::string{b.core.entered_text()}).to_equal(std::string{"SONG001"});
		expect(b.core.selected_path()).to_equal(std::string{"SONGS/SONG001.XML"});
	});

	it("steps whole slots with SHIFT, past a slot's letter variations, in both directions", _ {
		QuietAudio quiet;
		Browse b{"SONG"};
		b.core.open("SLOTS", "SONG003A.XML", "SLOTS");
		(void)b.land();
		expect(std::string{b.core.entered_text()}).to_equal(std::string{"SONG003A"});
		Browsed moved = b.core.step(1, /*shift=*/true);
		expect(event_of(moved)).to_equal(kMoved);
		expect(std::string{b.core.entered_text()}).to_equal(std::string{"SONG004"});
		moved = b.core.step(-1, /*shift=*/true);
		expect(event_of(moved)).to_equal(kMoved);
		expect(std::string{b.core.entered_text()}).to_equal(std::string{"SONG003"});
		// Without SHIFT, one entry: the variation after it.
		(void)b.core.step(1);
		expect(std::string{b.core.entered_text()}).to_equal(std::string{"SONG003A"});
	});

	it("steps one entry with SHIFT where there is no slot prefix", _ {
		QuietAudio quiet;
		Browse b;
		b.core.open("SLOTS", "SONG003A.XML", "SLOTS");
		(void)b.land();
		(void)b.core.step(1, /*shift=*/true);
		expect(std::string{b.core.entered_text()}).to_equal(std::string{"SONG003B"});
	});

	it("moves one entry a turn and wraps at the end", _ {
		QuietAudio quiet;
		Browse b;
		b.core.open("SONGS", "SONG001.XML", "SONGS");
		(void)b.land();
		const Browsed next = b.core.step(1);
		expect(event_of(next)).to_equal(kMoved);
		expect(static_cast<int>(next.direction)).to_equal(1);
		expect(std::string{b.core.entered_text()}).to_equal(std::string{"SONG002"});
		expect(event_of(b.core.step(1))).to_equal(kMoved);
		expect(std::string{b.core.entered_text()}).to_equal(std::string{"LIVE"});
		const Browsed back = b.core.step(-1);
		expect(static_cast<int>(back.direction)).to_equal(-1);
		expect(std::string{b.core.entered_text()}).to_equal(std::string{"SONG002"});
	});

	it("goes into a folder and comes back out onto it, and has nowhere above the top", _ {
		QuietAudio quiet;
		Browse b;
		b.core.open("SONGS", "LIVE", "SONGS");
		(void)b.land();
		b.core.into_folder("LIVE");
		const Browsed in = b.land();
		expect(event_of(in)).to_equal(kArrived);
		expect(static_cast<int>(in.direction)).to_equal(1);
		expect(std::string{b.core.current_dir()}).to_equal(std::string{"SONGS/LIVE"});
		expect(std::string{b.core.entered_text()}).to_equal(std::string{"SET1"});
		expect(b.core.up_level()).to_be_true();
		const Browsed out = b.land();
		expect(static_cast<int>(out.direction)).to_equal(-1);
		expect(std::string{b.core.current_dir()}).to_equal(std::string{"SONGS"});
		expect(std::string{b.core.entered_text()}).to_equal(std::string{"LIVE"});
		expect(b.core.up_level()).to_be_false();
	});

	it("predicts the entry a typed letter starts, and undoes a letter none starts", _ {
		QuietAudio quiet;
		Browse b;
		b.core.open("SONGS", "SONG001.XML", "SONGS");
		(void)b.land();
		b.core.edit().cursor = 0;
		expect(event_of(b.core.type_char('M'))).to_equal(kPredicted);
		expect(std::string{b.core.entered_text()}).to_equal(std::string{"MY_SONG"});
		expect(b.core.edit().cursor).to_equal(static_cast<int16_t>(1));
		expect(event_of(b.core.type_char('Q'))).to_equal(kRepaint);
		expect(std::string{b.core.entered_text()}).to_equal(std::string{"MY_SONG"});
		expect(b.core.edit().cursor).to_equal(static_cast<int16_t>(1));
	});

	it("walks the text cursor within the text and no further", _ {
		QuietAudio quiet;
		Browse b;
		b.core.open("SONGS", "SONG001.XML", "SONGS");
		(void)b.land();
		expect(b.core.cursor_turn(-1)).to_be_false();
		expect(b.core.cursor_turn(3)).to_be_true();
		expect(b.core.edit().cursor).to_equal(static_cast<int16_t>(3));
		expect(b.core.cursor_turn(20)).to_be_true();
		expect(b.core.edit().cursor).to_equal(static_cast<int16_t>(7));
		expect(b.core.cursor_turn(1)).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(file_browse_spec, file_browse)
