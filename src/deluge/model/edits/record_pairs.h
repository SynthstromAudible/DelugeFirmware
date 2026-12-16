#pragma once

/// @file
/// @brief A step's owner records either side of it: each record's version before the step and after it, undone part by
/// part (project/parts.h, restore3) so a part changed since by a write no step recorded stays as it is.

#include "model/edits/reversible_edit.h"
#include "project/version_capture.h"

#include <cstddef>
#include <expected>
#include <optional>

namespace deluge::edits {

/// @brief Undoes (or redoes) the owner records a step changed. A record that holds the version the step left takes
///        back the one it held before; one changed since takes back only the parts the step changed (restore3), and
///        is refused where the step and a later write changed the same part.
class RecordPairs final : public ReversibleEdit {
public:
	explicit RecordPairs(project::CapturedVersions pairs) : pairs_{std::move(pairs)} {}

	/// @return The pairs the other way: each record's version before this apply and after it.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	[[nodiscard]] Error refusal(Context& ctx) const override;
	[[nodiscard]] bool may_refuse() const noexcept override { return !pairs_.empty(); }
	/// @return Itself and, for each pair, the parts its two versions do not share.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::RECORD_PAIRS; }
	/// @brief Takes in @p newer's pairs (a RecordPairs): each record keeps this one's before and takes @p newer's
	/// after.
	[[nodiscard]] bool absorb(ReversibleEdit& newer) override;

	/// @brief Takes in @p newer, as absorb().
	void fold(project::CapturedVersions newer);
	/// @return The pairs it holds.
	[[nodiscard]] const project::CapturedVersions& pairs() const noexcept { return pairs_; }

private:
	project::CapturedVersions pairs_;
};

/// @brief Brings the engine to the owner records @p restored names, as an undo or redo left them.
void project_restored(Context& ctx, const project::CapturedVersions& restored);

} // namespace deluge::edits
