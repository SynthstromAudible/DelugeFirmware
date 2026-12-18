#pragma once

/// @file
/// @brief `PresetAcquirer` -- the gestures that need an instrument off the card: changing a track's type, stepping
///        through presets, a new track or instrument, the blank song's first synth.
///
/// A gesture asks with a `PresetRequest` snapshot; `InstrumentLoad` runs the walk and the load on the interaction
/// tier, then hands the result back here, and the gesture's own follow-up runs once the instrument is ready. MIDI and
/// CV read no card, so their gestures never ask.

#include "storage/preset_acquisition.h"

import std.compat;

namespace deluge::storage::load {

class PresetAcquirer {
public:
	/// @brief Ask for one acquisition. The caller builds @p request from live state here, the only point where reading
	///        it is safe; the acquisition then acts only on that snapshot.
	///
	/// The return means "the gesture was accepted", never "the acquisition finished". A caller that has nothing to do
	/// with a refused gesture writes an explicit `(void)`: for a pad press or an encoder turn nothing is left
	/// half-applied, and the user's next press asks again.
	///
	/// @param request The snapshot; see PresetRequest.
	/// @return false when the gesture is refused: a creation is already queued (see
	///         deluge::storage::isCreationConsumer()), and is never replaced.
	[[nodiscard]] bool dispatch(const deluge::storage::PresetRequest& request);

	/// @brief Whether an acquisition is in flight or queued.
	[[nodiscard]] bool inFlight() const;

	/// @brief An acquisition's card-free prologue, as InstrumentLoad starts it: which walk, from where.
	/// @param request The gesture.
	/// @param walk Filled with the walk to run.
	/// @return false when there is nothing to acquire (the gesture's instrument has gone, or its clip already has the
	///         type); the request then ends telling no one.
	bool begin(const deluge::storage::PresetRequest& request, deluge::storage::AcquireWalkSpec* walk);

	/// @brief Hand an acquired instrument to its gesture's follow-up. A preset parsed from the card that the follow-up
	///        did not take (its instrument gone since, or its clip or track not made) is deleted.
	void deliver(const deluge::storage::PresetRequest& request, const deluge::storage::AcquireResult& acquired);

	/// @brief How many acquisitions have run since boot: walks InstrumentLoad has queued.
	///
	/// A request superseded or refused before its walk is queued is never counted. The song-preview harness reads it
	/// to tell a coalesced gesture from a dropped one, and to prove a CV switch asks for nothing.
	[[nodiscard]] static int32_t acquisitionsRun() { return acquisitionsRun_; }

	/// @brief Count one acquisition run: InstrumentLoad, as it queues a walk.
	static void countRun() { ++acquisitionsRun_; }

	/// @brief Whether @p instrument is still one of the current song's live outputs.
	///
	/// `PresetRequest::oldInstrument` is song-owned, so it never dangles across the op's yields -- but lifetime is not
	/// currency. Under coalescing, two rapid gestures on the same row both snapshot the same `oldInstrument`, because
	/// the second reads live state before the first gesture's op has completed. If the first op replaces or hibernates
	/// that instrument, a coalesced follow-up for the second must not act on it as though it were still the row's
	/// live output.
	/// @param instrument The snapshot's `oldInstrument`; null is not "still live".
	[[nodiscard]] static bool isStillLive(Instrument* instrument);

private:
	/// @brief Run one acquisition's consumer follow-up with what InstrumentLoad acquired.
	void runFollowUp(const deluge::storage::PresetRequest& request, const deluge::storage::AcquireResult& acquired);

	static inline int32_t acquisitionsRun_{};
};

extern PresetAcquirer presetAcquirer;

} // namespace deluge::storage::load
