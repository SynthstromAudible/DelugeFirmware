/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

/// @file
/// @brief `SongLoader` -- loading a song: staging it, parsing it, loading its samples, arming the swap and finishing.
///
/// One loader for every way a song is loaded: the song browser's SELECT or LOAD, the startup song, the MIDI next-song
/// command (which first lists the song's folder, LIST), and the host drivers. Each hands it a path; nothing here reads
/// a browser. The loader reports each step as an outcome (`deluge::outcome`): the engine host takes the UIs down at
/// BEGIN, keeps the swap's arm itself (@ref SongLoader::arm_state), and puts the new song's UI up at the end; the
/// load-save presenter shows its notices. While the UI stack is empty the button and encoder dispatchers send LOAD,
/// Select and the select encoder here.

import std.compat;

#include "base/error.h"
#include "base/notify/outcome.h"
#include "runtime/app_loop.h"
#include "storage/audio/async_sample_load.h"
#include "storage/audio/audio_load_context.h"
#include "storage/browse/timed_lister.h"
#include "storage/browse/walks/next_song_listing.h"
#include "storage/directory_open.h"
#include "storage/load/cancel_result.h"
#include "storage/storage_manager.h"
#include "storage/tree_document.h"

class SongLoadChannelProbe;

namespace deluge::storage::load {

/// @brief How a song load ended, as its completion is told.
enum class SongLoadOutcome : uint8_t {
	Loaded,    ///< The new song is the current song.
	NotLoaded, ///< Cancelled, failed, or never started: no new song came in.
};

/// @brief What the loader reads of the UI's state, from the shell-host's engine host: the buttons it waits on.
class SongSwapHost {
public:
	virtual ~SongSwapHost() = default;
	/// @return Whether LOAD is held: a load that finishes under it waits for its release to arm the swap.
	[[nodiscard]] virtual bool load_held() const = 0;
	/// @return Whether the tempo encoder is held: the swap then keeps the playing song's tempo.
	[[nodiscard]] virtual bool tempo_held() const = 0;
};

class SongLoader {
public:
	/// @brief Where a load is, as a browser asks.
	enum class State : uint8_t {
		Idle,    ///< No load in flight.
		Staging, ///< Listing the next song's folder or reading the song into memory: nothing is torn down yet, and BACK
		         ///< can drop it.
		Begun,   ///< Past BEGIN: the UIs are down and the load runs to its end.
	};

	/// @brief Starts loading the song at @p path and returns without waiting for it to finish.
	///
	/// The load is a phase machine on the interaction tier: the song is staged and its samples loaded a tick at a
	/// time, with two points it has to wait at: the sample loader settling, and the user arming the song swap. Each
	/// step parks the load in a phase; @ref loadRoutine observes the phase from the run loop and advances it once it
	/// can move. Refused while a load is in flight: a second SELECT while the first song stages would otherwise stage
	/// the first song under the second's name.
	///
	/// @param path The song file, from the card's root, extension included.
	/// @param onComplete Run once the load has finished, whether it succeeded, failed, or never started, and told
	///                   which. Runs on the interaction tier. Null for callers with no follow-up work. Must outlive
	///                   the load, so pass a free function or a captureless lambda.
	void beginLoad(std::string_view path, void (*onComplete)(SongLoadOutcome) = nullptr);

	/// @brief Drop the load in flight, if it can still be dropped without touching the current song.
	///
	/// Only LIST and STAGE can be dropped: until then the load holds nothing but a folder listing or the staged bytes,
	/// which endLoad() frees, or parks while the byte channel still writes into them. From BEGIN on the outgoing song
	/// may already be deleted, so a cancel there could not put it back.
	///
	/// @return Cancelled when the load was dropped: the loading animation is taken down and, for a load staging, the
	///         completion runs (a listing has none yet).
	///         Refused from BEGIN on, and the load carries on. Stale when no load is in flight.
	deluge::storage::CancelResult cancelLoad();

	/// @return Where the load is.
	[[nodiscard]] State state() const;

	/// @return Where the loaded song's swap stands: not armed, armed, or already playing. @ref ArmState::NewSongPlaying
	///         also when no load waits on a swap, so a reader asks @ref arm_engaged first when the two differ.
	[[nodiscard]] deluge::base::notify::ArmState arm_state() const {
		return arm_.value_or(deluge::base::notify::ArmState::NewSongPlaying);
	}
	/// @return Whether a load has reached its swap and not yet ended: from the first arm state it takes until its
	///         completion, the loader's own phase of "the old song still plays, or has just been swapped out".
	[[nodiscard]] bool arm_engaged() const { return arm_.has_value(); }
	/// @brief Moves the swap's arm to @p state without telling anyone: the swap itself moves it to
	///        @ref ArmState::NewSongPlaying, from the interaction tier.
	void set_arm_state(deluge::base::notify::ArmState state) { arm_ = state; }
	/// @brief The load has no swap waiting: @ref arm_engaged is false again.
	void clear_arm_state() { arm_.reset(); }

