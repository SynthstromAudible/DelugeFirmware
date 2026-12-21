#include "storage/load/preset_load_session.h"
#include "base/error.h"
#include "base/notify/outcome.h"
#include "board_config.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_edit.h"
#include "model/edits/track_edits.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/instrument/rendering_drums.h"
#include "model/mod_controllable/delay_type.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/media_pool.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/song_live.h"
#include "model/session/output_swaps.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "project/topology/ids.h"
#include "serialization/value.h"
#include "storage/load/instrument_load.h"
#include "storage/load/preset_load_queries.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
#include "util/outcome.h"
#include "util/string.h"
import std.compat;

namespace deluge::storage::load {

using deluge::base::notify::FollowUp;
using deluge::base::notify::OutcomeKind;

PLACE_SDRAM_DATA PresetLoadSession presetLoadSession{};

void PresetLoadSession::bindInstrument(OutputType type, Instrument* instrument, InstrumentClip* clip) {
	outputType_ = type;
	instrumentToReplace_ = instrument;
	clip_ = clip;
	loadingSynthToKitRow_ = false;
	soundDrumToReplace_ = nullptr;
	row_.reset();
}

void PresetLoadSession::bindSynthToKitRow(Instrument* kit, InstrumentClip* clip, SoundDrum* drum, const NoteRow& row) {
	outputType_ = OutputType::SYNTH;
	instrumentToReplace_ = kit;
	clip_ = clip;
	loadingSynthToKitRow_ = true;
	soundDrumToReplace_ = drum;
	row_ = deluge::bridge::address_of(*clip, row);
}

void PresetLoadSession::begin(bool from_song_view) {
	fromSongView_ = from_song_view;
	initialOutputType_ = instrumentToReplace_->type;
	initialName_ = instrumentToReplace_->name;
	initialDirPath_ = instrumentToReplace_->dirPath;
	if (loadingSynthToKitRow_) {
		initialOutputType_ = outputType_ = OutputType::SYNTH;
		initialName_ = soundDrumToReplace_ != nullptr ? std::string{soundDrumToReplace_->name()} : std::string{};
		initialDirPath_ = "SYNTHS";
	}
	switch (instrumentToReplace_->type) {
	case OutputType::MIDI_OUT:
		initialChannelSuffix_ = static_cast<MIDIInstrument*>(instrumentToReplace_)->channelSuffix;
		[[fallthrough]];
	case OutputType::CV:
		initialChannel_ = static_cast<NonAudioInstrument*>(instrumentToReplace_)->getChannel();
		break;
	case OutputType::AUDIO:
	case OutputType::SYNTH:
	case OutputType::KIT:
	case OutputType::NONE:
		break;
	}
	changedInstrumentForClip_ = false;
	replacedWholeInstrument_ = false;
	static uint32_t serial = 0;
	visit_ = ++serial;
	track_ = instrumentToReplace_->id().transform([](uint32_t id) { return deluge::project::TrackId{id}; });
	if (clip_ != nullptr) {
		clip_->backupPresetSlot();
	}
}

PresetOpening PresetLoadSession::opening(OutputType type) const {
	PresetOpening at;
	const char* const defaultDir = getInstrumentFolder(type);
	std::string searchName;
	if (instrumentToReplace_ != nullptr && instrumentToReplace_->type == type) {
		at.dir = instrumentToReplace_->dirPath;
		searchName = instrumentToReplace_->name;
	}
	else if (loadingSynthToKitRow_ && soundDrumToReplace_ != nullptr) {
		if (!soundDrumToReplace_->name().empty()) {
			at.entered = soundDrumToReplace_->name();
			searchName = soundDrumToReplace_->name();
		}
		at.dir = soundDrumToReplace_->path();
	}
	else if (clip_ != nullptr && type != OutputType::MIDI_OUT) {
		const auto index = static_cast<size_t>(type);
		at.entered = clip_->backedUpInstrumentName[index];
		searchName = clip_->backedUpInstrumentName[index];
		at.dir = clip_->backedUpInstrumentDirPath[index];
	}
	if (at.dir.empty()) {
		at.dir = defaultDir;
	}
	if (!searchName.empty()) {
		at.search_name = searchName + ".XML";
	}
	return at;
}

bool PresetLoadSession::canChangeType(OutputType type) const {
	if (type == outputType_) {
		return false;
	}
	// Switching to or from a kit needs the target clip and output empty. Arranger browsing replaces an output without a
	// target clip; the current clip may belong to another track.
	return !(((outputType_ == OutputType::KIT) || (type == OutputType::KIT))
	         && ((clip_ != nullptr && !clip_->isEmpty()) || !instrumentToReplace_->isEmpty()));
}

bool PresetLoadSession::changeToCv(bool clip_screen) {
	Instrument* newInstrument = nullptr;
	if (clip_ == nullptr) {
		newInstrument = currentSong->changeOutputType(instrumentToReplace_, OutputType::CV,
		                                              deluge::edits::preset_visit_step(visit_));
	}
	else {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip_);
		const std::optional<deluge::edits::ClipPlace> place = clipPlace();
		const deluge::edits::StepOpening visit_step = deluge::edits::preset_visit_step(visit_);
		newInstrument = clip_->changeOutputType(modelStack, OutputType::CV, fromSongView_, &visit_step);
		followClip(place); // a kit replaced swapped the clip for a copy in its place
	}
	if (newInstrument == nullptr) {
		return false;
	}
	// A view that will not show the new instrument at once gets a word of confirmation.
	deluge::outcome::raise(
	    OutcomeKind::InstrumentReplaced,
	    deluge::base::notify::InstrumentOutcome{.clip = clip_ != nullptr ? clip_->id() : deluge::base::notify::kNoId,
		                                        .output = newInstrument->id().value_or(deluge::base::notify::kNoId),
		                                        .how = deluge::base::notify::Replacement::SwitchedToCv,
		                                        .clip_screen = clip_screen});
	return true;
}

