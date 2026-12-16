/// @file
/// @brief What a song load shows for each outcome it raises, and the UI modes the engine host keeps for it. The load's
///        machine itself is the integration scenarios' to drive (song_load_channel, stale_ui); this pins the two ends
///        each outcome passes between.
#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/engine_host.h"
#include "gui/ui/ui.h"
#include "playback/mode/session.h"
#include "storage/load/song_loader.h"
#include "support/outcome_capture.h"
#include "support/popup_capture.h"
#include "util/outcome.h"

#include "cppspec.hpp"

#include <string>
#include <vector>

#include "support/spec_main.h"

namespace {

namespace notify = deluge::base::notify;
using deluge::storage::load::songLoader;
using deluge::ui::scenes::spec::PopupCapture;
using notify::OutcomeKind;

/// @return What @p outcome shows once the presenters have it, one event per line.
std::string shown_for(notify::OutcomeKind kind, notify::Payload payload = {}) {
	PopupCapture capture;
	deluge::outcome::raise(kind, payload);
	uitest::present_outcomes();
	return capture.seen_text();
}

/// @brief The engine host's handling of @p kind, and the UI mode it leaves.
uint32_t mode_after(notify::OutcomeKind kind, notify::Payload payload) {
	deluge::gui::shell_host::handleOutcome({kind, payload});
	return currentUIMode;
}

} // namespace

// clang-format off
describe song_load_outcomes("what a song load shows, and the modes it leaves", $ {
	after_each([] {
		uitest::present_outcomes();
		currentUIMode = UI_MODE_NONE;
	});

	it("shows Loading as the load begins", _ {
		expect(shown_for(OutcomeKind::LoadBegan, deluge::outcome::document(notify::Document::Song)))
		    .to_equal(std::string{"working: Loading\n"});
	});

	it("takes Loading down when the load lands", _ {
		expect(shown_for(OutcomeKind::LoadEnded, deluge::outcome::document(notify::Document::Song)))
		    .to_equal(std::string{"cleared: \n"});
	});

	it("shows a failed load's error, then takes Loading down", _ {
		expect(shown_for(OutcomeKind::LoadEnded, deluge::outcome::document(notify::Document::Song, Error::FILE_CORRUPTED)))
		    .to_equal("error: " + std::to_string(static_cast<int>(Error::FILE_CORRUPTED)) + "\ncleared: \n");
	});

	it("shows Loading complete over Loading while LOAD is held", _ {
		expect(shown_for(OutcomeKind::SongHeld)).to_equal(std::string{"cleared: \npersistent: Loading complete\n"});
	});

	it("shows the armed launch at the next launch", _ {
		expect(shown_for(OutcomeKind::SongWillBegin, notify::LoopsOutcome{0}))
		    .to_equal(std::string{"cleared: \npersistent: Song will begin...\n"});
	});

	it("shows the loops still to play before an armed launch", _ {
		expect(shown_for(OutcomeKind::SongWillBegin, notify::LoopsOutcome{12}))
		    .to_equal(std::string{"cleared: \npersistent: Loops remaining: 12\n"});
	});

	it("keeps each arm state in the UI mode the playback paths read", _ {
		expect(mode_after(OutcomeKind::SongArmChanged, notify::ArmOutcome{notify::ArmState::Unarmed}))
		    .to_equal(uint32_t{UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_UNARMED});
		expect(mode_after(OutcomeKind::SongArmChanged, notify::ArmOutcome{notify::ArmState::Armed}))
		    .to_equal(uint32_t{UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_ARMED});
		expect(mode_after(OutcomeKind::SongArmChanged, notify::ArmOutcome{notify::ArmState::NewSongPlaying}))
		    .to_equal(uint32_t{UI_MODE_LOADING_SONG_NEW_SONG_PLAYING});
	});

	it("closes the loading gate for a clear and opens it for either owner", _ {
		expect(mode_after(OutcomeKind::GateChanged, notify::GateOutcome{true, notify::GateOwner::ClearSong}))
		    .to_equal(uint32_t{UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES});
		expect(mode_after(OutcomeKind::GateChanged, notify::GateOutcome{false, notify::GateOwner::ClearSong}))
		    .to_equal(uint32_t{UI_MODE_NONE});
		currentUIMode = UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES;
		expect(mode_after(OutcomeKind::GateChanged, notify::GateOutcome{false, notify::GateOwner::SongLoad}))
		    .to_equal(uint32_t{UI_MODE_NONE});
	});

	it("closes the gate as the old song is released", _ {
		expect(mode_after(OutcomeKind::SongReleasing, {})).to_equal(uint32_t{UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES});
	});

	it("counts the armed launch's loops on a select turn, through the engine host's arm", _ {
		(void)mode_after(OutcomeKind::SongArmChanged, notify::ArmOutcome{notify::ArmState::Armed});
		session.numRepeatsTilLaunch = 11;
		uitest::OutcomeCapture outcomes;
		PopupCapture capture;
		songLoader.armedSelectEncoderAction(1);
		expect(outcomes.kinds()).to_equal(std::vector{OutcomeKind::SongWillBegin});
		uitest::present_outcomes();
		expect(capture.seen_text()).to_equal(std::string{"cleared: \npersistent: Loops remaining: 12\n"});
		session.numRepeatsTilLaunch = 1;
	});

	it("ignores a select turn while the swap waits on no arm", _ {
		(void)mode_after(OutcomeKind::SongArmChanged, notify::ArmOutcome{notify::ArmState::Unarmed});
		uitest::OutcomeCapture outcomes;
		songLoader.armedSelectEncoderAction(1);
		expect(outcomes.kinds().empty()).to_be_true();
	});

	it("shows Loading for the next-song listing, and takes it down at its end", _ {
		PopupCapture capture;
		deluge::outcome::raise(OutcomeKind::ListBegan);
		deluge::outcome::raise(OutcomeKind::ListEnded);
		uitest::present_outcomes();
		expect(capture.seen_text()).to_equal(std::string{"working: Loading\ncleared: \n"});
	});
});
// clang-format on

DELUGE_SPEC(song_load_outcomes_spec, song_load_outcomes)
