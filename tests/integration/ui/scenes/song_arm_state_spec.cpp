/// @file
/// @brief The song load's own arm: where a loaded song's swap stands is the loader's, not a UI mode. The swap moves it
///        to "new song playing", playback's stop swaps a load still waiting on its arm, and a gate another load
///        releases leaves the UI mode alone while a swap is under way.
#include "base/notify/outcome.h"
#include "model/song/song.h"
#include "playback/mode/session.h"
#include "playback/render_requests.h"
#include "ports/drum_creator.h"
#include "ports/engine_host.h"
#include "ports/knob_focus.h"
#include "ports/view.h"
#include "storage/load/song_loader.h"
#include "support/held_gestures.h"
#include "support/song_fixture.h"
#include "ui/scenes/bind/ports/drum_creator.h"

#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.gesture;

namespace {

namespace notify = deluge::base::notify;
using deluge::storage::load::songLoader;
using Arm = notify::ArmState;

/// @brief The load's arm cleared and the mode back to none, so the next example starts from no load.
void reset() {
	songLoader.clear_arm_state();
	deluge::ui::scenes::spec::stage({});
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

/// @return Whether the load gate, closed first, stays closed past the instrument load's release, with the loader's arm
///         @p arm.
bool gate_closed_after_release(bool arm) {
	deluge::ui::scenes::spec::set_load_gate(true);
	if (arm) {
		songLoader.set_arm_state(Arm::Armed);
	}
	deluge::ports::handleOutcome(
	    {notify::OutcomeKind::GateChanged, notify::GateOutcome{false, notify::GateOwner::InstrumentLoad}});
	return deluge::ports::load_gate_closed();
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

	it("leaves the load gate alone when the swap happens", _ {
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Loading});
		songLoader.set_arm_state(Arm::Armed);
		deluge::playback::songSwappedOut(nullptr);
		expect(deluge::ports::view::held_only(deluge::ui::shell::Gesture::Loading)).to_be_true();
	});

	it("swaps a load still waiting on its arm when playback stops", _ {
		expect(swaps_at_stop(Arm::Unarmed)).to_equal(1);
	});

	it("does not swap a load that is armed when playback stops", _ {
		expect(swaps_at_stop(Arm::Armed)).to_equal(0);
	});

	it("keeps the gate a swap under way holds when another load's gate is released", _ {
		expect(gate_closed_after_release(true)).to_be_true();
	});

	it("opens the gate another load released when no swap is under way", _ {
		expect(gate_closed_after_release(false)).to_be_false();
	});

	it("reports the essential-samples gate as the drum creator's loading", _ {
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Loading});
		expect(static_cast<int>(deluge::ports::drum_creator().loading())).to_equal(1);
	});

	it("lets the drum creator act in a song swap's arm phase, where main's mode was not the gate's", _ {
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Loading});
		songLoader.set_arm_state(Arm::Armed);
		expect(static_cast<int>(deluge::ports::drum_creator().loading())).to_equal(0);
	});

	it("offers the mod buttons in the load's gate, up to the swap", _ {
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Loading});
		songLoader.set_arm_state(Arm::Armed);
		expect(static_cast<int>(deluge::ports::mod_button_ui_mode_in_range())).to_equal(1);
	});

	it("withholds the mod buttons once the loaded song has swapped in, as main's mode did", _ {
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Loading});
		songLoader.set_arm_state(Arm::NewSongPlaying);
		expect(static_cast<int>(deluge::ports::mod_button_ui_mode_in_range())).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(song_arm_state_spec, song_arm_state)