void PresetLoadSession::revert() {
	if (!changedInstrumentForClip_ && !replacedWholeInstrument_) {
		return;
	}
	// The visit's step holds all it did; with none (no step could open), its instrument is put back as it was found
	if (undoVisit()) {
		return;
	}
	// A visit that moved the clip off an instrument it shared moves it back, whatever it replaced after: the first
	// instrument stayed in the song with its other clips.
	const bool replaceWhole = replacedWholeInstrument_ && !changedInstrumentForClip_;

	Availability availabilityRequirement{};
	bool oldInstrumentShouldBeReplaced = true;
	if (clip_ != nullptr) {
		oldInstrumentShouldBeReplaced =
		    currentSong->shouldOldOutputBeReplaced(clip_, fromSongView_, &availabilityRequirement);
	}
	else {
		oldInstrumentShouldBeReplaced = true;
		availabilityRequirement = Availability::INSTRUMENT_UNUSED;
	}

	// Replacing the whole instrument, where that is not allowed, is a no-go.
	if (replaceWhole && !oldInstrumentShouldBeReplaced) {
		return;
	}

	bool needToAddInstrumentToSong = false;

	// The song's live instruments first.
	Instrument* initialInstrument =
	    currentSong->getInstrumentFromPresetSlot(initialOutputType_, initialChannel_, initialChannelSuffix_,
		                                         initialName_.c_str(), initialDirPath_.c_str(), false, true);

	if (initialInstrument != nullptr) {
		if (availabilityRequirement == Availability::INSTRUMENT_UNUSED) {
			return;
		}
		if (availabilityRequirement == Availability::INSTRUMENT_AVAILABLE_IN_SESSION
		    && currentSong->doesOutputHaveActiveClipInSession(initialInstrument)) {
			return;
		}
	}
	else {
		needToAddInstrumentToSong = true;

		if (initialOutputType_ == OutputType::MIDI_OUT || initialOutputType_ == OutputType::CV) {
			// A MIDI instrument may be hibernating; otherwise one is made on its channel.
			if (initialOutputType_ == OutputType::MIDI_OUT) {
				initialInstrument = currentSong->grabHibernatingMIDIInstrument(initialChannel_, initialChannelSuffix_);
			}
			if (initialInstrument == nullptr) {
				initialInstrument = StorageManager::createNewNonAudioInstrument(initialOutputType_, initialChannel_,
				                                                                initialChannelSuffix_);
				if (initialInstrument == nullptr) {
					return;
				}
			}
		}
		else {
			// A hibernating synth or kit...
			initialInstrument = currentSong->getInstrumentFromPresetSlot(initialOutputType_, 0, 0, initialName_.c_str(),
			                                                             initialDirPath_.c_str(), true, false);
			if (initialInstrument != nullptr) {
				currentSong->removeInstrumentFromHibernationList(initialInstrument);
			}
			else {
				// ...or off the card. No fileExists() first: it would be a blocking card open on a path the revert
				// reads anyway, on the interaction tier, and the file can vanish between the check and the load, so
				// InstrumentLoad handles a revert whose file is gone. The browser closes now; swapRevert() puts the
				// original back when InstrumentLoad has it, and the gate stays closed until then.
				const std::string filePath = hooks_.revertPath != nullptr
				                                 ? hooks_.revertPath(initialOutputType_, initialDirPath_, initialName_)
				                                 : initialDirPath_ + "/" + initialName_ + ".XML";
				(void)instrumentLoad.request({.commit = true,
				                              .kind = InstrumentLoadRequest::Kind::Revert,
				                              .revert = {.path = filePath,
				                                         .name = initialName_,
				                                         .dirPath = initialDirPath_,
				                                         .outputType = initialOutputType_,
				                                         .clip = clip_,
				                                         .instrumentToReplace = instrumentToReplace_,
				                                         .replaceWhole = replaceWhole,
				                                         .needToAdd = true}});
				return;
			}
			initialInstrument->loadAllAudioFiles(true);
		}
	}

	swapRevert({.outputType = initialOutputType_,
	            .clip = clip_,
	            .instrumentToReplace = instrumentToReplace_,
	            .replaceWhole = replaceWhole,
	            .needToAdd = needToAddInstrumentToSong},
	           initialInstrument);
}

