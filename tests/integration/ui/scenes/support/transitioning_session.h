#pragma once

/// @file
/// @brief A `bind::SessionFacts` that answers only whether a clip transition plays (`transitioning`), for the specs of
///        what the scenes do under one; every other answer is empty.

#include "project/clip_address.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/session_facts.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace deluge::ui::scenes::spec {

/// @brief Session facts whose `transitioning` is `on`.
struct TransitioningSession final : bind::SessionFacts {
	bool on = true; ///< what `transitioning` answers
	[[nodiscard]] bool transitioning() const override { return on; }
	[[nodiscard]] std::vector<bind::SessionClipFact> clips() const override { return {}; }
	[[nodiscard]] std::vector<uint32_t> grid_tracks() const override { return {}; }
	[[nodiscard]] std::optional<bind::SessionClipFact> clip_at(uint32_t, uint8_t) const override { return {}; }
	[[nodiscard]] bind::SectionFact section(uint8_t) const override { return {}; }
	[[nodiscard]] bind::RowImage row_image(project::ClipAddress) const override { return {}; }
	[[nodiscard]] bind::SessionScreen screen() const override { return {}; }
	[[nodiscard]] std::optional<int32_t> launch_countdown() const override { return {}; }
	[[nodiscard]] bool arrangement_playing() const override { return false; }
	[[nodiscard]] bool session_playing() const override { return false; }
	[[nodiscard]] bool any_soloing() const override { return false; }
	[[nodiscard]] bind::GridSettings grid_settings() const override { return {}; }
	[[nodiscard]] bool grid_layout() const override { return false; }
	[[nodiscard]] int32_t grid_scroll_x() const override { return 0; }
	[[nodiscard]] int32_t grid_scroll_y() const override { return 0; }
	[[nodiscard]] bind::SessionNavigation navigation() const override { return {}; }
	[[nodiscard]] bind::RowPlay row_play(project::ClipAddress) const override { return {}; }
	[[nodiscard]] project::TrackKind new_track_kind(std::optional<project::TrackKind>) const override {
		return project::TrackKind::SYNTH;
	}
	[[nodiscard]] int32_t rows_scroll() const override { return 0; }
	[[nodiscard]] project::TrackKind new_clip_kind(std::optional<project::TrackKind>) const override {
		return project::TrackKind::SYNTH;
	}
	[[nodiscard]] bool any_armed() const override { return false; }
	[[nodiscard]] bool arm_flash_on() const override { return false; }
	[[nodiscard]] std::optional<project::ClipAddress> current_clip() const override { return std::nullopt; }
	[[nodiscard]] bool frontmost() const override { return true; }
};

} // namespace deluge::ui::scenes::spec
