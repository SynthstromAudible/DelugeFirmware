/// @file
/// @brief The song load's own arm: where a loaded song's swap stands is the loader's, not a UI mode. The swap moves it
///        to "new song playing", playback's stop swaps a load still waiting on its arm, and a gate another load
///        releases leaves the UI mode alone while a swap is under way.
#include "base/notify/outcome.h"
#include "gui/ui/shell_host/drum_creator.h"
#include "gui/ui/shell_host/engine_host.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/ui.h"
#include "model/song/song.h"
#include "playback/mode/session.h"
#include "playback/render_requests.h"
#include "storage/load/song_loader.h"
#include "support/song_fixture.h"
#include "ui/scenes/bind/ports/drum_creator.h"

#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace notify = deluge::base::notify;
using deluge::storage::load::songLoader;
using Arm = notify::ArmState;

/// @brief The load's arm cleared and the mode back to none, so the next example starts from no load.
void reset() {
	songLoader.clear_arm_state();
	currentUIMode = UI_MODE_NONE;
}

/// @return What playback's stop answers with a load waiting on its swap and @p state its arm: whether to swap at once.
int32_t swaps_at_stop(Arm state) {
	deluge::ui::scenes::spec::SongFixture song = deluge::ui::scenes::spec::make_synth_song();
	Song* const kept = preLoadedSong;
	preLoadedSong = currentSong; // only that a loaded song waits matters
	preLoadedSongIsComplete.store(true);
	songLoader.set_arm_state(state);
	const int32_t swapped = session.endPlayback() ? 1 : 0;
	preLoadedSong = kept;
	preLoadedSongIsComplete.store(false);
	return swapped;
}

/// @return What the instrument load's gate release leaves of the mode @p before, with the loader's arm @p arm.
uint32_t mode_after_release(uint32_t before, bool arm) {
	currentUIMode = before;
	if (arm) {
		songLoader.set_arm_state(Arm::Armed);
	}
	deluge::gui::shell_host::handleOutcome(
	    {notify::OutcomeKind::GateChanged, notify::GateOutcome{false, notify::GateOwner::InstrumentLoad}});
	return currentUIMode;
}

} // namespace

// clang-format off
describe song_arm_state("the song load owns its arm", $ {
	after_each([] { reset(); });

	it("starts with no load waiting on a swap", _ {
		expect(songLoader.arm_state()).to_equal(Arm::NewSongPlaying);
		expect(static_cast<int>(songLoader.arm_engaged())).to_equal(0);
	});

	it("reports new song playing once the swap's interaction side has run", _ {
		songLoader.set_arm_state(Arm::Armed);
		deluge::playback::songSwappedOut(nullptr);
		expect(songLoader.arm_state()).to_equal(Arm::NewSongPlaying);
		expect(static_cast<int>(songLoader.arm_engaged())).to_equal(1);
	});

	it("leaves the UI mode alone when the swap happens", _ {
		currentUIMode = UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES;
		songLoader.set_arm_state(Arm::Armed);
		deluge::playback::songSwappedOut(nullptr);
		expect(static_cast<uint32_t>(currentUIMode)).to_equal(uint32_t{UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES});
	});

	it("swaps a load still waiting on its arm when playback stops", _ {
		expect(swaps_at_stop(Arm::Unarmed)).to_equal(1);
	});

	it("does not swap a load that is armed when playback stops", _ {
		expect(swaps_at_stop(Arm::Armed)).to_equal(0);
	});

	it("keeps the UI mode a swap under way holds when another load's gate is released", _ {
		expect(mode_after_release(UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES, true))
		    .to_equal(uint32_t{UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES});
	});

	it("opens the gate another load released when no swap is under way", _ {
		expect(mode_after_release(UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES, false)).to_equal(uint32_t{UI_MODE_NONE});
	});

	it("reports the essential-samples gate as the drum creator's loading", _ {
		currentUIMode = UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES;
		expect(static_cast<int>(deluge::gui::shell_host::drum_creator().loading())).to_equal(1);
	});

	it("lets the drum creator act in a song swap's arm phase, where main's mode was not the gate's", _ {
		currentUIMode = UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES;
		songLoader.set_arm_state(Arm::Armed);
		expect(static_cast<int>(deluge::gui::shell_host::drum_creator().loading())).to_equal(0);
	});

	it("offers the mod buttons in the load's gate, up to the swap", _ {
		currentUIMode = UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES;
		songLoader.set_arm_state(Arm::Armed);
		expect(static_cast<int>(deluge::gui::shell_host::mod_button_ui_mode_in_range())).to_equal(1);
	});

	it("withholds the mod buttons once the loaded song has swapped in, as main's mode did", _ {
		currentUIMode = UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES;
		songLoader.set_arm_state(Arm::NewSongPlaying);
		expect(static_cast<int>(deluge::gui::shell_host::mod_button_ui_mode_in_range())).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(song_arm_state_spec, song_arm_state)
