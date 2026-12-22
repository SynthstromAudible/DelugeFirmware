// A take's facts on its step: what began with it (a take, an overdub, playback), handed on undo and redo to the take
// handler the app installs, which does what the session and playback make of each.

#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/edits/take_facts.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "playback/take_handler.h"

#include "support/song_fixture.h"

#include <cstdint>

#include "cppspec.hpp"
#include "support/matchers/contract_matchers.h"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::edits::PlaybackBegan;
using deluge::test::matchers::calling;

namespace {

/// A clean history with the session view the root UI.
void fresh() {
	changeRootUI(&sessionView);
	actionLogger.deleteAllLogs();
}

/// A RECORD step holding @p fact alone.
Action* step_with(deluge::edits::TakeFact fact) {
	Action* step = actionLogger.getNewAction(ActionType::RECORD, ActionAddition::NOT_ALLOWED);
	if (step != nullptr) {
		(void)step->add_fact(fact);
		actionLogger.closeAction(ActionType::RECORD);
	}
	return step;
}

} // namespace

// clang-format off
describe take_facts("take facts", ${
	it("stops playback a tempoless take started when its step is undone, and starts it again on redo", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		playbackHandler.setupPlaybackUsingInternalClock();
		expect(playbackHandler.isInternalClockActive()).to_be_true();
		expect(step_with(PlaybackBegan{})).not_().to_be_null();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(static_cast<int32_t>(playbackHandler.playbackState)).to_equal(0);
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(playbackHandler.isInternalClockActive()).to_be_true();
		playbackHandler.endPlayback();
		fresh();
	});

	it("leaves playback running on undo when an external clock drives it", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		expect(step_with(PlaybackBegan{})).not_().to_be_null();
		const uint8_t state = playbackHandler.playbackState;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_EXTERNAL_ACTIVE;
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(static_cast<int32_t>(playbackHandler.playbackState))
		    .to_equal(PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_EXTERNAL_ACTIVE);
		playbackHandler.playbackState = state;
		fresh();
	});

	it("undoes a step holding only facts", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		Action* step = step_with(PlaybackBegan{});
		expect(step).not_().to_be_null();
		expect(step->holds_facts()).to_be_true();
		actionLogger.drop_newest_step_if_empty();
		expect(actionLogger.firstAction[BEFORE]).to_equal(step);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		if (playbackHandler.playbackState != 0) {
			playbackHandler.endPlayback();
		}
		fresh();
	});

	it("fails a contract when a step's facts revert with no handler installed", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		expect(step_with(PlaybackBegan{})).not_().to_be_null();
		deluge::edits::set_take_handler(nullptr);
		to_violate_contract(expect(calling([] { (void)actionLogger.revert(BEFORE, false, false); })), "E491");
		deluge::playback::install_take_handler();
		fresh();
	});
});
// clang-format on

DELUGE_SPEC(take_facts_spec, take_facts)
