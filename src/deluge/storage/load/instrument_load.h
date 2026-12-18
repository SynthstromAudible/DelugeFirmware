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

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "io/stall_bound.h"
#include "playback/render_requests.h"
#include "runtime/app_loop.h"
#include "storage/audio/async_sample_load.h"
#include "storage/browse/timed_lister.h"
#include "storage/browse/walks/confirm_preset.h"
#include "storage/browse/walks/preset_navigation.h"
#include "storage/browse/walks/preset_walk.h"
#include "storage/browse/walks/slot_name_scan.h"
#include "storage/latest_wins.h"
#include "storage/load/cancel_result.h"
#include "storage/preset_acquisition.h"
#include "storage/storage_manager.h"
#include "storage/tree_document.h"

namespace deluge::storage::load {

/// @brief The file a preset load is for, snapshotted from the browser when it is asked for.
///
/// Plain values and Song-owned pointers only: the browser's list is rebuilt by listings while a load is out, so nothing
/// here may point into it.
struct InstrumentLoadTarget {
	bool loadingSynthToKitRow = false;
	int32_t movementDirection = 1; ///< Scroll-animation hint; unused by the load.
	bool hasFile = false;          ///< Whether the browser had a current file.
	bool isFolder = false;
	bool maybeExistsOnCard = true;
	/// The file's already-loaded (possibly hibernating) Instrument, if any. Song-owned, so it outlives a relisting.
	Instrument* existingInstrument = nullptr;
	std::string path;    ///< The file's full path.
	std::string name;    ///< The browser's entered text: the loaded Instrument's (or drum's) name.
	std::string dirPath; ///< The browser's folder.
};

/// @brief What the browser's exit reverts to: the preset it puts back, and how.
struct RevertTarget {
	std::string path;    ///< The original preset's full path.
	std::string name;    ///< Its name.
	std::string dirPath; ///< Its folder.
	OutputType outputType{OutputType::SYNTH};
	InstrumentClip* clip{};            ///< The clip the browser was opened for; null from the arranger.
	Instrument* instrumentToReplace{}; ///< What the browser left on the clip, to be replaced by the original.
	bool replaceWhole{};               ///< Replace the whole Instrument rather than change the clip's.
	bool needToAdd{};                  ///< The original must be added to the song.
};

/// @brief The MIDI device definition the definition browser asked for: the file, and the Instrument it labels.
struct MidiDefinitionTarget {
	std::string path;             ///< The definition file's full path.
	MIDIInstrument* instrument{}; ///< The Instrument to read it into. Song-owned, so it outlives a relisting.
};

/// @brief Identifies one request() to InstrumentLoad, so a cancel can name the load it means.
struct LoadTicket {
	uint32_t generation = 0; ///< 0 names no load: what a refused request returns.

	/// @brief Whether the request was taken: queued or started, rather than refused.
	[[nodiscard]] bool accepted() const { return generation != 0; }
};

/// @brief One preset load: the browser's own, an acquisition a gesture outside the browser asked for, the revert the
///        browser's exit leaves behind, or a MIDI device definition.
struct InstrumentLoadRequest {
	/// @brief Which of the two a request is.
	enum class Kind : uint8_t {
		Browse,         ///< The browser's scroll-load, commit or clone, of @ref target.
		Acquire,        ///< A change-type or navigate gesture's acquisition, of what @ref preset's walk finds.
		Revert,         ///< The browser's exit, putting @ref revert's original preset back.
		MidiDefinition, ///< The definition browser's Select, of @ref definition's file.
	};