std::optional<deluge::edits::ClipPlace> PresetLoadSession::clipPlace() const {
	return clip_ != nullptr ? deluge::edits::place_of(*currentSong, *clip_) : std::nullopt;
}

void PresetLoadSession::followClip(const std::optional<deluge::edits::ClipPlace>& place) {
	if (clip_ == nullptr || currentSong->clipForId(clip_->id()) != nullptr) {
		return; // no clip, or still listed: nothing was swapped
	}
	if (Clip* const now = deluge::edits::clip_at(*currentSong, place);
	    now != nullptr && now->type == ClipType::INSTRUMENT) {
		clip_ = static_cast<InstrumentClip*>(now);
	}
}

bool PresetLoadSession::undoVisit() {
	const Action* const newest = actionLogger.firstAction[BEFORE];
	const deluge::edits::RunKey run{.key = deluge::edits::MergeKey::PresetVisit, .scope = visit_};
	if (newest == nullptr || !deluge::edits::holds_run(*newest, run) || !track_) {
		return false; // nothing landed in the step, or it was refused: the instrument is put back as it was found
	}
	const std::optional<deluge::edits::ClipPlace> place = clipPlace();
	if (!actionLogger.revert(BEFORE, false, false)) {
		return true; // refused (and noticed): the visit stands as its step, on the preset it landed
	}
	actionLogger.deleteLog(AFTER); // a cancelled visit leaves nothing to redo
	followClip(place);             // a kit replace's undo lists the original clip again in its copy's place
	replacedWholeInstrument_ = false;
	Output* const back = clip_ != nullptr ? clip_->output : currentSong->outputForId(std::to_underlying(*track_));
	if (back != nullptr && back->type != OutputType::AUDIO) {
		instrumentToReplace_ = static_cast<Instrument*>(back);
	}
	return true;
}