	/// @return How long, in µs, the last arm's publish of the loaded song's lanes took.
	[[nodiscard]] uint64_t armPublishUs() const noexcept { return armPublishUs_; }
	/// @return How many collections the last arm's publish visited.
	[[nodiscard]] uint32_t armPublishes() const noexcept { return armPublishes_; }

	/// @brief The error the last load's stage ended with, once: the song could not be read or parsed, and nothing was
	///        torn down. Nothing when the last load did not fail there, or the error was already taken.
	[[nodiscard]] std::optional<Error> takeStageFailure();

	/// @brief Advances an in-flight load past a wait it has finished, then asks for the job's next run. A cheap no-op
	///        when none is in flight. Run by its own job (@ref jobId).
	void loadRoutine();

	/// @brief The job loadRoutine() runs on, woken by DELUGE_WAKE_STORAGE. It runs when a load begins, when a storage
	///        channel answers, and at the time the phase it is parked in asks for (see armNextRun()).
	deluge::runtime::JobId jobId{deluge::runtime::kNoJob};

	/// @brief How soon a load waiting on something that raises no wake looks again, in µs.
	///
	/// Three waits have no wake of their own: a next song's listing held behind another lister (LIST); the streaming
	/// loader's lowest-priority entries (SETTLE), which it wakes the app for only once its whole queue drains --
	/// playback streaming can keep that from happening, and a failed read re-enqueued at the lowest priority stops the
	/// drain without a wake; and the arming (AWAIT_ARM), which the load button, the arm itself and the swap the
	/// playback routine launches each change. 6 ms is short enough that
	/// each is noticed within a couple of render blocks.
	static constexpr uint64_t kRecheckUs = 6'000;

	/// @brief The LOAD or Select button as the load in flight answers it: released while the swap waits on it, it arms
	///        the swap.
	///
	/// A load takes every UI down for its whole length, so while `deluge::ports::view::between_songs()` the button
	/// dispatcher sends those two buttons here. A load started by holding LOAD in the browser waits on that release; so
	/// does a MIDI NEXT_SONG that arrives with LOAD held.
	/// @param on Pressed, or released.
	void loadButtonAction(bool on);

	/// @brief The select encoder as the load in flight answers it: while the swap is armed, it sets how many more
	///        times the playing song loops before the swap. Does nothing otherwise. Sent here by the encoder dispatcher
	///        while `between_songs()`, for the reason loadButtonAction() is.
	void armedSelectEncoderAction(int8_t offset);

	/// @brief Load the song @p offset away from the current one in its folder, while a clock runs: the MIDI
	///        NEXT_SONG command.
	///
	/// Lists the current song's folder itself (song files only, wrapping at either end), so it works whether or not a
	/// browser has been opened and never walks another browser's files. The listing runs in LIST, through a lister that
	/// gives the channel to every other, with the loading animation up; once it lands the command's checks are made
	/// again and the load starts. One song either way: @p offset's sign is what counts; a song alone in its folder is
	/// its own neighbour. Does nothing when no clock runs, a load is in flight, a stem export runs, or the song was
	/// never saved; ends with nothing when the folder holds no song.
	void queueLoadNextSongIfAvailable(int8_t offset);

	void displayLoopsRemainingPopup();

	/// @brief Whether a MIDI next song is listing its folder (LIST): for drivers that wait for its load to begin.
	[[nodiscard]] bool listingNextSong() const { return loadPhase_ == LoadPhase::LIST; }
	/// @brief Drop a MIDI next song still listing its folder; any other load is left as it is. The song browser's
	///        Select and Clear Song take over from it.
	void dropNextSongListing() {
		if (loadPhase_ == LoadPhase::LIST) {
			endListing();
		}
	}
	/// @brief How long LIST may wait in all, held behind other listers included, before it ends with nothing: two
	///        directory stall bounds.
	static constexpr uint64_t kListBoundUs = 2 * kDirectoryStallUs;
	/// @return Whether a song is being loaded or chosen: a load is in flight, or the song browser is up.
	[[nodiscard]] bool isLoadingSong() const;