	InstrumentLoadTarget target{};
	bool clone = false;  ///< Load a new copy under an unused variation of the name, even of the current Instrument.
	bool commit = false; ///< The browser's Select or the clone menu: the gate is closed until it ends.
	/// Told how a browser load ended. A superseded or cancelled load tells it nothing.
	void (*completion)(Error error) = nullptr;
	Kind kind = Kind::Browse;
	/// Acquire only: the gesture, handed to PresetAcquirer's consumer follow-up when the Instrument is ready.
	deluge::storage::PresetRequest preset{};
	/// Revert only: the original to read, and the swap to make when it is ready.
	RevertTarget revert{};
	/// MidiDefinition only: the definition file, and the MIDI Instrument it is read into.
	MidiDefinitionTarget definition{};
	/// Set by InstrumentLoad::request(): the generation its LoadTicket names.
	uint32_t generation = 0;
	/// Set by InstrumentLoad::request(): deluge::songGeneration() as it was asked for. The clips and instruments the
	/// request names are that song's, so it is dropped once another song (or a load's stand-in) is current.
	uint32_t songGeneration = 0;
};

/// @brief What the browser decided about a load before any card work: done already, reuse an Instrument, or read one.
struct InstrumentLoadDecision {
	Error error = Error::NONE;
	bool done = false;               ///< Nothing to load: end with @ref error.
	Instrument* reuse = nullptr;     ///< An existing or hibernating Instrument to swap in without reading a file.
	bool wasHibernating = false;     ///< @ref reuse came off the hibernation list.
	bool shouldReplaceWhole = false; ///< Replace the whole Instrument rather than change one Clip's.
	bool needToAdd = false;          ///< The swapped-in Instrument must be added to the song.
	std::string clonedName;          ///< A clone's name.
};

/// @brief What an acquisition's walk found, copied off its hit on the interaction tier.
struct AcquireSnapshot {
	Error error = Error::NONE;
	std::string path;    ///< The preset's full path.
	std::string name;    ///< The preset's (or existing Instrument's) name.
	std::string dirPath; ///< The folder the walk found it in.
	/// An Instrument the song already holds, active or hibernating, for the preset. Song-owned.
	Instrument* existing = nullptr;
	bool alreadyInSong = false; ///< @ref existing is active in the song, not hibernating.
};

/// @brief Preset loads on the interaction tier: the browser's own, and every change-type and navigate acquisition.
///
/// A phase machine, advanced by request() and by routine() from its own job, which runs when a load is asked for, when
/// a storage channel answers, and at the time the wait it is on asks for (see armNextRun()).
/// - **Browse** (a synth, kit or MIDI preset into the browser's clip, a synth preset into a kit row, or a clone):
///   the browser's prologue decides; the document is staged through the byte channel and parsed on this tier; the
///   samples load through one AsyncSampleLoad over the new Instrument (or drum); the browser swaps it in, in one pass.
/// - **Acquire** (a change-type or navigate gesture outside the browser): the gesture's card-free prologue runs as the
///   request starts; a walk ticked on this tier reads the instrument folder into a listing of its own, and
///   copies out what it found; a preset from the card is staged, parsed and has its samples loaded as above, a
///   hibernating Instrument has its samples loaded, and an active one is taken as it is; the gesture's follow-up is
///   then handed the Instrument, and applies it.
///
/// - **Revert** (the browser's exit, when the clip's original preset has left memory): staged, parsed and loaded as
///   above, then swapped back by the browser's shared revert tail. The browser has already closed; the gate stays
///   closed until it lands.
///
/// - **MidiDefinition** (the definition browser's Select): the file is staged and read into the MIDI Instrument the
///   browser was opened on, and the browser is told how it ended -- it closes on success, and stays open on a card
///   error.
///
/// Requests share one latest-wins queue: a newer request cancels the load in flight at its next phase
/// boundary (staging, samples, or a landed walk) and starts -- except a creation (a new instrument, new track or
/// clone), a revert and a device definition: one in flight is never cancelled, a newer request waiting behind it, and
/// one queued is never replaced, what comes after it being refused. An Instrument parsed but not yet handed over is
/// deleted, never having been added to the song. A navigate that supersedes a navigate walks on from where the
/// superseded one's walk landed. A commit asked for the file a scroll-load is already loading promotes that load
/// instead of restarting it. A browser commit or clone closes UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES until it ends,
/// released only while still that mode; a scroll-load or an acquisition never closes it. A sample load that fails or
/// stops moving keeps the Instrument: it is swapped in or handed over with the unanswered holders empty, and the card
/// error is shown once.
///
/// A load can also be cancelled outright, by the ticket its request() returned (cancel()): it is dropped as a
/// superseded one is, at once, and its completion is told nothing. The loads a newer request may not replace refuse a
/// cancel too.
class InstrumentLoad {
public:
	/// @brief Install the lister the walks list with (the engine host's), before any walk runs.
	void setLister(deluge::storage::TimedLister& lister) { lister_ = &lister; }