void PresetLoadSession::swapRevert(const RevertTarget& target, Instrument* initialInstrument) {
	if (initialInstrument == nullptr) {
		return;
	}

	if (target.replaceWhole) {
		// The instrument has not been added to the song, and this adds it.
		currentSong->replaceInstrument(target.instrumentToReplace, initialInstrument);
		replacedWholeInstrument_ = true;
	}
	else {
		// An instrument not in use in the song yet takes the default velocity over. The clip is not playing in the
		// arranger here (it has no instance there).
		initialInstrument->setDefaultVelocity(target.instrumentToReplace->defaultVelocity);

		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, target.clip);
		(void)target.clip->changeInstrument(modelStack, initialInstrument, nullptr,
		                                    InstrumentRemoval::DELETE_OR_HIBERNATE_IF_UNUSED);
		if (target.needToAdd) {
			currentSong->addOutput(initialInstrument);
		}
		changedInstrumentForClip_ = true;
	}
}

std::string PresetLoadSession::unusedVariation(const std::string& oldName) const {
	// A name ending in a number after its last space (or, with no space, its last underscore) counts on from it;
	// any other name gets " 2".
	int32_t oldNumber = 1;
	std::string newName = oldName;
	size_t numberStart = oldName.size() + 1;
	bool numbered = false;
	size_t delimiter = oldName.rfind(' ');
	if (delimiter == std::string::npos) {
		delimiter = oldName.rfind('_');
	}
	if (delimiter != std::string::npos && delimiter + 1 < oldName.size()) {
		const int32_t number = stringToUIntOrError(oldName.c_str() + delimiter + 1);
		if (number >= 0) {
			oldNumber = number;
			numberStart = delimiter + 1;
			numbered = true;
		}
	}
	if (!numbered) {
		newName.append(" ");
	}
	for (;; ++oldNumber) {
		newName.resize(numberStart);
		newName.append(deluge::string::fromInt(oldNumber + 1));
		if (hooks_.nameListed == nullptr || !hooks_.nameListed(newName)) {
			return newName;
		}
	}
}

InstrumentLoadDecision PresetLoadSession::decide(const InstrumentLoadRequest& request) {
	const InstrumentLoadTarget& target = request.target;
	InstrumentLoadDecision decision{};

	if (!target.hasFile) {
		// A numeric Deluge shows "NONE" for a slot with no file.
		decision.error = Error::FILE_NOT_FOUND;
		decision.done = true;
		return decision;
	}

	if (target.isFolder) {
		decision.done = true;
		return decision;
	}

	if (target.loadingSynthToKitRow) {
		// A kit row's drum is read from the preset's file: an unsaved, in-memory preset has none.
		if (!target.maybeExistsOnCard) {
			decision.error = Error::FILE_NOT_SAVED;
			decision.done = true;
		}
		return decision;
	}

	if (target.existingInstrument == instrumentToReplace_ && !request.clone) {
		// Past a folder's name and back onto the instrument already in place: nothing changes, and no USED.
		decision.done = true;
		return decision;
	}

	Availability availabilityRequirement{};
	bool oldInstrumentShouldBeReplaced = true;
	if (clip_ != nullptr) {
		oldInstrumentShouldBeReplaced =
		    currentSong->shouldOldOutputBeReplaced(clip_, fromSongView_, &availabilityRequirement);
	}
	else {
		oldInstrumentShouldBeReplaced = true;
		availabilityRequirement = Availability::INSTRUMENT_UNUSED;
	}

	// An instrument the song already holds.
	if (!request.clone && target.existingInstrument != nullptr) {
		const bool wasHibernating = currentSong->live.parked.is_parked(*target.existingInstrument);

		if (availabilityRequirement == Availability::INSTRUMENT_UNUSED) {
			if (!wasHibernating) {
				decision.error = Error::PRESET_IN_USE;
				decision.done = true;
				return decision;
			}
		}
		else if (availabilityRequirement == Availability::INSTRUMENT_AVAILABLE_IN_SESSION) {
			if (!wasHibernating && currentSong->doesOutputHaveActiveClipInSession(target.existingInstrument)) {
				decision.error = Error::PRESET_IN_USE;
				decision.done = true;
				return decision;
			}
		}

		// Ours: a clip that is its instrument's only one changing to an instrument with an inactive clip.
		decision.reuse = target.existingInstrument;
		decision.wasHibernating = wasHibernating;
		decision.shouldReplaceWhole = oldInstrumentShouldBeReplaced && wasHibernating;
		decision.needToAdd = wasHibernating;
		return decision;
	}

	// Off the card -- a clone always.
	if (request.clone) {
		decision.clonedName = unusedVariation(target.name);
	}
	decision.shouldReplaceWhole = oldInstrumentShouldBeReplaced;
	decision.needToAdd = true;
	return decision;
}

