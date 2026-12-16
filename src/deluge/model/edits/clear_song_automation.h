#pragma once

/// @file
/// @brief The song's own automation cleared, every lane of its set, as one edit.

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include <cstddef>
#include <expected>

namespace deluge::edits {

/// @brief Clears every lane of the song's own set that holds automation (the editor's clear of the song's lanes, and
///        the automation half of the arrangement's clear), each kept at what it showed where it does not reveal its
///        clip value.
class ClearSongAutomation final : public ReversibleEdit {
public:
	/// @return LaneRecords of the lanes it cleared.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
};

} // namespace deluge::edits
