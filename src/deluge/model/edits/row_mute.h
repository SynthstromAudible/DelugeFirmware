#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/note_address.h"

#include <cstddef>
#include <cstdint>
#include <expected>

class InstrumentClip;
class NoteRow;
class Song;

namespace deluge::edits {

/// @brief Mutes or unmutes a row: a muted row's playing note stops, an unmuted one resumes where playback is.
class SetRowMute final : public ReversibleEdit {
public:
	/// @param row   The row.
	/// @param muted Whether it is to be muted.
	SetRowMute(project::NoteRowAddress row, bool muted) : row_(row), muted_(muted) {}

	/// @return SetRowMute to the state before (the same when nothing changed); Error::BUG for a row that is gone.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::NoteRowAddress row_;
	bool muted_;
};

/// @brief [interaction] A gesture's mute toggle of @p row in @p clip: SetRowMute in a MISC step of its own when the row
/// is
///        addressable, the row's toggle alone (no undo) otherwise.
void toggle_row_mute(::InstrumentClip& clip, ::NoteRow& row, Song& song);

} // namespace deluge::edits