Error PresetLoadSession::swapInstrument(const InstrumentLoadRequest& /*request*/,
                                        const InstrumentLoadDecision& decision, Instrument* newInstrument) {
	if (decision.wasHibernating) {
		currentSong->removeInstrumentFromHibernationList(newInstrument);
	}

	if (decision.shouldReplaceWhole) {
		// The instrument has not been added to the song, and this adds it: one undo step for the visit's replaces
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		const std::optional<deluge::edits::ClipPlace> place = clipPlace();
		if (const Error error = deluge::edits::replace_track(ctx, *instrumentToReplace_, *newInstrument,
		                                                     deluge::edits::preset_visit_step(visit_));
		    error != Error::NONE) {
			return error; // the pool has the new instrument
		}
		followClip(place); // a kit on either side swapped the clip for a copy in its place
		replacedWholeInstrument_ = true;
	}
	else {
		// An instrument not in use in the song yet takes the default velocity over. The clip is not playing in the
		// arranger here (it has no instance there).
		newInstrument->setDefaultVelocity(instrumentToReplace_->defaultVelocity);
		// The clip alone moves to the new instrument's track, in the visit's step
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		const std::optional<deluge::edits::ClipPlace> place = clipPlace();
		if (const Error error = deluge::edits::move_clip_to_output(ctx, *clip_, *newInstrument,
		                                                           deluge::edits::preset_visit_step(visit_));
		    error != Error::NONE) {
			return error; // the pool has a new instrument
		}
		followClip(place); // a kit on either side swapped the clip for a copy in its place
		changedInstrumentForClip_ = true;
	}
	// Its timeline counter is the clip: the copy, when a kit swapped it
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip_);

	// An old instrument the swap deleted leaves the listing too.
	if (!isOnOutputList(instrumentToReplace_, currentSong->live.media.first_output)
	    && !currentSong->live.parked.is_parked(*instrumentToReplace_) && hooks_.instrumentGone != nullptr) {
		hooks_.instrumentGone(instrumentToReplace_);
	}

	if (clip_ != nullptr) {
		deluge::model::output_swaps::instrument_changed(modelStack, newInstrument);
		deluge::outcome::follow_up(FollowUp::PadsIfClipRoot);
	}
	else {
		currentSong->instrumentSwapped(newInstrument);
		Clip* const active = newInstrument->getActiveClip();
		deluge::outcome::follow_up(FollowUp::KnobsOnClip,
		                           active != nullptr ? active->id() : deluge::base::notify::kNoId);
	}

	instrumentToReplace_ = newInstrument;
	// The loaded preset's delays: types a file saved without worked out, reserves set, now it is in the song.
	deluge::model::settleLoadedDelays(*currentSong);
	deluge::outcome::raise(OutcomeKind::LoadEnded,
	                       deluge::outcome::document(deluge::base::notify::Document::Instrument));
	return Error::NONE;
}

