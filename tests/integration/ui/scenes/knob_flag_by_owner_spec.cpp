// View::notifyParamAutomationOccurred keyed by owner: an automation change arms the display timer only when the knobs
// move its owner (or the sound menu edits it), its owner being an OwnerId and the clip whose override it is, not a
// param manager's address.
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/view.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/owner_key.h"

#include "ui/scenes/menu/context.h"

#include "support/global_guest_menu.h"
#include "support/song_fixture.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

namespace {

namespace menu = deluge::ui::scenes::menu;
namespace spec = deluge::ui::scenes::spec;
using deluge::project::OwnerId;
using deluge::project::OwnerKey;

/// Whether a change to @p owner arms the display timer, from an unarmed one.
bool arms(const OwnerKey& owner) {
	uiTimerManager.unsetTimer(TimerName::DISPLAY_AUTOMATION);
	view.notifyParamAutomationOccurred(owner);
	view.handleParamAutomationNotice(); // the UI routine takes the notice (main #5362)
	const bool armed = uiTimerManager.isTimerSet(TimerName::DISPLAY_AUTOMATION);
	uiTimerManager.unsetTimer(TimerName::DISPLAY_AUTOMATION);
	return armed;
}

} // namespace

// clang-format off
describe knob_flag_by_owner("the automation notice, by owner", ${
	it("arms for the knobs' synth, not for another synth", _ {
		spec::UiStackGuard ui_guard;
		spec::SongFixture fx = spec::make_synth_song();
		SoundInstrument* other = spec::add_session_synth(fx, "1");
		deluge::gui::shell_host::focus_knobs_on(fx.clip, false);
		// Synth B's lane in a clip of its own (any other clip id names another owner's override)
		expect(other->id().has_value()).to_be_true();
		expect(arms(OwnerKey{OwnerId::instrument(other->id().value_or(0)), fx.clip->id() + 1})).to_equal(false);
		expect(arms(OwnerKey{OwnerId::instrument(*fx.instrument->id()), fx.clip->id()})).to_equal(true);
		deluge::gui::shell_host::release_knobs();
	});

	it("arms for the sound menu's kit row in its clip, not for the same drum in another clip", _ {
		spec::UiStackGuard ui_guard;
		spec::GlobalGuestGuard guest_guard;
		spec::SongFixture fx = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(fx);
		deluge::gui::shell_host::release_knobs();
		expect(spec::open_note_mode_over_clip_view(fx, menu::MenuContext::Root::Sound)).to_be_true();
		(void)shellHostUI.timerCallback();
		expect(arms(OwnerKey{OwnerId::drum(*drum->id()), fx.clip->id() + 1})).to_equal(false);
		expect(arms(OwnerKey{OwnerId::drum(*drum->id()), fx.clip->id()})).to_equal(true);
	});
});
// clang-format on

DELUGE_SPEC(knob_flag_by_owner_spec, knob_flag_by_owner)
