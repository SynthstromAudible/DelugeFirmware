#pragma once

/// @file
/// @brief A note's and a row's own params changed as Edits. Declared here; nothing constructs them yet.

#include "model/edits/reversible_edit.h"
#include "project/note_params.h"
#include "project/sequence_direction.h"

#include <cstddef>
#include <expected>
#include <optional>
#include <span>
#include <variant>

namespace deluge::edits {

/// @brief A note param changed over a set of notes: one undo step; a held turn merges into its open step.
class SetNoteParams final : public ReversibleEdit {
public:
	/// @param notes  The notes the change reaches.
	/// @param change The param and how it changes.
	SetNoteParams(std::span<const project::NoteSpan> notes, project::NoteParamChange change);
	/// @return The edit that puts back every changed note's param.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return The bytes it holds, itself included.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return The key a held turn's edits merge under.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override;
};

/// @brief What a row change sets: one of its params, or its play direction.
using RowChange = std::variant<project::RowParamChange, project::SequenceDirection>;

/// @brief A row param or the row's direction changed; a `PitchRow` target creates the row in the same undo step as
///        the change.
class SetRowParams final : public ReversibleEdit {
public:
	/// @param row    The row, or the pitch whose row the edit makes.
	/// @param change The param or direction and how it changes.
	SetRowParams(project::RowAddress row, RowChange change);
	/// @return The edit that puts the row back, removing a row this edit made.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return The bytes it holds, itself included.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override;
	/// @return The key a held turn's edits merge under.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override;
};

} // namespace deluge::edits
