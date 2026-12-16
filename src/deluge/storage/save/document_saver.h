#pragma once

/// @file
/// @brief `DocumentSaver` -- saving one document: building it in memory, writing it in one operation, reading it
///        back, and swapping it over the file it replaces.
///
/// Given a request (the file, its folder and name, whether it may overwrite) and a job (`document_jobs.h`), the saver
/// checks the job may be saved, builds its document in the shared serialiser, writes it through the byte channel (or
/// inline before boot finishes), checks the written file's length, head and tail where the job asks for that, and,
/// when the request replaces a file, writes beside it and swaps the verified copy in. It never draws a browser: how a
/// save ended is a `DocumentSaveEvent` handed to the listener the request came with. It shows the save's own errors.
///
/// One save at a time, across the song save too: a document save started while the song saves would build itself in
/// the serialiser the song's document uses.

#include <cstdint>
#include <string>

#include "base/error.h"
#include "io/stall_bound.h"
#include "model/preset_rebase.h"
#include "storage/readback_check.h"
#include "storage/readback_policy.h"
#include "storage/save/document_jobs.h"
#include "storage/save/document_save_seam.h"
#include "storage/save_dispatch.h"
#include "storage/temp_swap.h"

namespace deluge::storage::save {

/// @brief How a document save ended.
enum class DocumentSaveEvent : uint8_t {
	Refused, ///< The job's pre-write check refused it; nothing was built or written. The check showed why.
	Exists,  ///< The name is taken and the request may not overwrite it; nothing was written.
	Saved,   ///< The document is on the card (and verified, where the job verifies); the job's after-write ran.
	Failed,  ///< Nothing usable was written; the error is shown.
};

class DocumentSaver {
public:
	/// @brief Told how a save ended, with the request it came from. A free function or a captureless lambda.
	using Listener = void (*)(DocumentSaveEvent event, const deluge::storage::SaveRequest& request);

	/// @brief Start a save.
	/// @return False when any save (a document or the song) is in flight: nothing started, and the listener is not
	///         called. True otherwise; the listener is called once the save ends, possibly before this returns.
	[[nodiscard]] bool beginSave(const deluge::storage::SaveRequest& request,
	                             const deluge::storage::save::DocumentJob& job, Listener listener);
	/// @return Whether a document save is in flight.
	[[nodiscard]] bool inFlight() const { return phase_ != Phase::NONE; }
	/// @brief Run the save one step. The save job runs it.
	void routine();

	/// @name For gates
	/// @{
	/// @brief Saves that wrote their document and, where they verify, passed the read-back. Not saves that ended at the
	///        overwrite question, which write nothing.
	[[nodiscard]] int32_t savesCompleted() const { return savesCompleted_; }
	/// @brief Saves whose written document passed the read-back.
	[[nodiscard]] int32_t savesVerified() const { return savesVerified_; }
	/// @brief Read-backs the byte channel served, and read-backs run inline before boot finished.
	[[nodiscard]] int32_t verifyChannelServedOps() const { return verifyChannelServedOps_; }
	[[nodiscard]] int32_t verifyInlineServedOps() const { return verifyInlineServedOps_; }
	/// @brief Whole-document writes the channel served, and steps that went through a channel.
	[[nodiscard]] int32_t writeChannelServedOps() const { return writeChannelServedOps_; }
	[[nodiscard]] int32_t channelSaveTicks() const { return channelSaveTicks_; }
	/// @brief Byte-channel answers the temp-file swaps collected: the target's delete and the rename.
	[[nodiscard]] int32_t swapChannelServedOps() const { return swapChannelServedOps_; }
	/// @brief Where the save in flight writes its document, or the last one wrote it: the target, or its temp file
	///        when the save replaces a file.
	[[nodiscard]] const std::string& writePath() const { return writePath_; }
	/// @}

private:
	/// @brief Which part of a save runs next.
	enum class Phase : uint8_t {
		NONE,      ///< No save in flight.
		SERIALIZE, ///< Building the document in memory, on the interaction tier.
		WRITE,     ///< One whole-document write: through the channel, or inline before boot finishes.
		VERIFY,    ///< Reading the written document back: length, head and tail.
		SWAP,      ///< Replacing the target with the verified temp file: delete it, then rename. Overwrites only.
		FINISH,    ///< Telling the listener.
	};

	void runSerializePhase();
	void runWritePhase();
	void runFinishPhase();
	/// @brief Drive the swap of a temp save's verified document onto its target.
	void runSwapPhase();
	/// @brief A written, and where the job checks, verified document: swap it into place, or finish.
	void completeWrite();
	/// @brief Count the document as saved and end the save successfully.
	void finishDocument();
	/// @brief Turn one write's outcome into the overwrite question, an error, or a read-back.
	void handleWriteOutcome(bool alreadyExists, bool ok);
	/// @brief Store the document with a blocking write. Legal only before boot finishes.
	void writeSynchronously(bool& alreadyExists, bool& ok);
	void runVerifyPhase();
	/// @brief End the save on the read-back's verdict.
	void finishVerify(bool passed);
	/// @brief What the written document must match.
	[[nodiscard]] deluge::storage::ReadBackExpectation readBackExpectation() const;
	/// @brief Release the staged document and end the save with @p event.
	void endSave(DocumentSaveEvent event);
	/// @brief Hand the shared serialiser back to file-backed use.
	static void releaseWriter();
	/// @brief Defer one more tick, or give up once the byte channel has finished nothing for the stall bound.
	bool deferStep();
	/// @brief End a save the test seam answered, as a real one with that outcome ends.
	void answerFromSeam(deluge::storage::save::seams::DocumentSaveAnswer answer);

	/// The prolog runSerializePhase() writes, and so the head every document must start with.
	static constexpr const char* kDocumentHead = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";

	Phase phase_ = Phase::NONE;
	deluge::storage::SaveRequest request_{};
	deluge::storage::save::DocumentJob job_{};
	Listener listener_ = nullptr;
	DocumentSaveEvent ending_ = DocumentSaveEvent::Failed;
	/// The error that ends this save, shown with its end (`endSave`); NONE until one does.
	Error error_ = Error::NONE;
	bool writeIssued_ = false;
	/// Whether this save writes a temp file and swaps it into place: set from `mayOverwrite` at the start.
	bool toTemp_ = false;
	/// Whether the swap has begun. From then on a failure keeps the temp file, which may be the only good copy.
	bool swapStarted_ = false;
	deluge::storage::ReadBackCheck readBack_{};
	deluge::storage::TempSwap swap_{};
	deluge::io::StallBound stallBound_{};
	std::string writePath_{};

	int32_t writeChannelServedOps_ = 0;
	int32_t channelSaveTicks_ = 0;
	int32_t swapChannelServedOps_ = 0;
	int32_t savesCompleted_ = 0;
	int32_t savesVerified_ = 0;
	int32_t verifyChannelServedOps_ = 0;
	int32_t verifyInlineServedOps_ = 0;
};

/// @brief The one document saver.
extern DocumentSaver documentSaver;

} // namespace deluge::storage::save
