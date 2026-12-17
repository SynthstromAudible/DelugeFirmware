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

/// @brief Set a clip's launch style: the clip-mode menu, which follows its cursor. A run of moves on one clip is one
///        step, which undo takes back to the style it began with.
class SetClipLaunchStyle final : public ReversibleEdit {
public:
	/// @param clip  The clip.
	/// @param style Its new style.
	SetClipLaunchStyle(project::ClipAddress clip, LaunchStyle style) : clip_(clip), style_(style) {}

	/// @return SetClipLaunchStyle back to the clip's style before; Error::BUG for a clip the song does not hold.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	/// @return CLIP_LAUNCH_STYLE: a run on one clip keeps its oldest style.
	[[nodiscard]] std::optional<MergeKey> merge_key() const noexcept override { return MergeKey::CLIP_LAUNCH_STYLE; }
	/// @return The clip's scope.
	[[nodiscard]] uint64_t merge_scope() const noexcept override;

private:
	project::ClipAddress clip_;
	LaunchStyle style_;
};

} // namespace deluge::edits
