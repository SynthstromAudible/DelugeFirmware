#pragma once

/// @file
/// @brief The song's own automation cleared, every lane of its set, as one edit.

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
import std.compat;

namespace deluge::edits {

/// @brief Clears every lane of the song's own set that holds automation (the editor's clear of the song's lanes, and
///        the automation half of the arrangement's clear), each kept at what it showed where it does not reveal its
///        clip value.
class ClearSongAutomation final : public ReversibleEdit {
public:
	/// @return No inverse: the step's lane record holds the lanes it cleared.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// Its lanes are held by the step's lane record, as pairs of what they were and are.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
};

} // namespace deluge::edits
