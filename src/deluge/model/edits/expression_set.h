#pragma once

#include "model/edits/reversible_edit.h"
#include "project/param_address.h"

class Song;

namespace deluge::edits {

/// @brief Whether an owner holds an expression set: made by the first write an expression lane of it takes, and
///        dropped again by that write's undo, so an undo leaves no empty set behind.
class HoldExpressionSet final : public ReversibleEdit {
public:
	/// @param lane An expression lane of the owner.
	/// @param held Whether the owner holds a set after the edit.
	HoldExpressionSet(project::ParamAddress lane, bool held) : lane_(lane), held_(held) {}

	/// @return HoldExpressionSet back to whether the owner held a set before; Error::INSUFFICIENT_RAM where a set to
	///         make finds no room, Error::BUG where @c lane names no expression lane of an owner that keeps them.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ParamAddress lane_;
	bool held_;
};

/// @brief The expression set @p lane's owner lacks, made inside the open undo step (with none open, a parameter
///        change's), so one undo takes back the set with the write that needed it.
/// @return Whether the owner holds a set now.
bool make_expression_set(::Song& song, const project::ParamAddress& lane);

} // namespace deluge::edits
