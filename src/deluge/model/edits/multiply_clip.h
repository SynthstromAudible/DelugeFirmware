#pragma once

#include "model/edits/reversible_edit.h"
#include "model/note/note_vector.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <vector>

namespace deluge::edits {

/// @brief Doubles an instrument clip's length, its notes and automation repeated into the new half.
class MultiplyClip final : public ReversibleEdit {
public:
	/// @param clip The clip.
	explicit MultiplyClip(project::ClipAddress clip) : clip_(clip) {}

	/// @return UnmultiplyClip of the clip's rows' notes before; Error::BUG for a clip that is gone or not an
	///         instrument clip.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ClipAddress clip_;
};

/// @brief Undoes a MultiplyClip: each row's notes as they were, then the clip and its rows of their own length halved.
///        Its inverse doubles the clip again, repeating its automation as the multiply did.
class UnmultiplyClip final : public ReversibleEdit {
public:
	/// @brief One row's notes before the multiply.
	struct RowNotes {
		project::NoteRowId row; ///< The row.
		NoteVector notes;       ///< Its notes.
	};

	/// @param clip The clip.
	/// @param rows Its rows' notes before the multiply, taken.
	UnmultiplyClip(project::ClipAddress clip, std::vector<RowNotes>&& rows) : clip_(clip), rows_(std::move(rows)) {}

	/// @return MultiplyClip of the clip; Error::BUG for a clip that is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes and its notes'.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;

private:
	project::ClipAddress clip_;
	std::vector<RowNotes> rows_;
};

} // namespace deluge::edits
