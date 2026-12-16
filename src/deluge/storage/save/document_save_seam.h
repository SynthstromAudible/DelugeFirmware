#pragma once

/// @file
/// @brief The staged document save's test seam: a save answered without writing anything, for specs that freeze or
///        check what a caller of the save does with each answer.
///
/// With nothing installed every save runs as it always does. The seam answers after the save's own pre-write check
/// has passed, so a refusal there (SAME NAME) is the real one.

#include <cstdint>
#include <string_view>

namespace deluge::storage::save::seams {

/// @brief What a recorded document save answers.
enum class DocumentSaveAnswer : uint8_t {
	Saved,  ///< the document was written: the save's after-write step runs
	Exists, ///< the name is taken and the request may not overwrite it
	Failed, ///< the write failed
};

/// @brief The staged save's hand-off; null runs the real save.
struct DocumentSaveCalls {
	/// The file the save would write, and whether it may replace one there.
	DocumentSaveAnswer (*save)(std::string_view path, bool may_overwrite) = nullptr;
};

/// @brief Install @p calls; a default-constructed value restores the real save.
void set_document_save_calls(const DocumentSaveCalls& calls);

/// @return The installed calls.
[[nodiscard]] const DocumentSaveCalls& document_save_calls();

} // namespace deluge::storage::save::seams
