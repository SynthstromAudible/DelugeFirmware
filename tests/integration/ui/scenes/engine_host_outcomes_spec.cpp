/// @file
/// @brief The engine host's own arms: the UI modes, LEDs and model facts it sets at the raise, and what it does with an
///        outcome whose payload is not its kind's. What the presenters show is song_load_outcomes_spec's and the
///        presenter specs'.
#include "base/notify/dirty_set.h"
#include "base/notify/outcome.h"
#include "gui/ui/shell_guest_follow.h"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "hid/led/indicator_leds.h"
#include "model/song/song.h"
#include "ports/engine_host.h"
#include "ports/view.h"
#include "support/current_song.h"
#include "support/held_gestures.h"
#include "support/song_fixture.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"

#include "ui/shell/gesture.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace notify = deluge::base::notify;
using notify::OutcomeKind;

void handle(OutcomeKind kind, notify::Payload payload = {}) {
	deluge::ports::handleOutcome({kind, payload});
}

[[nodiscard]] int on(bool v) {
	return v ? 1 : 0;
}

/// Whether @p led is blinking.
bool blinking(IndicatorLED led) {
	return indicator_leds::getLedBlinkerIndex(led) != 255;
}

/// Stop @p led blinking, so the next case starts from a still LED.
void still(IndicatorLED led) {
	indicator_leds::setLedState(led, false);
}

} // namespace

// clang-format off
describe engine_host_outcomes("the engine host's arms", $ {
	after_each([] {
		deluge::ui::scenes::spec::stage({});
		still(IndicatorLED::RECORD);
		still(IndicatorLED::SYNC_SCALING);
		(void)notify::dirty().drain();
	});

	it("blinks RECORD when the arrangement record arms, and not when it disarms", _ {
		still(IndicatorLED::RECORD);
		handle(OutcomeKind::RecordArmChanged, notify::FlagOutcome{false});
		expect(blinking(IndicatorLED::RECORD)).to_be_false();
		handle(OutcomeKind::RecordArmChanged, notify::FlagOutcome{true});
		expect(blinking(IndicatorLED::RECORD)).to_be_true();
	});

	it("alerts on the sync-scaling LED when the scaling changes", _ {
		still(IndicatorLED::SYNC_SCALING);
		handle(OutcomeKind::SyncScalingChanged);
		expect(blinking(IndicatorLED::SYNC_SCALING)).to_be_true();
	});

	it("closes the loading gate for an import and opens only its own mode again", _ {
		using notify::GateOwner;
		handle(OutcomeKind::GateChanged, notify::GateOutcome{true, GateOwner::FolderImport});
		expect(deluge::ports::view::held_only(deluge::ui::shell::Gesture::Loading)).to_be_true();
		handle(OutcomeKind::GateChanged, notify::GateOutcome{false, GateOwner::FolderImport});
		expect(deluge::ports::view::none_held()).to_be_true();

		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Stuttering});
		handle(OutcomeKind::GateChanged, notify::GateOutcome{false, GateOwner::SampleClaim});
		expect(deluge::ports::view::held_only(deluge::ui::shell::Gesture::Stuttering)).to_be_true();
	});

	it("leaves the output's change unraised under a UI that is not the shell's", _ {
		deluge::ui::scenes::spec::SongFixture song = deluge::ui::scenes::spec::make_synth_song();
		changeRootUI(&sessionView);
		(void)notify::dirty().drain();
		handle(OutcomeKind::ViewFollowUp, notify::FollowUpOutcome{notify::FollowUp::OutputChangedUnderRoot, notify::kNoId});
		expect(notify::dirty().drain().has(notify::Dirty::OutputChanged)).to_be_false();
	});

	it("starts the arranger's follow from the scroll the playback began at", _ {
		deluge::gui::shared_arrangement_follow().playback_started(0);
		handle(OutcomeKind::ViewFollowUp,
		       notify::FollowUpOutcome{notify::FollowUp::ArrangementPlaybackBegan, static_cast<uint32_t>(-48)});
		expect(deluge::gui::shared_arrangement_follow().start_scroll()).to_equal(-48);
		deluge::gui::shared_arrangement_follow().reset();
	});

	it("judges the arranger's follow again at the raise, off with the song's mode off or nothing playing", _ {
		deluge::ui::scenes::spec::SongFixture song = deluge::ui::scenes::spec::make_synth_song();
		deluge::test::make_current(song.song);
		const deluge::ui::scenes::bind::ArrangementNavigation nav{.x_scroll = 0, .x_zoom = 96};
		for (const auto what : {notify::FollowUp::ArrangerFollowReassess, notify::FollowUp::ArrangerFollowReassessAt}) {
			deluge::gui::shared_arrangement_follow().reassess(true, 0, nav);
			expect(on(deluge::gui::shared_arrangement_follow().following())).to_equal(1);
			song.song->persistentView.arrangerAutoScrollModeActive = true;
			handle(OutcomeKind::ViewFollowUp, notify::FollowUpOutcome{what, 0});
			expect(on(deluge::gui::shared_arrangement_follow().following())).to_equal(0);
		}
	});

	it("does nothing with an outcome whose payload is not its kind's", _ {
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::Stuttering});
		still(IndicatorLED::RECORD);
		handle(OutcomeKind::GateChanged);
		handle(OutcomeKind::RecordArmChanged);
		handle(OutcomeKind::ViewFollowUp);
		handle(OutcomeKind::OutputTypeBlink);
		expect(deluge::ports::view::held_only(deluge::ui::shell::Gesture::Stuttering)).to_be_true();
		expect(blinking(IndicatorLED::RECORD)).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(engine_host_outcomes_spec, engine_host_outcomes)
