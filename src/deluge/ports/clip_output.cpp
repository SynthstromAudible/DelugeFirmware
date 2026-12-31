/// @file
/// @brief The current instrument clip's output, as a clip screen changes it.

#include "ports/clip_output.h"

#include "base/error.h"
#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/setting_edit.h"
#include "model/edits/track_edits.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_held.h"
#include "model/session/output_swaps.h"
#include "model/song/song.h"
#include "playback/mode/playback_mode.h"
#include "ports/error_code.h"
#include "processing/sound/sound_instrument.h"
#include "storage/load/preset_acquirer.h"
#include "storage/preset_acquisition.h"
#include "storage/storage_manager.h"
#include "ui/scenes/services/clip_notices.h"
#include "util/functions.h"
#include "util/menu_entry.h"
#include "util/outcome.h"

import std.compat;
import deluge.serialization.value;

namespace deluge::ports {

namespace {

[[nodiscard]] ui::scenes::services::NewInstrumentKind new_instrument_kind(OutputType type, bool is_dx) {
	using ui::scenes::services::NewInstrumentKind;
	if (type == OutputType::KIT) {
		return NewInstrumentKind::Kit;
	}
	return is_dx ? NewInstrumentKind::FmSynth : NewInstrumentKind::Synth;
}

} // namespace

bool begin_new_instrument(OutputType type, bool is_dx, storage::PresetConsumer consumer) {
	InstrumentClip* const clip = getCurrentInstrumentClip();
	const OutputType old_type = clip->output->type;
	// A clip with notes changes to or from a kit only by its own type change, which keeps the notes on drums.
	if (old_type != type && (old_type == OutputType::KIT || type == OutputType::KIT)
	    && InstrumentClip::refusedForNotes(clip, clip->output)) {
		return false;
	}
	const storage::PresetRequest request{
	    .consumer = consumer,
	    .outputType = type,
	    .isDx = is_dx,
	    .oldInstrument = static_cast<Instrument*>(clip->output),
	    .clip = clip,
	};
	// The acquisition may still fail when it runs (no free slot, no memory): its completion says so.
	return storage::load::presetAcquirer.dispatch(request);
}

InstrumentClip* create_new_instrument(InstrumentClip* clip, OutputType type, bool is_dx,
                                      const storage::AcquireResult& acquired) {
	if (acquired.error != Error::NONE) {
		ui::scenes::services::show_error(std::optional{error_code(acquired.error)});
		return nullptr;
	}
	if (acquired.name.empty()) {
		ui::scenes::services::show_no_unused_instrument_number();
		return nullptr;
	}

	const OutputType old_type = clip->output->type;
	// Only a clip screen asks for a new instrument, never the song view.
	const bool replace_whole_track = currentSong->shouldOldOutputBeReplaced(clip, /*from_song_view=*/false);

	ParamManagerForTimeline param_manager;
	Instrument* const instrument = StorageManager::createNewInstrument(type, &param_manager);
	if (instrument == nullptr) {
		ui::scenes::services::show_error(std::optional{error_code(Error::INSUFFICIENT_RAM)});
		return nullptr;
	}
	instrument->setDirPath(getInstrumentFolder(type));
	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E059", "H059");
	clip->backupPresetSlot();
	ui::scenes::services::show_new_instrument(new_instrument_kind(type, is_dx));
	if (type == OutputType::SYNTH) {
		static_cast<SoundInstrument*>(instrument)->setupAsBlankSynth(&param_manager, is_dx);
	}

	// One undo step: the whole track replaced, or the clip alone moved to the new instrument's track. The params are
	// held for the instrument's first clip, which the swap finds them for. A kit on either side swaps the clip for a
	// copy in its place, which what follows touches.
	bridge::hold_params(*instrument, nullptr, &param_manager, true);
	edits::Context ctx{.song = *currentSong, .model = currentSong->project};
	const std::optional<edits::ClipPlace> place = edits::place_of(*currentSong, *clip);
	if (const Error error = replace_whole_track
	                            ? edits::replace_track(ctx, *static_cast<Instrument*>(clip->output), *instrument,
	                                                   edits::kTrackStep, nullptr, false)
	                            : edits::move_clip_to_output(ctx, *clip, *instrument, edits::kTrackStep);
	    error != Error::NONE) {
		ui::scenes::services::show_error(std::optional{error_code(error)}); // the song's pool has the new instrument
		return nullptr;
	}
	clip = static_cast<InstrumentClip*>(edits::clip_at(*currentSong, place));
	if (clip == nullptr) {
		ui::scenes::services::show_error(std::optional{error_code(Error::BUG)});
		return nullptr;
	}

	instrument->editedByUser = true;
	instrument->mightExistOnCard = false;
	if (type == OutputType::KIT) {
		if (old_type == OutputType::KIT) {
			clip->ensureScrollWithinKitBounds();
		}
		else {
			clip->yScroll = 0;
		}
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	model::output_swaps::instrument_changed(setupModelStackWithTimelineCounter(memory, currentSong, clip), instrument);
	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E060", "H060");
	// The views declare the new type's LEDs from what is current.
	outcome::follow_up(base::notify::FollowUp::RewriteViewLeds);
	edits::trackSettingFor(*instrument, "name", serialization::Value::make_text(std::string{acquired.name}));

	if (is_dx) {
		// Site 11 of `ports/menu_entry.cpp`'s table: "DX7 source" on the new FM synth.
		(void)gui::ui::openMenu(clip, /*sourceIndex=*/0, /*performanceView=*/false, /*sessionOrArrangerRoot=*/false,
		                        /*sessionViewRoot=*/false, /*kitGlobalFx=*/false, gui::ui::MenuNode::Dx);
	}
	return clip;
}

bool change_output_type(OutputType type, storage::PresetConsumer consumer) {
	// The LEDs follow from the consumer's completion (`output_swaps::complete_change_output_type_for`): for SYNTH and
	// KIT this returns once dispatched, while the clip still has its old type.
	return model::output_swaps::change_output_type(type, *getCurrentInstrumentClip(), /*do_blink=*/false, consumer,
	                                               /*from_song_view=*/false);
}

bool make_current_clip_active() {
	InstrumentClip* const clip = getCurrentInstrumentClip();
	if (clip->isActiveOnOutput()) {
		return true;
	}
	if (!currentPlaybackMode->isOutputAvailable(getCurrentOutput())) {
		return false;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	getCurrentOutput()->setActiveClip(setupModelStackWithSong(memory, currentSong)->addTimelineCounter(clip));
	return true;
}

} // namespace deluge::ports
