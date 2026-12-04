#pragma once

#include "model/edits/reversible_edit.h"
#include "project/clip_address.h"
#include "project/note_address.h"

#include <cstdint>
#include <expected>
#include <vector>

namespace deluge::edits {

/// @brief One note moved to another row of its clip.
struct NoteMove {
	project::NoteRowAddress from; ///< The row the note is on.
	int32_t pos;                  ///< Its position.
	int32_t to_y;                 ///< The y of the row it goes to (made if the clip has none there).
};

/// @brief Moves notes between rows of one clip, their MPE with them (the screen transpose). A row the move makes is
///        left empty by its undo.
class MoveNotes final : public ReversibleEdit {
public:
	/// @param clip  The clip.
	/// @param moves The notes and where they go, taken.
	MoveNotes(project::ClipAddress clip, std::vector<NoteMove>&& moves) : clip_(clip), moves_(std::move(moves)) {}

	/// @return Every source and destination row's notes before, as SetRowsNotes; Error::BUG for a gone clip.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return The bytes it holds, itself included.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override {
		return sizeof(*this) + moves_.capacity() * sizeof(NoteMove);
	}

private:
	project::ClipAddress clip_;
	std::vector<NoteMove> moves_;
};

} // namespace deluge::edits