	/// @return Whether a load is in flight, from @ref beginLoad until its completion has run. Not isLoadingSong(),
	///         which is true merely because the browser is up.
	[[nodiscard]] bool loadInFlight() const { return performingLoad; }

	/// @brief Tell the loader how to ask whether the song browser is up, for @ref isLoadingSong.
	void setBrowserUp(bool (*browserUp)()) { browserUp_ = browserUp; }
	/// @brief Install the lister the next-song listing walks with (the engine host's).
	void setLister(TimedLister& lister) { lister_ = &lister; }
	/// @brief Install the UI's side of the swap (the engine host's).
	void setSwapHost(SongSwapHost& host) { swapHost_ = &host; }

	/// @brief Set from BEGIN, once the outgoing song's parts may be deleted, until the render has been told.
	bool deletedPartsOfOldSong{};

private:
	/// @brief Where an in-flight load is parked between run-loop passes.
	///
	/// @ref loadRoutine advances whichever phase is current, once per run-loop pass. STAGE, ESSENTIAL and FINISH
	/// advance a tick at a time. SETTLE and AWAIT_ARM are the two waits; AWAIT_ARM also loads the rest of the
	/// samples, a tick at a time, while the user decides.
	enum class LoadPhase : uint8_t {
		NONE,      ///< No load in flight.
		STAGE,     ///< Reading the song into memory, on the interaction tier, before any of it is parsed.
		BEGIN,     ///< Parsing the staged song and claiming samples from RAM, on the interaction tier.
		ESSENTIAL, ///< Loading the samples the swap needs to sound, a tick at a time.
		ARM,       ///< Arming the swap, or taking it outright when nothing is playing.
		FINISH,    ///< The swap is done: freeing the old song and finishing the last sample pass.
		SETTLE,    ///< Waiting for the sample loader to settle, or for its deadline to pass.
		AWAIT_ARM, ///< Waiting for the user to arm the swap, or for the arming to launch it.
		LIST,      ///< Listing the song's folder for the MIDI next song: nothing is torn down, and a cancel drops it.
	};
	LoadPhase loadPhase_{LoadPhase::NONE};

	/// The next song's lister: it gives the channel to the browsers' and the walks' listers.
	/// The lister the next-song listing walks the song folder with; the engine host installs it.
	TimedLister* lister_ = nullptr;
	/// The UI's side of the swap; the engine host installs it at boot, before any load can start.
	SongSwapHost* swapHost_ = nullptr;
	/// Where the swap stands once the load reaches it; empty before that and after the load ends.
	std::optional<deluge::base::notify::ArmState> arm_{};
	deluge::storage::browse::NextSongListing nextSong_{};
	std::string nextSongDir_;   ///< the folder the listing is of
	std::string nextSongFrom_;  ///< the song it was asked over, "<folder>/<file>": another at landing drops the load
	Song* nextSongFromSong_{};  ///< and that song itself
	uint64_t listDeadlineUs_{}; ///< when LIST gives up, held behind other listers or not
	/// @brief Start the load of @p path: @ref beginLoad without its re-entry guard, for LIST's landing.
	void startLoadOf(std::string_view path, void (*onComplete)(SongLoadOutcome));
	/// @brief LIST ends with nothing loaded: no completion, nothing shown, the animation it raised taken down.
	void endListing();
	/// @brief LIST, one run: wait, or end, or check again and start the load.
	void runListSegment();

	/// @brief The song-load channel gate, which cancels a load at a known phase and with the staging read
	///        outstanding. See tests/integration/scenarios/song_load_channel_scenario.cpp.
	friend class ::SongLoadChannelProbe;

	/// @brief The outgoing song, captured before the swap and freed in FINISH.
	Song* loadToDelete_{nullptr};

	/// @brief getSystemTime() value past which SETTLE stops waiting and swaps anyway.
	double settleDeadline_{0.};

	/// @brief The samples the swap needs to sound, loading on the interaction tier. Engaged for the length of the
	///        ESSENTIAL phase and empty otherwise. Its root is `preLoadedSong`, which outlives the phase.
	std::optional<deluge::storage::AsyncSampleLoad> essentialLoad_;

	/// @brief Whether @ref essentialLoad_ is the crucial-only walk, which the load trace brackets.
	bool essentialIsCrucial_{false};

	/// @brief What @ref armPublishUs returns.
	uint64_t armPublishUs_{0};
	/// @brief What @ref armPublishes returns.
	uint32_t armPublishes_{0};

