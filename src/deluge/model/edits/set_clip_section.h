#pragma once

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "project/clip_address.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>

namespace deluge::edits {

/// @brief Set a clip's section: session view's section cycle. A run of turns on one clip is one step, which undo
///        takes back to the section the run began on.
class SetClipSection final : public ReversibleEdit {
public:
	/// @param clip  The clip.
	/// @param section Its new section.
	SetClipSection(project::ClipAddress clip, uint8_t section) : clip_(clip), section_(section) {}

	/// @return SetClipSection back to the clip's section before; Error::BUG for a clip the song does not hold.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return CLIP_SECTION: a run on one clip keeps its oldest section.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::CLIP_SECTION; }
	/// @return The clip's scope.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::ClipAddress clip_;
	uint8_t section_;
};

} // namespace deluge::edits