Error PresetLoadSession::swapKitRow(const InstrumentLoadRequest& request, SoundDrum* newDrum) {
	auto* const kitToLoadFor = static_cast<Kit*>(instrumentToReplace_);
	SoundDrum* const oldDrum = soundDrumToReplace_;

	newDrum->set_path(request.target.dirPath);

	// Steal the param manager that loading backed up, so its emptied backup entry leaves the song. Take it out of
	// the backups first: setDrum() backs up the old param manager, which can move the backups around.
	ParamManagerForTimeline paramManager;
	// The old drum stays where it was when the row is gone or the params are not there; the new one never reached the
	// kit.
	const bool row_held = row_ && deluge::bridge::row_at(*currentSong, *row_) != nullptr;
	if (!row_held || deluge::bridge::held_params(newDrum, clip_, &paramManager) == nullptr) {
		deluge::bridge::drop_held_params(newDrum);
		AudioEngine::retire(newDrum);
		return row_held ? Error::FILE_CORRUPTED : Error::BUG;
	}

	kitToLoadFor->addDrum(newDrum);
	// The name lives in the DocDrum addDrum just bound: the real on-card name, from the snapshot, so it cannot pick up
	// whatever the user has since scrolled onto.
	deluge::edits::laneSettingFor(*newDrum, "name",
	                              deluge::serialization::Value::make_text(std::string{request.target.name}));

	// The row's stack, built now the drum is in the kit
	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* modelStackWithNoteRow = deluge::bridge::row_stack_at(modelStackMemory, *currentSong, *row_);
	NoteRow* const noteRow = modelStackWithNoteRow->getNoteRow();
	noteRow->stopCurrentlyPlayingNote(modelStackWithNoteRow);
	// The old param manager is backed up, so it goes with the old drum below rather than leaking.
	noteRow->setDrum(newDrum, kitToLoadFor, modelStackWithNoteRow, clip_, &paramManager, true);

	// Every clip of the kit shares the drum: each row on the old one moves to the new one (cloning its param manager
	// from the row above), or it would point at the old drum once that is retired.
	if (oldDrum != nullptr) {
		for (InstrumentClip* clip : InstrumentClips::everywhere(currentSong)) {
			if (clip->output != kitToLoadFor) {
				continue;
			}
			for (int32_t i = 0; i < std::ssize(clip->noteRows); i++) {
				NoteRow* thisNoteRow = &clip->noteRows[i];
				if (thisNoteRow->drum != oldDrum) {
					continue;
				}
				alignas(ModelStackWithAutoParam) char otherModelStackMemory[MODEL_STACK_MAX_SIZE];
				ModelStackWithNoteRow* otherModelStackWithNoteRow =
				    deluge::bridge::row_stack_of(otherModelStackMemory, *currentSong, *clip, *thisNoteRow);
				thisNoteRow->stopCurrentlyPlayingNote(otherModelStackWithNoteRow);
				thisNoteRow->setDrum(newDrum, kitToLoadFor, otherModelStackWithNoteRow, clip_, nullptr, true);
			}
		}

		// Nothing references the old drum now, so it goes.
		kitToLoadFor->renderingDrums.remove(oldDrum);
		kitToLoadFor->removeDrum(oldDrum);
		deluge::bridge::drop_held_params(oldDrum);
		oldDrum->wontBeRenderedForAWhile();
		// Out of the kit for good: the render's let-go of the drum must not write back into the kit's renderingDrums,
		// which may be freed by then (SoundDrum::setSkippingRendering skips a null kit). Erased again first: a
		// sequencer note-on between the first erase and here puts the drum back.
		kitToLoadFor->renderingDrums.remove(oldDrum);
		oldDrum->kit = nullptr;
		AudioEngine::retire(oldDrum);
	}

	soundDrumToReplace_ = newDrum;
	kitToLoadFor->select_drum(newDrum);
	kitToLoadFor->beenEdited();
	// The loaded preset's delays: types a file saved without worked out, reserves set, now it is in the song.
	deluge::model::settleLoadedDelays(*currentSong);
	// The view may still have the old drum cached as its knobs' owner, and gold knobs turned while the browser is open
	// go straight to it.
	deluge::outcome::follow_up(FollowUp::KnobsOnClip, clip_ != nullptr ? clip_->id() : deluge::base::notify::kNoId);
	return Error::NONE;
}

} // namespace deluge::storage::load
