/// @file
/// @brief What an instrument load shows for each outcome it raises, and the gate the engine host keeps for it. The
///        load itself is the port spec's and the preset-load scenario's to drive; this pins the two ends each outcome
///        passes between.
#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/engine_host.h"
#include "gui/ui/ui.h"
#include "support/outcome_capture.h"
#include "support/popup_capture.h"
#include "util/outcome.h"

#include "cppspec.hpp"

#include <string>

#include "support/spec_main.h"

namespace {

namespace notify = deluge::base::notify;
using deluge::ui::scenes::spec::PopupCapture;
using notify::OutcomeKind;

/// @return What @p kind with @p payload shows once the presenters have it, one event per line.
std::string shown_for(notify::OutcomeKind kind, notify::Payload payload = {}) {
	PopupCapture capture;
	deluge::outcome::raise(kind, payload);
	uitest::present_outcomes();
	return capture.seen_text();
}

/// @return The CV switch's outcome, raised from a clip screen or off one.
notify::InstrumentOutcome switched_to_cv(bool clip_screen) {
	return {.clip = notify::kNoId,
	        .output = notify::kNoId,
	        .how = notify::Replacement::SwitchedToCv,
	        .clip_screen = clip_screen};
}

/// @return The UI mode the engine host leaves for the instrument load's gate, @p closed, over @p before.
uint32_t mode_after_gate(bool closed, uint32_t before) {
	currentUIMode = before;
	deluge::gui::shell_host::handleOutcome(
	    {OutcomeKind::GateChanged, notify::GateOutcome{closed, notify::GateOwner::InstrumentLoad}});
	return currentUIMode;
}

} // namespace

// clang-format off
describe instrument_load_outcomes("what an instrument load shows, and the gate it keeps", $ {
	after_each([] {
		uitest::present_outcomes();
		currentUIMode = UI_MODE_NONE;
	});

	it("shows Loading as the samples start", _ {
		expect(shown_for(OutcomeKind::LoadBegan, deluge::outcome::document(notify::Document::Instrument)))
		    .to_equal(std::string{"working: Loading\n"});
	});

	it("shows a stalled card's error, then takes Loading down", _ {
		expect(shown_for(OutcomeKind::LoadEnded, deluge::outcome::document(notify::Document::Instrument, Error::SD_CARD)))
		    .to_equal("error: " + std::to_string(static_cast<int>(Error::SD_CARD)) + "\ncleared: \n");
	});

	it("says the instrument switched to CV off a clip screen", _ {
		expect(shown_for(OutcomeKind::InstrumentReplaced, switched_to_cv(false)))
		    .to_equal(std::string{"popup: Instrument switched to CV channel\n"});
	});

	it("says nothing of the CV switch on a clip screen, which shows the new instrument", _ {
		expect(shown_for(OutcomeKind::InstrumentReplaced, switched_to_cv(true))).to_equal(std::string{});
	});

	it("closes the loading gate", _ {
		expect(mode_after_gate(true, UI_MODE_NONE)).to_equal(uint32_t{UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES});
	});

	it("opens only the gate it closed", _ {
		expect(mode_after_gate(false, UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES)).to_equal(uint32_t{UI_MODE_NONE});
		expect(mode_after_gate(false, UI_MODE_LOADING_SONG_NEW_SONG_PLAYING))
		    .to_equal(uint32_t{UI_MODE_LOADING_SONG_NEW_SONG_PLAYING});
	});
});
// clang-format on

DELUGE_SPEC(instrument_load_outcomes_spec, instrument_load_outcomes)
