#include "gui/ui/shell_host/engine_host.h"

#include <cstdint>
#include <variant>

#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "board_config.h"
#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_host/host_lister.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host/note_clipboard.h"
#include "gui/ui/shell_host/output_blink.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/ui.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "storage/deserializer.h"
#include "storage/load/instrument_load.h"
#include "storage/load/pattern_io.h"
#include "storage/load/song_loader.h"
#include "storage/storage_manager.h"
#include "util/functions.h"

extern void setUIForLoadedSong(Song* song);
extern void setUIForNewSong(Song* song);
extern void setupBlankSong();

namespace deluge::gui::shell_host {
namespace {

/// The working animation's raise count once the next-song listing raised it: the listing's end takes the animation
/// down only if no other feature has raised it since.
PLACE_SDRAM_BSS uint32_t g_list_animation;

/// @return The lister the next-song listing walks with: it gives the channel to every other lister.
HostLister& nextSongLister() {
	static HostLister lister{HostLister::Role::Yielding};
	return lister;
}

/// @brief The song swap's arm, kept in the UI mode the playback paths also read and write.
class UiModeSwapHost final : public storage::load::SongSwapHost {
public:
	[[nodiscard]] base::notify::ArmState arm_state() const override {
		switch (currentUIMode) {
		case UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_UNARMED:
			return base::notify::ArmState::Unarmed;
		case UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_ARMED:
			return base::notify::ArmState::Armed;
		default:
			// The swap waits on no arm: it has happened, or no load is waiting for one.
			return base::notify::ArmState::NewSongPlaying;
		}
	}
	[[nodiscard]] bool load_held() const override { return Buttons::isButtonPressed(hid::button::LOAD); }
	[[nodiscard]] bool tempo_held() const override { return Buttons::isButtonPressed(hid::button::TEMPO_ENC); }
};

void onArmChanged(base::notify::ArmState state) {
	switch (state) {
	case base::notify::ArmState::Unarmed:
		currentUIMode = UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_UNARMED;
		return;
	case base::notify::ArmState::Armed:
		currentUIMode = UI_MODE_LOADING_SONG_UNESSENTIAL_SAMPLES_ARMED;
		return;
	case base::notify::ArmState::NewSongPlaying:
		currentUIMode = UI_MODE_LOADING_SONG_NEW_SONG_PLAYING;
		return;
	}
}

void onGateChanged(const base::notify::GateOutcome& gate) {
	using base::notify::GateOwner;
	switch (gate.owner) {
	case GateOwner::SongLoad:
	case GateOwner::ClearSong:
		currentUIMode = gate.closed ? UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES : UI_MODE_NONE;
		return;
	case GateOwner::InstrumentLoad:
		if (gate.closed) {
			currentUIMode = UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES;
		}
		// Clear-song and song-load close the same mode: only the load's own is released.
		else if (currentUIMode == UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES) {
			currentUIMode = UI_MODE_NONE;
		}
		return;
	default:
		return;
	}
}

/// @return The walks' lister: refused while the browsers' lister has a job out.
HostLister& walkLister() {
	static HostLister lister{HostLister::Role::Walk};
	return lister;
}

void onFollowUp(const base::notify::FollowUpOutcome& follow) {
	using base::notify::FollowUp;
	switch (follow.what) {
	case FollowUp::EndHeldPresses:
		matrixDriver.noPressesHappening();
		return;
	case FollowUp::ReleaseUis:
		nullifyUIs();
		return;
	case FollowUp::UiForNewSong:
		setUIForNewSong(currentSong);
		return;
	case FollowUp::OutputChangedUnderRoot:
		// Under a browser the screen is the browser's.
		if (getCurrentUI() == &shellHostUI) {
			base::notify::raise(base::notify::Dirty::OutputChanged);
		}
		return;
	case FollowUp::PadsIfClipRoot:
		if (root_shows_audition_pads()) {
			renderingNeededRegardlessOfUI(0, 0xFFFFFFFF);
		}
		return;
	case FollowUp::KnobsOnClip:
		focus_knobs_on(follow.id == base::notify::kNoId || currentSong == nullptr ? nullptr
		                                                                          : currentSong->clipForId(follow.id));
		return;
	default:
		return;
	}
}

} // namespace

void handleOutcome(const base::notify::Outcome& outcome) {
	using base::notify::OutcomeKind;
	switch (outcome.kind) {
	case OutcomeKind::SongReleasing:
		currentUIMode = UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES;
		indicator_leds::setLedState(IndicatorLED::LOAD, false);
		indicator_leds::setLedState(IndicatorLED::BACK, false);
		return;
	case OutcomeKind::SongSwapped:
		// Nothing is under the knobs until the new song's UI is up: the panel stops showing the old song's values.
		indicator_leds::clearKnobIndicatorLevels();
		for (auto led : indicator_leds::modLed) {
			indicator_leds::setLedState(led, false);
		}
		return;
	case OutcomeKind::SongLoaded:
		PadLEDs::doGreyoutInstantly(); // faded out by the new song's first render
		setUIForNewSong(currentSong);
		currentUIMode = UI_MODE_NONE;
		return;
	case OutcomeKind::SongFellBack:
		if (std::get<base::notify::FlagOutcome>(outcome.payload).on) {
			setupBlankSong();
		}
		// The old song survived, its UIs taken down: put its root UI back, or nothing would take input again.
		else if (uiStackEmpty()) {
			setUIForLoadedSong(currentSong);
		}
		return;
	case OutcomeKind::SongArmChanged:
		onArmChanged(std::get<base::notify::ArmOutcome>(outcome.payload).state);
		return;
	case OutcomeKind::GateChanged:
		onGateChanged(std::get<base::notify::GateOutcome>(outcome.payload));
		return;
	case OutcomeKind::ListBegan:
		base::notify::notice_text("Loading", base::notify::Notice::Kind::Working);
		g_list_animation = hid::display::OLED::workingAnimationRaises();
		return;
	case OutcomeKind::ListEnded:
		if (hid::display::OLED::workingAnimationRaises() == g_list_animation) {
			base::notify::notice_kind(base::notify::Notice::Kind::ClearWorking);
		}
		return;
	case OutcomeKind::OutputTypeBlink: {
		const auto& blink = std::get<base::notify::BlinkOutcome>(outcome.payload);
		blink_output_type(
		    static_cast<OutputType>(blink.output_type),
		    blink.clip == base::notify::kNoId || currentSong == nullptr ? nullptr : currentSong->clipForId(blink.clip));
		return;
	}
	case OutcomeKind::ViewFollowUp:
		onFollowUp(std::get<base::notify::FollowUpOutcome>(outcome.payload));
		return;
	default:
		return;
	}
}

bool root_shows_audition_pads() {
	return getRootUI()->toClipMinder() != nullptr;
}

void installEngineHost() {
	base::notify::set_outcome_host(&handleOutcome);
	static UiModeSwapHost swapHost;
	storage::load::songLoader.setLister(nextSongLister());
	storage::load::songLoader.setSwapHost(swapHost);
	deluge::storage::load::instrumentLoad.setLister(walkLister());
	// The pattern loader and saver reach the clip the view shows through these.
	storage::load::set_pattern_io({
	    .read =
	        [](Deserializer& reader, bool overwrite, bool no_scaling, bool preview_only, bool selected_drum_only) {
		        return read_pattern(reader, shown_clip_window(),
		                            {.overwrite = overwrite,
		                             .no_scaling = no_scaling,
		                             .preview_only = preview_only,
		                             .selected_drum_only = selected_drum_only});
	        },
	    .clear = [](bool selected_drum_only) { clear_for_pattern(selected_drum_only); },
	    .write = [](Serializer& writer,
	                bool selected_drum_only) { write_pattern(writer, shown_clip_window(), selected_drum_only); },
	});
}

} // namespace deluge::gui::shell_host