	/// @brief Ask for a load, and run one pass.
	/// @return The ticket naming this load, or a ticket that is not accepted() when the request is refused: a
	///         creation is queued, and is never replaced.
	LoadTicket request(const InstrumentLoadRequest& request);

	/// @brief Cancel the load @p ticket names, in flight or queued: it is dropped as a superseded load is, and its
	///        completion is told nothing. A load queued behind it starts; a load in flight that a queued one was to
	///        replace is dropped with it.
	///
	/// Called from an input handler, which runs as a job of its own and so never in the middle of a phase step.
	/// @return Cancelled; Refused for a creation, a revert or a device definition, which always complete; Stale when
	///         the load has finished or a newer request replaced it (even one still queued behind it), in which case
	///         nothing changes.
	deluge::storage::CancelResult cancel(LoadTicket ticket);

	/// @brief Abandon the browser's load in flight and any browser load queued behind it, telling no one: the
	///        browser is closing. An acquisition, a revert or a device definition is not the browser's, and is left
	///        alone.
	void cancelBrowserLoads();

	/// @brief The ticket of the load in flight, or one naming no load while none is.
	[[nodiscard]] LoadTicket currentTicket() const {
		return {.generation = (phase_ != Phase::Idle) ? active_.generation : 0};
	}

	/// @brief Advance the load as far as it can go without waiting, then ask for the job's next run. Called by the
	///        "instrument load" job.
	void routine();

	/// @brief The job routine() runs on, woken by DELUGE_WAKE_STORAGE. Shared with the pattern browser's reads.
	deluge::runtime::JobId jobId{deluge::runtime::kNoJob};

	/// @brief [interaction] Ask for a run of the job: a song just made current may be a blank one asking for its first
	///        preset (Song::blankPresetPending), which routine() asks for. A swap the render makes asks for it through
	///        deluge::playback::songSwappedOut().
	void songMadeCurrent() const {
		deluge::playback::noteInteractionOwnedWrite(deluge::playback::InteractionOwned::InstrumentLoadNotified);
		deluge::runtime::appLoop.request(jobId);
	}

	/// @brief Whether a load is in flight or queued.
	[[nodiscard]] bool inFlight() const { return phase_ != Phase::Idle; }

	/// @brief Whether a commit or clone is in flight: the browser refuses its input until it ends.
	[[nodiscard]] bool commitInFlight() const { return phase_ != Phase::Idle && active_.commit; }

	/// @brief Whether an acquisition is in flight or queued.
	[[nodiscard]] bool acquisitionInFlight() const;

	/// @brief The preset a navigation of @p clip landed on while it loads, for the screen to name; none when no
	///        navigation of that clip has landed and is still loading.
	[[nodiscard]] const AcquireSnapshot* walk_candidate(const InstrumentClip* clip) const;