	/// @brief The samples the swap did NOT need, loading on the interaction tier.
	///
	/// A member rather than a phase because it outlives the one that starts it: engaged as the arm wait begins, still
	/// walking while the user decides, and finished by FINISH rather than restarted there. Its root is
	/// `preLoadedSong`, which the swap promotes to `currentSong` without moving it -- so the swap landing mid-walk is
	/// safe, and is the point. Never the outgoing song, which FINISH frees.
	std::optional<deluge::storage::AsyncSampleLoad> restLoad_;

	/// @brief The load's sample context: the song's own folder, where its collected samples may be, and what the load
	///        has learnt about that folder. Made once the song is read; every sample pass of the load uses it.
	deluge::storage::AudioLoadContext sampleLoadContext_{};

	/// @brief The song's bytes, held from STAGE until BEGIN has parsed them.
	///
	/// A member and not a local because the fill spans ticks: STAGE runs on the interaction tier and returns to the
	/// run loop between attempts, which is the only reason the Rust driver can make progress at all. The walk also
	/// NUL-terminates inside these bytes, so they must outlive the PARSE and not merely the open -- see
	/// StorageManager::openDelugeBuffer().
	StorageManager::StagingState songStaging_{};
	/// The staged song, parsed: opened at the end of STAGE, so a corrupt file fails before anything is torn down,
	/// and replayed and released by BEGIN.
	deluge::storage::TreeDocument songDocument_{};

	/// @brief The path STAGE fills from. Outlives releaseSongStaging(), because BEGIN and ARM derive the song's folder
	///        and name from it; endLoad() clears it.
	std::string stagingPath_;

	/// @brief `activeDeserializer` as it was before STAGE pointed it at the staged song.
	///
	/// Restored wherever the load ends, because the memory reader's `fileClusterBuffer` IS a buffer this class
	/// frees, and code downstream writes 32 KiB through that global without opening a document of its own.
	FileDeserializer* stagingPrevious_{nullptr};

	/// @brief Completion handed to @ref beginLoad, cleared as it runs.
	void (*loadOnComplete_)(SongLoadOutcome){nullptr};

	/// @brief The error the last stage ended with, until @ref takeStageFailure takes it.
	std::optional<Error> stageFailure_;
	/// The error that ends this load, shown with its end (`endLoad`); NONE until one does.
	Error error_ = Error::NONE;

	bool (*browserUp_)() = nullptr;

	bool performingLoad{false};

	/// @name The load's steps, split at the two waits. Each runs on the interaction tier.
	/// @{
	/// @brief Fill @ref songStaging_ from the card, a tick at a time, then move the load on to BEGIN.
	void runStageSegment();
	/// @brief End the load in its stage, with @p error shown and kept for @ref takeStageFailure. Nothing has been torn
	///        down, so there is nothing to recover.
	void failStage(Error error);
	/// @brief Free @ref songStaging_'s bytes. Safe to call twice.
	void releaseSongStaging();
	/// @brief Parse the staged song and claim its samples from RAM, then park in ESSENTIAL.
	void runBeginSegment();
	/// @brief Advance @ref essentialLoad_ one walk. Ends the phase, and the load's first stretch, when it ends.
	void tickEssential();
	/// @brief Name the song, capture the outgoing one, and arm the swap -- or take it now, if nothing is playing.
	void runArmSegment();
	/// @brief Free the outgoing song and drop temp samples, then park in FINISH to finish the last pass.
	void runFinishSegment();
	/// @brief Advance @ref restLoad_ one walk, if one is engaged.
	void tickRest();
	/// @brief Finish the last sample pass, then restore the UI and end the load.
	void tickFinish();
	/// @brief Ask for the job's next run for the phase the load is parked in.
	void armNextRun();
	/// @brief Advance the phase the load is parked in, once.
	void runPhase();
	/// @}

	/// @brief Ends the load: clears the phase and runs the caller's completion exactly once, with @p outcome.
	void endLoad(SongLoadOutcome outcome);

	void displayArmedPopup();
	/// @brief Moves the arm to @p state and tells the presenters.
	void armChanged(deluge::base::notify::ArmState state);

	/// @return The staged song's folder: @ref stagingPath_ up to its last slash.
	[[nodiscard]] std::string_view stagedDir() const;
	/// @return The staged song's name: @ref stagingPath_'s leaf without its extension.
	[[nodiscard]] std::string_view stagedName() const;
};

extern SongLoader songLoader;

/// @brief The post-load settings write for a song the user chose: `LASTOPENED` startup mode remembers it.
void recordLastOpened(SongLoadOutcome outcome);

} // namespace deluge::storage::load
