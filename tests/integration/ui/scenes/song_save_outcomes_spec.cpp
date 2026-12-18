/// @file
/// @brief What a song save shows, in order, through the saver's test seam (the save's machine is the integration
///        scenarios' to drive), and the outcomes the saver raises for it.
#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/song_browser_ports.h"
#include "storage/load/song_browser_seams.h"
#include "support/outcome_capture.h"
#include "support/popup_capture.h"
#include "ui/scenes/bind/ports/song_save.h"

#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace seams = deluge::gui::load::seams;
using deluge::ui::scenes::spec::PopupCapture;

seams::SongSaveAnswer g_answer = seams::SongSaveAnswer::Saved;

constexpr seams::SongBrowserCalls kSaver{
    .save_song = [](std::string_view /*path*/, bool /*may_overwrite*/, bool /*collect*/) { return g_answer; },
};

/// @brief The seam installed for one example, and taken out after it.
struct SaverSeam {
	SaverSeam() { seams::set_song_browser_calls(kSaver); }
	~SaverSeam() { seams::set_song_browser_calls({}); }
	SaverSeam(const SaverSeam&) = delete;
	SaverSeam& operator=(const SaverSeam&) = delete;
};

/// @return What the save of @p answer shows, one event per line.
std::string shown_for(seams::SongSaveAnswer answer) {
	SaverSeam seam;
	g_answer = answer;
	PopupCapture capture;
	(void)deluge::gui::shell_host::song_save().save({.dir = "SONGS", .name = "PINSAVE"});
	(void)deluge::gui::shell_host::song_save().take_outcome();
	uitest::present_outcomes();
	return capture.seen_text();
}

} // namespace

// clang-format off
describe song_save_outcomes("what a song save shows", $ {
	it("shows Saving, then takes it down, when the save lands", _ {
		expect(shown_for(seams::SongSaveAnswer::Saved)).to_equal(std::string{"working: Saving\ncleared: \n"});
	});

	it("shows Saving, takes it down, then the write's error, when it fails", _ {
		expect(shown_for(seams::SongSaveAnswer::Failed)).to_equal("working: Saving\ncleared: \nerror: " + std::to_string(static_cast<int>(Error::WRITE_FAIL)) + "\n");
	});

	it("reports a failed song save as SaveBegan and SaveEnded with the write's error", _ {
		SaverSeam seam;
		g_answer = seams::SongSaveAnswer::Failed;
		uitest::OutcomeCapture outcomes;
		(void)deluge::gui::shell_host::song_save().save({.dir = "SONGS", .name = "OUTSAVE"});
		(void)deluge::gui::shell_host::song_save().take_outcome();
		using deluge::base::notify::OutcomeKind;
		expect(outcomes.kinds()).to_equal(std::vector{OutcomeKind::SaveBegan, OutcomeKind::SaveEnded});
		const auto& ended = std::get<deluge::base::notify::DocumentOutcome>(outcomes.seen().back().payload);
		expect(static_cast<int>(ended.error_code)).to_equal(static_cast<int>(Error::WRITE_FAIL));
		uitest::present_outcomes();
	});

	it("shows Saving, then takes it down, when the name is taken", _ {
		expect(shown_for(seams::SongSaveAnswer::Exists)).to_equal(std::string{"working: Saving\ncleared: \n"});
	});
});
// clang-format on

DELUGE_SPEC(song_save_outcomes_spec, song_save_outcomes)
