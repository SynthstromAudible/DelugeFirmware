#include "storage/save/save_job.h"
#include "runtime/app_loop.h"
#include "storage/byte_channel.h"
#include "storage/save/document_saver.h"
#include "storage/save/song_saver.h"

#include <algorithm>
#include <cstdint>

namespace deluge::gui::save {

deluge::runtime::JobId saveJob{deluge::runtime::kNoJob};

namespace {

/// Set by @ref waitUntil during a machine's step; a machine still in flight that did not set it runs again at once.
bool waitedThisRun = false;

} // namespace

void waitUntil(uint64_t deadlineUs) {
	waitedThisRun = true;
	// A wait here is for an answer, which raises its own wake, or after a refused request, which raises none once
	// the answer that refused it ages out of the channel. The re-check bounds the second, so a refused save asks
	// again after the protected span rather than at the stall deadline.
	deluge::runtime::appLoop.requestAt(
	    saveJob, std::min(deadlineUs, deluge::runtime::nowUs() + deluge::storage::bytes::kRefusedRecheckUs));
}

void saveRoutine() {
	// A machine still in flight after its step either waits (see waitUntil) or has more to do at once.
	bool moreNow = false;
	// The song save's sample collection runs on its own machine, for the reason its enum is separate:
	// its flow is not a staged document write and sharing one would make both harder to follow.
	if (songSaver.collectInFlight()) {
		waitedThisRun = false;
		songSaver.collectRoutine();
		moreNow |= songSaver.collectInFlight() && !waitedThisRun;
	}
	// The song's document write runs on a machine of its own, entered when the collection finishes.
	if (songSaver.docInFlight()) {
		waitedThisRun = false;
		songSaver.docRoutine();
		moreNow |= songSaver.docInFlight() && !waitedThisRun;
	}
	if (documentSaver.inFlight()) {
		waitedThisRun = false;
		documentSaver.routine();
		moreNow |= documentSaver.inFlight() && !waitedThisRun;
	}
	if (moreNow) {
		deluge::runtime::appLoop.request(saveJob);
	}
}

bool anySaveInFlight() {
	return documentSaver.inFlight() || songSaver.inFlight();
}

} // namespace deluge::gui::save
