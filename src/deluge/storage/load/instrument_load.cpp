/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "storage/load/instrument_load.h"
#include "base/error.h"
#include "storage/browse/walks/walk_listing.h"
#include "storage/load/cancel_result.h"

#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "io/midi/mapping_index_stale.h"
#include "model/edits/edit.h"
#include "model/edits/preview_scope.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_edit.h"
#include "model/edits/track_edits.h"
#include "model/instrument/instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/project_bridge/param_held.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "processing/engines/audio_engine.h"
#include "runtime/app_loop.h"
#include "storage/directory_open.h"
#include "storage/load/preset_acquirer.h"
#include "storage/load/preset_load_session.h"
#include "storage/preset_acquisition.h"
#include "storage/storage_manager.h"
#include "util/outcome.h"

import std.compat;
import deluge.base.numeric.int_limits;
import deluge.serialization.value;

// Transitional, removed by B: an instrument's preset reads from its Value tree, as the legacy load does, until B.
using deluge::storage::load::PresetAcquirer;
using deluge::storage::load::presetAcquirer;

namespace deluge::storage::load {

InstrumentLoad instrumentLoad{};

namespace {

using deluge::base::notify::Document;
using deluge::base::notify::FollowUp;
using deluge::base::notify::GateOutcome;
using deluge::base::notify::GateOwner;
using deluge::base::notify::OutcomeKind;
using Kind = InstrumentLoadRequest::Kind;

void closeGate() {
	deluge::outcome::raise(OutcomeKind::GateChanged, GateOutcome{true, GateOwner::InstrumentLoad});
}

void openGate() {
	deluge::outcome::raise(OutcomeKind::GateChanged, GateOutcome{false, GateOwner::InstrumentLoad});
}

/// Whether @p request creates a new Instrument (a new instrument, new track or clone).
bool isCreation(const InstrumentLoadRequest& request) {
	return request.kind == Kind::Acquire && deluge::storage::isCreationConsumer(request.preset.consumer);
}

/// Whether @p request is one a newer request may not cancel or replace: a creation, the browser's exit revert, or a
/// device definition.
bool neverSuperseded(const InstrumentLoadRequest& request) {
	return isCreation(request) || request.kind == Kind::Revert || request.kind == Kind::MidiDefinition;
}

/// Whether @p a and @p b are preset turns of one gesture on one output: the same consumer, clip and instrument.
bool sameTurnTarget(const deluge::storage::PresetRequest& a, const deluge::storage::PresetRequest& b) {
	return deluge::storage::isNavigateConsumer(a.consumer) && a.consumer == b.consumer && a.clip == b.clip
	       && a.oldInstrument == b.oldInstrument;
}

/// Whether @p request is a preset turn on the output @p other (a turn queued, or in flight) was made on.
bool turnsTheSameOutput(const InstrumentLoadRequest& request, const InstrumentLoadRequest& other) {
	return request.kind == Kind::Acquire && other.kind == Kind::Acquire && sameTurnTarget(request.preset, other.preset);
}

/// Whether a request is a plain commit of the file @p active is already loading, and so promotes it.
bool promotes(const InstrumentLoadRequest& request, const InstrumentLoadRequest& active) {
	return request.kind == Kind::Browse && active.kind == Kind::Browse && request.commit && !request.clone
	       && !active.commit && !active.clone && request.target.path == active.target.path;
}

} // namespace

LoadTicket InstrumentLoad::request(const InstrumentLoadRequest& request) {
	if (currentSong == nullptr) {
		// A stopped song load has let the old song go and the new one is not current yet: there is no song for a
		// load to be asked under, and one that started now would read the next song's clips with this one's pointers.
		return {};
	}
	if (const std::optional<InstrumentLoadRequest>& queued = coalescer_.queued();
	    queued.has_value() && neverSuperseded(*queued)) {
		// A queued creation, revert or definition is never replaced: superseding the middle of three quick new-track
		// presses would lose a track, and superseding a revert would leave the clip on what the user backed out of.
		// What comes after it is refused, and the gesture kept is the one the user made first.
		return {};
	}
	const LoadTicket ticket{.generation = nextGeneration_};
	nextGeneration_ = (nextGeneration_ == base::numeric::kMaxOf<uint32_t>) ? 1 : nextGeneration_ + 1;
	if (phase_ != Phase::Idle && promotes(request, active_)) {
		// Select on the file a scroll-load is already loading: that load becomes the commit, rather than start again.
		// It is the commit's load now, so the scroll-load's ticket no longer names it.
		active_.commit = true;
		active_.completion = request.completion;
		active_.generation = ticket.generation;
		coalescer_.clear_queued();
		closeGate();
		return ticket;
	}
	if (request.commit) {
		closeGate();
	}
	InstrumentLoadRequest ticketed = request;
	ticketed.generation = ticket.generation;
	ticketed.songGeneration = deluge::songGeneration();
	// Main's detents pile up only while `doPresetNavigation` runs for the same output; behind anything else (a new
	// track, a change of type, another output's turn) its turn arrives on its own and moves one preset.
	ticketed.preset.behindLoad =
	    coalescer_.in_flight() && phase_ != Phase::Idle && turnsTheSameOutput(ticketed, active_);
	if (const std::optional<InstrumentLoadRequest>& queued = coalescer_.queued();
	    queued.has_value() && turnsTheSameOutput(ticketed, *queued)) {
		// A turn made while the one before it waits behind a load moves on by both, as main's detents pile up in the
		// encoder until `doPresetNavigation` takes them all: replacing the queued turn would lose its detents.
		ticketed.preset.offset += queued->preset.offset;
		ticketed.preset.behindLoad = queued->preset.behindLoad;
		if (ticketed.preset.offset == 0) {
			// Turned back to where the load in flight is going: that load is the one wanted.
			coalescer_.clear_queued();
			return ticket;
		}
	}
	if (!coalescer_.request(ticketed)) {
		// Queued: the load in flight is cancelled at its next phase boundary, unless it is a creation.
		deluge::runtime::appLoop.request(jobId);
		return ticket;
	}
	start(coalescer_.current());
	routine();
	// The run above may have been made outside the loop's pass, where a time it asked for wakes nothing.
	deluge::runtime::appLoop.request(jobId);
	return ticket;
}

deluge::storage::CancelResult InstrumentLoad::cancel(LoadTicket ticket) {
	if (!ticket.accepted()) {
		return deluge::storage::CancelResult::Stale;
	}
	if (const std::optional<InstrumentLoadRequest>& queued = coalescer_.queued();
	    queued.has_value() && queued->generation == ticket.generation) {
		if (neverSuperseded(*queued)) {
			return deluge::storage::CancelResult::Refused;
		}
		const bool queuedCommit = queued->commit;
		coalescer_.clear_queued();
		if (phase_ != Phase::Idle && !neverSuperseded(active_)) {
			// The load in flight was to be dropped for this one at its next phase boundary, so it goes with it:
			// cancelling the newest of a fast scroll leaves none of it loading.
			pileOrigin_.reset();
			dropActive();
		}
		// A queued commit closed the gate as it was asked for; only a commit still in flight keeps it closed.
		if (queuedCommit && !(phase_ != Phase::Idle && active_.commit)) {
			openGate();
		}
		cancellations_++;
		return deluge::storage::CancelResult::Cancelled;
	}
	if (phase_ == Phase::Idle || active_.generation != ticket.generation) {
		return deluge::storage::CancelResult::Stale;
	}
	if (neverSuperseded(active_)) {
		return deluge::storage::CancelResult::Refused;
	}
	if (coalescer_.queued().has_value()) {
		return deluge::storage::CancelResult::Stale; // a newer request has replaced it, and drops it at its next phase
		                                             // boundary
	}
	// Where a navigate's walk landed is not where the clip is any more: the next navigate walks on from the clip.
	pileOrigin_.reset();
	cancellations_++;
	dropActive();
	return deluge::storage::CancelResult::Cancelled;
}

void InstrumentLoad::cancelBrowserLoads() {
	const std::optional<InstrumentLoadRequest>& queued = coalescer_.queued();
	if (queued.has_value() && queued->kind == Kind::Browse) {
		coalescer_.clear_queued();
	}
	if (phase_ == Phase::Idle || active_.kind != Kind::Browse) {
		return;
	}
	// An acquisition queued behind the browser's load still runs.
	dropActive();
}

void InstrumentLoad::dropActive() {
	const bool commit = active_.commit;
	// Releases the staging and drops the sample load before stepSamples() can tick it again, so a load cancelled
	// here never reaches the failed-load path, which keeps a partial Instrument and shows a card error.
	abandon();
	phase_ = Phase::Idle;
	if (commit) {
		openGate();
	}
	std::optional<InstrumentLoadRequest> next = coalescer_.complete();
	if (next.has_value()) {
		start(*next);
		deluge::runtime::appLoop.request(jobId);
	}
}

void InstrumentLoad::routine() {
	tickWalkHere();
	if (phase_ == Phase::Idle && currentSong != nullptr && currentSong->blankPresetPending) {
		// A blank song asks for its first preset here, on this tier: its builder runs before any tier exists (boot) or
		// before the song it builds is current (clear-song), so neither can ask. Cleared first: request() runs a pass
		// of its own.
		currentSong->blankPresetPending = false;
		(void)request({.kind = Kind::Acquire,
		               .preset = {.consumer = deluge::storage::PresetConsumer::BlankSongPreset,
		                          .outputType = OutputType::SYNTH}});
	}
	while (step()) {}
	armNextRun();
}

void InstrumentLoad::armNextRun() {
	using deluge::runtime::appLoop;
	if (walkUnticked_) {
		appLoop.request(jobId);
		return;
	}
	uint64_t next = deluge::runtime::kNever;
	if (walkRunning_) {
		// Every walk waits only on its lister's directory open, whose answer raises WAKE_STORAGE and wakes the job.
		// This deadline is a watchdog only: the run that finds the open's stall bound over.
		const uint64_t deadline = lister_->waitDeadlineUs();
		next = (deadline != deluge::runtime::kNever) ? deadline
		                                             : deluge::runtime::nowUs() + deluge::storage::kDirectoryStallUs;
	}
	if ((phase_ == Phase::Stage || phase_ == Phase::MidiDef) && stagingOpen_) {
		next = std::min(next, StorageManager::stagingNextRunUs(staging_));
	}
	if (phase_ == Phase::Samples && load_.has_value()) {
		next = std::min(next, load_->nextTickUs());
	}
	if (next == 0) {
		appLoop.request(jobId);
	}
	else if (next != deluge::runtime::kNever) {
		appLoop.requestAt(jobId, next);
	}
}

bool InstrumentLoad::acquisitionInFlight() const {
	const std::optional<InstrumentLoadRequest>& queued = coalescer_.queued();
	return (phase_ != Phase::Idle && active_.kind == Kind::Acquire)
	       || (queued.has_value() && queued->kind == Kind::Acquire);
}

void InstrumentLoad::start(const InstrumentLoadRequest& request) {
	active_ = request;
	decision_ = {};
	newInstrument_ = nullptr;
	newDrum_ = nullptr;
	acquired_ = {};
	walk_ = {};
	walkBegun_ = false;
	walkStarted_ = false;
	if (active_.commit) {
		closeGate();
	}
	// A revert and a definition know their file already: they read it straight away.
	phase_ = (active_.kind == Kind::Acquire)          ? Phase::Walk
	         : (active_.kind == Kind::Revert)         ? Phase::Stage
	         : (active_.kind == Kind::MidiDefinition) ? Phase::MidiDef
	                                                  : Phase::Decide;
}

bool InstrumentLoad::pileQueued() const {
	const std::optional<InstrumentLoadRequest>& queued = coalescer_.queued();
	return queued.has_value() && queued->preset.behindLoad && turnsTheSameOutput(*queued, active_);
}

bool InstrumentLoad::supersede() {
	const bool commit = active_.commit;
	abandon();
	supersessions_++;
	if (commit) {
		openGate();
	}
	start(*coalescer_.complete());
	return true;
}

bool InstrumentLoad::step() {
	// A load asked for under another song names that song's clips and instruments, and the song has been let go: a
	// load or clear freed it, or a swap took it out of play. It is dropped as a cancelled one is, creations included,
	// and what it parsed is deleted, never having been added to a song.
	if (phase_ != Phase::Idle && active_.songGeneration != deluge::songGeneration()) {
		pileOrigin_.reset();
		dropActive();
		return phase_ != Phase::Idle;
	}
	// A newer request cancels this one at a phase boundary. The swap runs in one pass, so it never is one; a walk's is
	// once it has landed (stepWalk()).
	// Main's `doPresetNavigation` reads the landed preset's document before it takes the detents that piled up behind
	// it, so a turn queued behind a navigate of its own output waits out the document: one that fails to load ends the
	// navigation with its error, and the detents arrive as a turn of their own.
	const std::optional<InstrumentLoadRequest>& queued = coalescer_.queued();
	const bool pileWaitsForDocument = phase_ == Phase::Stage && pileQueued();
	if ((phase_ == Phase::Stage || phase_ == Phase::Samples) && queued.has_value() && !neverSuperseded(active_)
	    && !pileWaitsForDocument) {
		return supersede();
	}
	switch (phase_) {
	case Phase::Idle:
		return false;
	case Phase::Decide:
		return stepDecide();
	case Phase::Walk:
		return stepWalk();
	case Phase::Stage:
		return stepStage();
	case Phase::Parse:
		return stepParse();
	case Phase::Samples:
		return stepSamples();
	case Phase::Swap:
		return stepSwap();
	case Phase::MidiDef:
		return stepMidiDef();
	}
	return false;
}

bool InstrumentLoad::stepDecide() {
	decision_ = presetLoadSession.decide(active_);
	if (decision_.done) {
		return finish(decision_.error);
	}
	phase_ = (decision_.reuse != nullptr) ? Phase::Swap : Phase::Stage;
	return true;
}

bool InstrumentLoad::stepWalk() {
	if (walkRunning_) {
		return false; // a walk is out, perhaps an abandoned load's: nothing new is queued until it ends
	}
	if (!walkStarted_) {
		if (!walkBegun_) {
			walkBegun_ = true;
			// Whatever this request is, the landing before it is only ever moved on from by it.
			std::optional<deluge::storage::NavigationPile> landing = std::exchange(pileOrigin_, std::nullopt);
			// The gesture's card-free prologue, as the request starts: a request superseded while queued never runs it.
			if (!presetAcquirer.begin(active_.preset, &walk_)) {
				return finish(Error::NONE, false);
			}
			if (walk_.walk == deluge::storage::AcquireWalk::Navigate && active_.preset.behindLoad) {
				// Main's `doPresetNavigation` moves one preset on whatever the turn, then by every detent that piled up
				// while it read and loaded: the detents of a turn made behind one of the same output, moved from where
				// that one landed. With no landing (that turn failed, or was cancelled) they are a turn of their own,
				// from the clip's own instrument.
				walk_.pile = std::move(landing);
			}
			// Counted for song-preview-ab: an acquisition that runs, not one coalesced away.
			PresetAcquirer::countRun();
		}
		walkOut_ = walk_;
		// Every kind runs here, on the interaction tier, a whole folder at a time through the walks' lister: the
		// Unlaunched search through PresetWalk, the slot name through SlotNameScan, the preset turn through
		// PresetNavigation, and the change-type through ConfirmPreset. Nothing is dispatched.
		walkRunning_ = true;
		walkStarted_ = true;
		beginWalkHere();
		return false;
	}

	// The walk has landed.
	const bool navigate = walk_.walk == deluge::storage::AcquireWalk::Navigate;
	if (navigate && walked_.error != Error::NONE) {
		// Main's `doPresetNavigation` returns the error, which is shown, before the detents that piled up meanwhile
		// arrive as a turn of their own: a turn queued behind this one starts after it, from the clip's own instrument.
		return finish(walked_.error);
	}
	if (navigate) {
		pileOrigin_ = navigation_.landing();
		echoNavigation();
	}
	if (coalescer_.queued().has_value() && !neverSuperseded(active_)) {
		return supersede();
	}
	if (walked_.error != Error::NONE) {
		return finish(walked_.error);
	}
	if (walk_.walk == deluge::storage::AcquireWalk::UnusedSlot) {
		acquired_.name = walked_.name; // a name, and nothing to load
		return finish(Error::NONE);
	}
	acquired_.instrument = walked_.existing;
	acquired_.alreadyInSong = walked_.existing != nullptr && walked_.alreadyInSong;
	acquired_.wasHibernating = walked_.existing != nullptr && !walked_.alreadyInSong;
	if (acquired_.alreadyInSong) {
		return finish(Error::NONE);
	}
	if (acquired_.wasHibernating) {
		beginSampleLoad(*walked_.existing);
		phase_ = Phase::Samples;
		return true;
	}
	phase_ = Phase::Stage;
	return true;
}

void InstrumentLoad::tickWalkHere() {
	if (!walkRunning_) {
		return;
	}
	// Driven from HERE, not from stepWalk(), and that is not a detail. abandon() relies on the invariant "a walk
	// still out ends on its own", and a walk on this tier has no driver but routine(). cancel() and supersede()
	// set phase_ = Idle while a walk is out, and step() returns at Phase::Idle without ever reaching stepWalk(),
	// so a walk ticked only from there would be stranded: walkRunning_ stays true and every later walk queues
	// behind a search nobody is advancing.
	walkUnticked_ = false;
	bool waiting = false;
	switch (walkOut_.walk) {
	case deluge::storage::AcquireWalk::UnusedSlot:
		waiting = slot_scan_.tick();
		break;
	case deluge::storage::AcquireWalk::Navigate:
		waiting = navigation_.tick();
		break;
	case deluge::storage::AcquireWalk::Confirm:
		waiting = confirm_.tick();
		break;
	default:
		waiting = walk_machine_.tick();
		break;
	}
	if (waiting) {
		return;
	}
	finishWalkHere();
	walkRunning_ = false;
}

void InstrumentLoad::beginWalkHere() {
	walkUnticked_ = true;
	if (walkOut_.walk == deluge::storage::AcquireWalk::UnusedSlot) {
		// Counted for the preset-load gate (AQ-SLOT): a walk begun.
		slotScans_++;
		slot_scan_.arm(*lister_, walkOut_.dirPath, walkOut_.outputType);
		return;
	}
	if (walkOut_.walk == deluge::storage::AcquireWalk::Navigate) {
		// Counted for the preset-load gate (AQ-NAV-TIER): a walk begun.
		navigationsRun_++;
		navigation_.arm(*lister_, walkOut_);
		return;
	}
	if (walkOut_.walk == deluge::storage::AcquireWalk::Confirm) {
		// Counted for the preset-load gate (AQ-CHANGE-TIER): a walk begun.
		confirmsRun_++;
		confirm_.arm(*lister_, walkOut_);
		return;
	}
	walk_machine_.arm(*lister_, walkOut_.dirPath, walkOut_.includeSong && currentSong != nullptr, walkOut_.outputType,
	                  walkOut_.availability);
}

namespace {

/// @return What @p result says the walk found, or the error it ended with.
AcquireSnapshot snapshotOf(const std::expected<deluge::storage::browse::WalkHit, Error>& result) {
	AcquireSnapshot found{};
	if (!result.has_value()) {
		found.error = result.error();
		return found;
	}
	const deluge::storage::browse::WalkHit& hit = *result;
	found.existing = hit.instrument;
	found.alreadyInSong = hit.inSong;
	found.name =
	    hit.instrument != nullptr ? std::string{hit.instrument->name} : hit.fileName.substr(0, hit.fileName.rfind('.'));
	found.dirPath = hit.dir;
	found.path = hit.dir + "/" + hit.fileName;
	return found;
}

} // namespace

void InstrumentLoad::finishWalkHere() {
	if (walkOut_.walk == deluge::storage::AcquireWalk::UnusedSlot) {
		// A name, or the error, and nothing to load.
		AcquireSnapshot found{};
		const auto result = slot_scan_.result();
		if (result.has_value()) {
			found.name = *result;
		}
		else {
			found.error = result.error();
		}
		walked_ = std::move(found);
		return;
	}
	if (walkOut_.walk == deluge::storage::AcquireWalk::Navigate) {
		walked_ = snapshotOf(navigation_.result());
		return;
	}
	if (walkOut_.walk == deluge::storage::AcquireWalk::Confirm) {
		walked_ = snapshotOf(confirm_.result());
		return;
	}
	walked_ = snapshotOf(walk_machine_.result());
}

void InstrumentLoad::echoNavigation() {
	if (walk_.blink) {
		deluge::outcome::raise(
		    OutcomeKind::OutputTypeBlink,
		    deluge::base::notify::BlinkOutcome{static_cast<uint8_t>(walk_.outputType), deluge::base::notify::kNoId});
	}
	// Only a clip's screen names the landed preset (walk_candidate); a track's shows its own until the swap.
	echoed_ = active_.preset.clip != nullptr;
	if (echoed_) {
		raiseUnderRoot();
	}
}

void InstrumentLoad::raiseUnderRoot() {
	// Under a browser the screen is the browser's: the clip's screen draws the candidate as the browser closes, and a
	// repaint now would restart the browser's scrolling text. The engine host tells the two apart.
	deluge::outcome::follow_up(FollowUp::OutputChangedUnderRoot);
}

const AcquireSnapshot* InstrumentLoad::walk_candidate(const InstrumentClip* clip) const {
	const bool landed = phase_ != Phase::Idle && echoed_ && active_.kind == Kind::Acquire;
	return landed && clip != nullptr && active_.preset.clip == clip ? &walked_ : nullptr;
}

StorageManager::StagedOpen InstrumentLoad::stage(const char* path, const char* firstTagName, const char* altTagName) {
	if (!stagingOpen_) {
		// Counted for the preset-load gate (PL-TIER, AQ-TIER): a document read.
		documentReads_++;
		stagingOpen_ = true;
	}
	const StorageManager::StagedOpen opened =
	    StorageManager::openDocumentStagedTree(path, firstTagName, altTagName, &staging_, document_);
	if (opened == StorageManager::StagedOpen::Failed) {
		releaseStaging();
	}
	return opened;
}

void InstrumentLoad::releaseStaging() {
	if (!stagingOpen_) {
		return;
	}
	StorageManager::releaseStaging(&staging_);
	document_.release();
	stagingOpen_ = false;
}

OutputType InstrumentLoad::outputTypeToParse() const {
	if (active_.kind == Kind::Acquire) {
		return walk_.outputType;
	}
	if (active_.kind == Kind::Revert) {
		return active_.revert.outputType;
	}
	return active_.target.loadingSynthToKitRow ? OutputType::SYNTH : presetLoadSession.outputType();
}

bool InstrumentLoad::stepStage() {
	const char* firstTagName = nullptr;
	const char* altTagName = nullptr;
	StorageManager::instrumentDocumentTags(outputTypeToParse(), &firstTagName, &altTagName);
	const std::string& path = (active_.kind == Kind::Acquire)  ? walked_.path
	                          : (active_.kind == Kind::Revert) ? active_.revert.path
	                                                           : active_.target.path;
	switch (stage(path.c_str(), firstTagName, altTagName)) {
	case StorageManager::StagedOpen::Deferred:
		return false;
	case StorageManager::StagedOpen::Failed:
		return finish(Error::FILE_CORRUPTED);
	case StorageManager::StagedOpen::Opened:
		phase_ = Phase::Parse;
		return true;
	}
	return false;
}

void InstrumentLoad::beginSampleLoad(Instrument& instrument) {
	// Counted for the preset-load gate (PL-TIER, AQ-TIER): a sample load.
	sampleLoads_++;
	deluge::outcome::raise(OutcomeKind::LoadBegan, deluge::outcome::document(Document::Instrument));
	load_.emplace(deluge::storage::AsyncSampleLoad::forOutput(instrument, nullptr));
}

bool InstrumentLoad::stepParse() {
	Error error = Error::NONE;
	const bool acquire = active_.kind == Kind::Acquire;
	const bool revert = active_.kind == Kind::Revert;
	std::string name = acquire ? walked_.name : revert ? active_.revert.name : active_.target.name;
	std::string dirPath = acquire ? walked_.dirPath : revert ? active_.revert.dirPath : active_.target.dirPath;
	if (!acquire && active_.target.loadingSynthToKitRow) {
		error = StorageManager::parseSynthDrumDocument(document_, currentSong, presetLoadSession.clip(), &newDrum_);
	}
	else {
		InstrumentClip* clip = acquire ? nullptr : revert ? active_.revert.clip : presetLoadSession.clip();
		error = StorageManager::parseInstrumentDocument(document_, currentSong, clip, outputTypeToParse(), false,
		                                                &newInstrument_, &name, &dirPath);
	}
	releaseStaging();
	if (error != Error::NONE) {
		// The parse deleted what it had made.
		newInstrument_ = nullptr;
		newDrum_ = nullptr;
		return finish(error);
	}
	if (active_.clone) {
		deluge::edits::trackSettingFor(*newInstrument_, "name",
		                               deluge::serialization::Value::make_text(std::string{decision_.clonedName}));
		newInstrument_->editedByUser = true;
	}

	if (newDrum_ != nullptr) {
		// Counted for the preset-load gate (PL-TIER): a sample load.
		sampleLoads_++;
		deluge::outcome::raise(OutcomeKind::LoadBegan, deluge::outcome::document(Document::Instrument));
		load_.emplace(deluge::storage::AsyncSampleLoad::forDrum(*newDrum_, nullptr));
	}
	else {
		if (acquire) {
			// Main's `doPresetNavigation` takes the detents that piled up once the document is read, before
			// `loadAllAudioFiles`: the preset turned past never loads its samples.
			if (pileQueued()) {
				return supersede();
			}
			acquired_.instrument = newInstrument_;
			acquired_.loadedFromFile = true;
		}
		beginSampleLoad(*newInstrument_);
	}
	phase_ = Phase::Samples;
	return true;
}

bool InstrumentLoad::stepSamples() {
	using State = deluge::storage::AsyncSampleLoad::State;
	using Reason = deluge::storage::AsyncSampleLoad::Reason;

	const deluge::storage::AsyncSampleLoad::Progress progress = load_->tick();
	if (progress.state == State::Loading) {
		return false;
	}
	Error error = Error::NONE;
	if (progress.state == State::Failed) {
		// The Instrument is kept: swapped in or handed over with the holders that never answered left empty.
		if (progress.reason == Reason::Stalled) {
			giveUps_++;
		}
		error = Error::SD_CARD;
	}
	load_.reset();
	deluge::outcome::raise(OutcomeKind::LoadEnded, deluge::outcome::document(Document::Instrument, error));
	if (active_.kind == Kind::Acquire) {
		return finish(Error::NONE);
	}
	phase_ = Phase::Swap;
	return true;
}

bool InstrumentLoad::stepSwap() {
	if (active_.kind == Kind::Revert) {
		presetLoadSession.swapRevert(active_.revert, newInstrument_);
		newInstrument_ = nullptr; // the song's now
		return finish(Error::NONE);
	}
	Error error = Error::NONE;
	if (active_.target.loadingSynthToKitRow) {
		error = presetLoadSession.swapKitRow(active_, newDrum_);
		newDrum_ = nullptr; // the kit's now, or discarded by the swap
	}
	else {
		Instrument* instrument = (decision_.reuse != nullptr) ? decision_.reuse : newInstrument_;
		error = presetLoadSession.swapInstrument(active_, decision_, instrument);
		newInstrument_ = nullptr; // the song's now
	}
	if (error != Error::NONE) {
		return finish(error);
	}
	return finish(Error::NONE);
}

namespace {

/// @brief A MIDI device definition read into its track: the labels, hide flag and file name it gives the track's
///        record, which the Edit's step holds.
class MidiDefinitionLoad final : public deluge::edits::Edit {
public:
	MidiDefinitionLoad(deluge::storage::TreeDocument& document, MIDIInstrument& instrument, std::string& fileName)
	    : document_{document}, instrument_{instrument}, fileName_{fileName} {}
	Error apply(deluge::edits::Context& /*ctx*/) override {
		return StorageManager::parseMidiDeviceDefinitionDocument(document_, &instrument_, &fileName_, true);
	}

private:
	deluge::storage::TreeDocument& document_;
	MIDIInstrument& instrument_;
	std::string& fileName_;
};

} // namespace

bool InstrumentLoad::stepMidiDef() {
	switch (stage(active_.definition.path.c_str(), "midiDevice", "")) {
	case StorageManager::StagedOpen::Deferred:
		return false;
	case StorageManager::StagedOpen::Failed:
		return finish(Error::FILE_CORRUPTED);
	case StorageManager::StagedOpen::Opened: {
		// The Instrument keeps the file it was read from: the definition browser opens on it next time. What the
		// definition gives the track (its labels, hide flag and file name) is the chosen one's: one undo step
		std::string fileName = active_.definition.path;
		MidiDefinitionLoad load{document_, *active_.definition.instrument, fileName};
		deluge::edits::PreviewScope chosen;
		chosen.open(deluge::edits::kTrackStep.type);
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		const Error error = deluge::edits::apply(ctx, load, chosen.step());
		if (error == Error::NONE) {
			chosen.commit();
		}
		else {
			(void)chosen.cancel();
		}
		releaseStaging();
		return finish(error);
	}
	}
	return false;
}

void InstrumentLoad::abandon() {
	releaseStaging();
	if (load_.has_value()) {
		load_.reset();
		deluge::outcome::raise(OutcomeKind::LoadEnded, deluge::outcome::document(Document::Instrument));
	}
	// A walk still out ends on its own; what it finds is not read (start() clears walkStarted_).
	walkStarted_ = false;
	// A screen naming the landed preset names the clip's own again.
	if (std::exchange(echoed_, false)) {
		raiseUnderRoot();
	}
	// What was parsed keeps its backed-up params in the song it was parsed under. Once another song is current (or a
	// stopped load has none current) that song and its backups are gone, and the current one names nothing of it: its
	// output ids can even collide. Never added, there is nothing else to undo, so it is only retired.
	const bool parsedUnderCurrentSong = currentSong != nullptr && active_.songGeneration == deluge::songGeneration();
	if (newInstrument_ != nullptr) {
		// Parsed, never added to the song.
		if (parsedUnderCurrentSong) {
			currentSong->deleteOutput(newInstrument_);
		}
		else {
			AudioEngine::retire(newInstrument_);
		}
		newInstrument_ = nullptr;
	}
	if (newDrum_ != nullptr) {
		if (parsedUnderCurrentSong) {
			deluge::bridge::drop_held_params(newDrum_);
		}
		AudioEngine::retire(newDrum_);
		newDrum_ = nullptr;
	}
}

bool InstrumentLoad::finish(Error error, bool deliver) {
	lastError_ = error;
	const bool commit = active_.commit;
	const auto completion = active_.completion;
	const bool acquire = active_.kind == Kind::Acquire;
	const deluge::storage::PresetRequest preset = acquire ? active_.preset : deluge::storage::PresetRequest{};
	deluge::storage::AcquireResult acquired = acquired_;
	acquired.error = error;
	if (acquire && deliver && error == Error::NONE) {
		newInstrument_ = nullptr; // handed over: the gesture's follow-up adds it to the song, or deletes it
	}
	abandon();
	phase_ = Phase::Idle;
	std::optional<InstrumentLoadRequest> next = coalescer_.complete();
	if (error != Error::NONE || !next.has_value()) {
		// Main's `doPresetNavigation` returns the error, after which the detents that piled up arrive as a turn of
		// their own; or it returns with none pending, and a later turn is a new navigation.
		pileOrigin_.reset();
	}
	if (commit) {
		openGate();
	}
	if (acquire && deliver) {
		presetAcquirer.deliver(preset, acquired);
	}
	else if (completion != nullptr) {
		completion(error);
	}
	// The completion may have closed the browser, which cancels whatever was queued.
	if (next.has_value() && coalescer_.in_flight() && phase_ == Phase::Idle) {
		start(*next);
		return true;
	}
	return false;
}

} // namespace deluge::storage::load