	/// @name Counts for the preset-load gate.
	/// @{
	/// @brief Preset documents (and device definitions) staged.
	[[nodiscard]] int32_t documentReads() const { return documentReads_; }
	/// @brief Sample loads begun, one per Instrument or drum.
	[[nodiscard]] int32_t sampleLoads() const { return sampleLoads_; }
	/// @brief Loads cancelled by a newer request.
	[[nodiscard]] int32_t supersessions() const { return supersessions_; }
	/// @brief cancel() calls that answered Cancelled.
	[[nodiscard]] int32_t cancellations() const { return cancellations_; }
	/// @brief Sample loads that stopped moving (AsyncSampleLoad's stall bound).
	[[nodiscard]] int32_t giveUps() const { return giveUps_; }
	/// @brief UnusedSlot walks begun -- the slot name a new blank instrument takes.
	[[nodiscard]] int32_t slotScans() const { return slotScans_; }
	/// @brief The error the most recent load or acquisition finished with; Error::NONE after a success.
	[[nodiscard]] Error lastError() const { return lastError_; }
	/// @brief Navigate walks begun -- the preset scroll.
	[[nodiscard]] int32_t navigationsRun() const { return navigationsRun_; }
	/// @brief Confirm walks begun -- the SYNTH/KIT change-type.
	[[nodiscard]] int32_t confirmsRun() const { return confirmsRun_; }
	/// @}

private:
	enum class Phase : uint8_t {
		Idle,    ///< No load.
		Decide,  ///< Browse: the browser's card-free prologue.
		Walk,    ///< Acquire: the gesture's prologue, then its walk, ticked on this tier.
		Stage,   ///< Staging the preset document, a tick at a time.
		Parse,   ///< Reading the staged document into a new Instrument or drum.
		Samples, ///< Ticking the new Instrument's (or drum's) sample load.
		Swap,    ///< Browse: the browser swaps it in, in one pass.
		MidiDef, ///< MidiDefinition: staging and reading the definition browser's file into its Instrument.
	};

	bool step();
	bool stepDecide();
	bool stepWalk();
	bool stepStage();
	bool stepParse();
	bool stepSamples();
	bool stepSwap();
	bool stepMidiDef();

	/// @brief Start @p request's load from its prologue.
	void start(const InstrumentLoadRequest& request);
	/// @brief Whether the request queued behind the load in flight is a turn of the same output made behind it: the
	///        detents main's `doPresetNavigation` finds pending once the landed preset's document is read.
	[[nodiscard]] bool pileQueued() const;
	/// @brief Cancel the load in flight for the request queued behind it, and start that.
	/// @return true: step again.
	bool supersede();
	/// @brief Drop the load in flight, telling no one, and start whatever was queued behind it.
	void dropActive();
	/// @brief Undo what the load in flight holds that the song does not: its staging, its sample load, a walk's
	///        result still to come, and an Instrument or drum parsed but neither swapped in nor handed over.
	void abandon();
	/// @brief End the load with @p error, tell its completion (or hand an acquisition's Instrument to its gesture's
	///        follow-up, unless @p deliver is false), and start what was queued behind it.
	/// @return Whether a queued load was started, and so whether to step again.
	bool finish(Error error, bool deliver = true);
	/// @brief Stage @p path and open it as a @p firstTagName tree document in `document_`; releases both on a failure.
	StorageManager::StagedOpen stage(const char* path, const char* firstTagName, const char* altTagName);
	/// @brief Free the staging and the tree document. Safe when neither is held.
	void releaseStaging();
	/// @brief The output type the load in flight parses.
	[[nodiscard]] OutputType outputTypeToParse() const;
	/// @brief Begin one sample load over @p instrument, counting it.
	void beginSampleLoad(Instrument& instrument);
	/// @brief Show the name a navigate's walk landed on, before its preset loads: its type blinks when the gesture
	///        asked, and a clip's screen names it (walk_candidate) until the load ends.
	void echoNavigation();
	/// @brief The clip's screen redrawn for a change of its candidate name, when it is the screen showing.
	void raiseUnderRoot();
	/// @brief Ask for the job's next run for whatever the load waits on: at once when a walk is armed but not yet
	///        ticked, otherwise the soonest of the walk's directory open, the staging's next run
	///        (StorageManager::stagingNextRunUs()) and the sample load's next tick. An idle load asks for none.
	void armNextRun();

