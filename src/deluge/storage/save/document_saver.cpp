#include "base/error.h"
#include "board_config.h"
#include "storage/save/document_jobs.h"
#include "storage/save/document_save_seam.h"

#include "base/notify/outcome.h"
#include "io/file.hpp"
#include "libdeluge/channel.h"
#include "libdeluge/file_bytes.h"
#include "libdeluge/types.h"
#include "runtime/app_loop.h"
#include "storage/byte_channel.h"
#include "storage/readback_check.h"
#include "storage/readback_policy.h"
#include "storage/save/document_saver.h"
#include "storage/save/save_job.h"
#include "storage/save/song_saver.h"
#include "storage/save_dispatch.h"
#include "storage/storage_manager.h"
#include "storage/temp_swap.h"
#include "util/boot.h"
#include "util/outcome.h"

import std.compat;
namespace deluge::storage::save {

PLACE_SDRAM_DATA DocumentSaver documentSaver{};

bool DocumentSaver::beginSave(const deluge::storage::SaveRequest& request,
                              const deluge::storage::save::DocumentJob& job, Listener listener) {
	// Single flight by refusal, not by superseding, and across every save: a document save started while the song
	// saves would build itself into the serialiser the song's document is in. The caller treats false as a refusal:
	// nothing was written, and nothing was promised.
	if (inFlight() || songSaver.inFlight()) {
		return false;
	}
	request_ = request;
	job_ = job;
	error_ = Error::NONE;
	listener_ = listener;
	if (!deluge::storage::save::before_write(job, request)) {
		// Refused before anything was built or written; the check showed why.
		ending_ = DocumentSaveEvent::Refused;
		phase_ = Phase::FINISH;
		runFinishPhase();
		return true;
	}
	if (const auto seam = deluge::storage::save::seams::document_save_calls().save) {
		answerFromSeam(seam(request.filePath, request.mayOverwrite));
		return true;
	}
	// A confirmed overwrite writes a temp file beside its target and swaps it in only once it is known good.
	toTemp_ = request.mayOverwrite;
	swapStarted_ = false;
	writePath_.clear();
	writeIssued_ = false;
	stallBound_.reset();
	phase_ = Phase::SERIALIZE;
	// Run once here rather than waiting for the save job: work dispatched during boot must not sit waiting for a
	// repeating job that is not running yet.
	deluge::storage::save::saveRoutine();
	return true;
}

void DocumentSaver::answerFromSeam(deluge::storage::save::seams::DocumentSaveAnswer answer) {
	using deluge::storage::save::seams::DocumentSaveAnswer;
	switch (answer) {
	case DocumentSaveAnswer::Saved:
		ending_ = DocumentSaveEvent::Saved;
		break;
	case DocumentSaveAnswer::Exists:
		ending_ = DocumentSaveEvent::Exists;
		break;
	case DocumentSaveAnswer::Failed:
		deluge::outcome::failed(Error::WRITE_FAIL, deluge::base::notify::Where::DocumentSave);
		ending_ = DocumentSaveEvent::Failed;
		break;
	}
	phase_ = Phase::FINISH;
	runFinishPhase();
}

void DocumentSaver::routine() {
	switch (phase_) {
	case Phase::NONE:
		return;
	case Phase::SERIALIZE:
		runSerializePhase();
		return;
	case Phase::WRITE:
		runWritePhase();
		return;
	case Phase::VERIFY:
		runVerifyPhase();
		return;
	case Phase::SWAP:
		runSwapPhase();
		return;
	case Phase::FINISH:
		runFinishPhase();
		return;
	}
}

bool DocumentSaver::deferStep() {
	// Every step of a staged save waits on the byte channel, so only a span in which it finished nothing counts:
	// a save held off by a long copy waits for it, and a wedged channel still fails the save.
	if (stallBound_.tick(deluge_file_bytes_progress())) {
		return false;
	}
	deluge::storage::save::waitUntil(stallBound_.deadlineUs());
	return true;
}

/// The staged document is built in `smSerializer`, the SHARED serialiser, and not in a local one.
///
/// Not a preference. `SoundDrum::writeToFileAsInstrument` and `Instrument::writeToFile` take no
/// serialiser at all -- they reach `GetSerializer()`, which hard-codes that global -- so a local
/// writer would receive the prolog and nothing else. Borrowing the global is what makes those two
/// serialisable without a refactor through the model layer.
///
/// The borrow is why every exit calls releaseWriter(): left in memory mode, the shared
/// serialiser silently stops reaching the card for everyone after this save.
void DocumentSaver::runSerializePhase() {
	// "Saving" stays up until the save ends (`endSave`), whichever way it ends.
	deluge::outcome::raise(deluge::base::notify::OutcomeKind::SaveBegan,
	                       deluge::outcome::document(deluge::storage::save::document_of(job_.kind)));
	// No card contact at all. This is the half of a save that needs no storage.
	smSerializer.reset();
	smSerializer.setMemoryBased();
	// The prolog: createXMLFile() writes this automatically when it opens a file on the card. Building
	// the document in memory instead means it has to be written here explicitly, or every preset saves headerless.
	smSerializer.write(kDocumentHead);
	if (!deluge::storage::save::serialize(job_)) {
		endSave(DocumentSaveEvent::Failed);
		return;
	}
	if (smSerializer.bytesWritten() <= 0) {
		// An empty document is a failed save, not a small one.
		endSave(DocumentSaveEvent::Failed);
		return;
	}
	// Where the document goes. A confirmed overwrite writes beside its target, so the document it replaces survives
	// a failed write or read-back.
	writePath_ = toTemp_ ? deluge::storage::tempPathFor(request_.filePath) : request_.filePath;
	if (writePath_.empty()) {
		// No temp name fits the channels' path bound, and rewriting the target in place is what the temp file avoids.
		error_ = Error::WRITE_FAIL;
		endSave(DocumentSaveEvent::Failed);
		return;
	}
	phase_ = Phase::WRITE;
	stallBound_.reset();
}

void DocumentSaver::releaseWriter() {
	// Hand the shared serialiser back. Anything after this save that writes a file through it -- the
	// song save above all -- needs it reaching the card again.
	smSerializer.clearMemoryBased();
	smSerializer.reset();
}

void DocumentSaver::runWritePhase() {
	const auto* bytes = reinterpret_cast<const uint8_t*>(smSerializer.getBufferPtr());
	const auto len = static_cast<uint32_t>(smSerializer.bytesWritten());
	const char* path = writePath_.c_str();
	// A temp save overwrites only its own leftover from an earlier failed save; a direct save never overwrites.
	const bool mayOverwrite = request_.mayOverwrite;

	const bool booting = !deluge::boot::finished();

	if (booting) {
		// Blocking is legal here, and the driver could not run anyway: a request issued from a
		// context that will not yield can never be answered.
		bool alreadyExists = false;
		bool ok = false;
		writeSynchronously(alreadyExists, ok);
		handleWriteOutcome(alreadyExists, ok);
		return;
	}

	// Past this point the write goes through the channel, from the interaction tier. This counter is
	// what a gate reads to confirm the write went through the channel.
	++channelSaveTicks_;

	if (!writeIssued_) {
		if (!deluge_file_bytes_request_write_from(path, bytes, len, mayOverwrite)) {
			// Refused, not failed: nothing was queued, so ask again next tick.
			if (!deferStep()) {
				endSave(DocumentSaveEvent::Failed);
			}
			return;
		}
		writeIssued_ = true;
		stallBound_.reset();
		// Only its answer ends this wait, re-checked in case its wake is lost: see the PENDING branch below.
		deluge::storage::save::waitUntil(deluge::runtime::nowUs() + deluge::storage::bytes::kWriteFromRecheckUs);
		return;
	}

	uint32_t writtenLen = 0;
	DelugeStatus error = DELUGE_OK;
	const DelugeChannelStatus collected = deluge_file_bytes_collect_write_from(path, &writtenLen, &error);
	if (collected == DELUGE_CHANNEL_PENDING) {
		// Waited out however long the card takes, and not counted against the stall bound: the write is copying
		// from the staged document and cannot be cancelled, so giving up would release the serialiser under it and
		// remove a temp file it still has open. Its answer brings the job back, re-checked in case that wake is lost.
		deluge::storage::save::waitUntil(deluge::runtime::nowUs() + deluge::storage::bytes::kWriteFromRecheckUs);
		return;
	}
	if (collected == DELUGE_CHANNEL_UNKNOWN) {
		// Never keyed, so nothing is coming. Re-issue rather than wait forever -- at once, since no answer will wake
		// it.
		writeIssued_ = false;
		if (!deferStep()) {
			endSave(DocumentSaveEvent::Failed);
			return;
		}
		deluge::runtime::appLoop.request(deluge::storage::save::saveJob);
		return;
	}
	writeIssued_ = false;
	if (collected == DELUGE_CHANNEL_FAILED) {
		handleWriteOutcome(error == DELUGE_ERR_EXISTS, false);
		return;
	}
	++writeChannelServedOps_;
	handleWriteOutcome(false, writtenLen == len);
}

void DocumentSaver::writeSynchronously(bool& alreadyExists, bool& ok) {
	alreadyExists = false;
	ok = false;
	const auto* bytes = reinterpret_cast<const uint8_t*>(smSerializer.getBufferPtr());
	const auto len = static_cast<uint32_t>(smSerializer.bytesWritten());
	auto created = StorageManager::createFile(writePath_.c_str(), request_.mayOverwrite);
	if (!created) {
		alreadyExists = created.error() == Error::FILE_ALREADY_EXISTS;
		return;
	}
	auto written = created->write(std::span<const std::byte>(reinterpret_cast<const std::byte*>(bytes), len));
	ok = written.has_value() && *written == len;
	(void)created->close();
}

deluge::storage::ReadBackExpectation DocumentSaver::readBackExpectation() const {
	return {.staged = reinterpret_cast<const uint8_t*>(smSerializer.getBufferPtr()),
	        .length = static_cast<uint32_t>(smSerializer.bytesWritten()),
	        .head = kDocumentHead,
	        .tail = deluge::storage::save::verify_tail(job_)};
}

void DocumentSaver::runVerifyPhase() {
	using deluge::storage::ReadBackTick;

	const char* path = writePath_.c_str();
	const bool booting = !deluge::boot::finished();

	if (booting) {
		++verifyInlineServedOps_;
		finishVerify(deluge::storage::readBackSynchronously(path, readBackExpectation()));
		return;
	}

	const ReadBackTick tick = readBack_.step(path);
	// Every answer the channel gave counts, including the one that failed the check.
	verifyChannelServedOps_ += readBack_.takeServedOps();
	switch (tick) {
	case ReadBackTick::Waiting:
		if (!deferStep()) {
			endSave(DocumentSaveEvent::Failed);
		}
		return;
	case ReadBackTick::Failed:
		finishVerify(false);
		return;
	case ReadBackTick::Advanced:
		stallBound_.reset();
		return;
	case ReadBackTick::Passed:
		stallBound_.reset();
		finishVerify(true);
		return;
	}
}

void DocumentSaver::finishVerify(bool passed) {
	if (!passed) {
		// The written file failed its check. A direct save wrote a free name, and this stops it being reported as a
		// saved document; a temp save's target is untouched, and endSave() discards the temp file.
		error_ = Error::WRITE_FAIL;
		endSave(DocumentSaveEvent::Failed);
		return;
	}
	++savesVerified_;
	completeWrite();
}

void DocumentSaver::handleWriteOutcome(bool alreadyExists, bool ok) {
	if (alreadyExists) {
		// The name is taken and the request may not replace it: nothing was written, and the listener asks.
		endSave(DocumentSaveEvent::Exists);
		return;
	}
	if (!ok) {
		error_ = Error::WRITE_FAIL;
		endSave(DocumentSaveEvent::Failed);
		return;
	}
	if (deluge::storage::save::verify_tail(job_) != nullptr) {
		// Before endSave(), which releases the shared serialiser and with it the staged bytes this
		// check compares against.
		readBack_.begin(readBackExpectation());
		stallBound_.reset();
		phase_ = Phase::VERIFY;
		return;
	}
	// A save that never verifies. Counted in finishDocument(), which only a written document reaches.
	completeWrite();
}

void DocumentSaver::completeWrite() {
	if (!toTemp_) {
		finishDocument();
		return;
	}
	// The temp file is written and, where this save checks, verified. Only now is the target touched.
	swap_.begin(request_.filePath, writePath_);
	stallBound_.reset();
	phase_ = Phase::SWAP;
}

void DocumentSaver::finishDocument() {
	++savesCompleted_;
	endSave(DocumentSaveEvent::Saved);
}

void DocumentSaver::runSwapPhase() {
	using deluge::storage::SwapTick;

	// From here a failure keeps the temp file: once the target is deleted it is the only good copy.
	swapStarted_ = true;
	const bool booting = !deluge::boot::finished();
	if (booting) {
		if (!deluge::storage::swapSynchronously(request_.filePath, writePath_)) {
			error_ = Error::SD_CARD;
			endSave(DocumentSaveEvent::Failed);
			return;
		}
		finishDocument();
		return;
	}

	++channelSaveTicks_;
	const SwapTick tick = swap_.step();
	swapChannelServedOps_ += swap_.takeServedOps();
	switch (tick) {
	case SwapTick::Waiting:
		if (!deferStep()) {
			error_ = Error::SD_CARD;
			endSave(DocumentSaveEvent::Failed);
		}
		return;
	case SwapTick::Advanced:
		stallBound_.reset();
		return;
	case SwapTick::Done:
		stallBound_.reset();
		finishDocument();
		return;
	case SwapTick::Failed:
		error_ = Error::SD_CARD;
		endSave(DocumentSaveEvent::Failed);
		return;
	}
}

void DocumentSaver::runFinishPhase() {
	const deluge::storage::SaveRequest request = request_;
	const DocumentSaveEvent event = ending_;
	const Listener listener = listener_;
	// The job's written values are this save's alone: they move out with it
	const deluge::storage::save::DocumentJob job = std::exchange(job_, {});

	// Free BEFORE the listener: it may legitimately start another save (confirming the overwrite question is one),
	// and that must not be refused by this save's own guard.
	phase_ = Phase::NONE;
	listener_ = nullptr;

	// Only a save whose document genuinely landed does its after-write.
	if (event == DocumentSaveEvent::Saved) {
		deluge::storage::save::after_write(job, request);
	}
	if (listener != nullptr) {
		listener(event, request);
	}
}

void DocumentSaver::endSave(DocumentSaveEvent event) {
	// "Saving" comes down here, with the error that ended the save, if one did.
	deluge::outcome::raise(
	    deluge::base::notify::OutcomeKind::SaveEnded,
	    deluge::outcome::document(deluge::storage::save::document_of(job_.kind), std::exchange(error_, Error::NONE)));
	if (event != DocumentSaveEvent::Saved && toTemp_ && !swapStarted_ && !writePath_.empty()) {
		// Failed before the swap: the target is untouched, and the temp file is at best a copy that failed its check.
		// Best effort; a leftover is hidden from every browser.
		deluge::storage::discardTemp(writePath_);
	}
	// The shared serialiser is handed back here and not one tick later: every path out of a save
	// passes through this function, and leaving it borrowed breaks the next save that wants a file.
	releaseWriter();
	writeIssued_ = false;
	stallBound_.reset();
	ending_ = event;
	phase_ = Phase::FINISH;
	runFinishPhase();
}

} // namespace deluge::storage::save