	/// @brief Advance an inline walk, from routine() rather than from the phase machine.
	void tickWalkHere();
	/// @brief Arm the walk for the load in flight -- whichever of the four machines its kind needs -- on the
	///        interaction tier.
	void beginWalkHere();
	/// @brief Copy out what the walk found: the preset (its Instrument if in memory, its name, folder and path), or
	///        the name alone for UnusedSlot, or the error.
	void finishWalkHere();

	Phase phase_{Phase::Idle};
	/// The generation the next request() is given; never 0, which names no load.
	uint32_t nextGeneration_{1};
	deluge::storage::LatestWins<InstrumentLoadRequest> coalescer_{};
	InstrumentLoadRequest active_{};
	InstrumentLoadDecision decision_{};

	/// @name What the load in flight holds.
	/// @{
	/// How long the preset's staging may go without the byte channel finishing anything before the load gives up, in
	/// µs: 18 s, far past any real staging, so only a channel that has stopped finishing work fails the load.
	static constexpr uint64_t kStagingStallUs = 18'000'000;
	StorageManager::StagingState staging_{.stallBound = deluge::io::StallBound{kStagingStallUs}};
	bool stagingOpen_{false};                  ///< A staging has begun and not been released.
	deluge::storage::TreeDocument document_{}; ///< The staged document, parsed; held from Opened until the parse ends.
	Instrument* newInstrument_{nullptr};
	SoundDrum* newDrum_{nullptr};
	std::optional<deluge::storage::AsyncSampleLoad> load_{};
	deluge::storage::AcquireResult acquired_{}; ///< Acquire: what is handed over.
	/// @}

	/// @name The walk.
	/// @{
	deluge::storage::AcquireWalkSpec walk_{}; ///< The walk the load in flight asks for.
	bool walkBegun_{false};                   ///< The gesture's prologue has run for the load in flight.
	bool walkStarted_{false};                 ///< The load in flight's walk has been started (it may still run).
	/// Set as a walk is queued and cleared by the walk as it ends: a walk still out, perhaps an abandoned load's, is
	/// waited for before another is queued, so the two never share @ref walkOut_ and @ref walked_.
	bool walkRunning_{false};
	/// The walk out has been armed and not yet ticked: routine() ticks it at its start, so the next run must come at
	/// once.
	bool walkUnticked_{false};
	/// The Unlaunched search, a folder at a time.
	deluge::storage::browse::PresetWalk walk_machine_{};
	/// The walks' lister, the engine host's. A walk runs only from a view, when no browser is up, so it never lists
	/// while the browsers' lister does; the host's lister counts a walk's request made while it does, and refuses it
	/// in alpha and beta builds.
	deluge::storage::TimedLister* lister_ = nullptr;
	/// The UnusedSlot walk: one folder listing naming a new instrument's slot.
	deluge::storage::browse::SlotNameScan slot_scan_{};
	/// The Navigate walk: the preset turn.
	deluge::storage::browse::PresetNavigation navigation_{};
	/// The Confirm walk: the SYNTH/KIT change-type.
	deluge::storage::browse::ConfirmPreset confirm_{};
	deluge::storage::AcquireWalkSpec walkOut_{}; ///< What the walk out reads; written only while no walk is out.
	AcquireSnapshot walked_{};                   ///< What it found; read only once it has ended.
	bool echoed_ = false;                        ///< A navigation landed on @ref walked_ and the screen names it.
	/// Where the last navigate's walk landed, for a turn made behind it to move on from by all its detents (main's
	/// pending detents). Taken by the next request to start; dropped when the turn is delivered with none queued, fails
	/// or is cancelled, after which main's pile arrives as a turn of its own.
	std::optional<deluge::storage::NavigationPile> pileOrigin_{};
	/// @}

	int32_t documentReads_{0};
	int32_t sampleLoads_{0};
	int32_t supersessions_{0};
	int32_t cancellations_{0};
	int32_t giveUps_{0};
	int32_t slotScans_{0};
	int32_t navigationsRun_{0};
	int32_t confirmsRun_{0};
	Error lastError_{Error::NONE};
};

extern InstrumentLoad instrumentLoad;

} // namespace deluge::storage::load
