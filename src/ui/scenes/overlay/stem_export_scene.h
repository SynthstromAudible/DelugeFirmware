#pragma once

/// @file
/// @brief `StemExportScene` -- a running stem export's count, "Exported 2 of 6 instruments", in main's popup-looking
///        box on a cleared OLED, over whichever root started the export.
///
/// The global controls push it when the audio port reports an export and take it off when the report goes
/// (`services::GlobalControls::tick`); a window opened over the export, such as its cancel window, stacks above it.
/// The engine raises no fact as an element starts, so while up the scene reads the report on a slow timer of its own
/// and repaints only when the count moved.

#include "ui/scenes/bind/ports/audio_facts.h"

import std.compat;
import deluge.ui.widgets.oled.frame;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace deluge::ui::scenes::overlay {

/// @brief The `SceneKind` this scene is registered under: `FirstApp + 7` (`registry.h`).
inline constexpr deluge::ui::shell::SceneKind kStemExportSceneKind =
    static_cast<deluge::ui::shell::SceneKind>(std::to_underlying(deluge::ui::shell::SceneKind::FirstApp) + 7);

/// @brief How often the scene reads the export's report while up, in milliseconds.
inline constexpr uint32_t kStemExportPollMs = 100;

/// @brief The count as main words it: "Exported N of M", then " instruments", " clips" or " drums"; a mixdown takes no
///        noun.
[[nodiscard]] std::string stem_export_text(const bind::StemExportProgress& progress);

class StemExportScene final : public deluge::ui::shell::Scene {
public:
	[[nodiscard]] deluge::ui::shell::SceneKind kind() const override { return kStemExportSceneKind; }

	bool on_enter(const deluge::ui::shell::SceneId& id) override;
	void tick(uint32_t dt_ms) override;
	void render_oled(deluge::ui::shell::SurfaceRole role, deluge::ui::widgets::oled::OledFrame& frame) override;
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent& event,
	                                 const deluge::ui::shell::UiContext& ctx) override;

	/// @brief Now when the count moved since the last frame, otherwise the next poll.
	[[nodiscard]] std::optional<uint32_t> next_timer() const override;
	/// @brief The OLED, and only once the count moved: a poll that found the same count draws nothing.
	[[nodiscard]] deluge::ui::shell::Scene::RepaintSurfaces timer_repaints() const override {
		return {.oled = moved_, .grid = false};
	}

	[[nodiscard]] bool oled_transparent(deluge::ui::shell::SurfaceRole role) const override {
		return role != deluge::ui::shell::SurfaceRole::Main;
	}
	[[nodiscard]] bool is_grid_overlay() const override { return true; }
	[[nodiscard]] bool input_transparent() const override { return true; }

	void set_audio(const bind::AudioFacts* audio) { audio_ = audio; }

	/// @brief The text last read: what the next frame draws.
	[[nodiscard]] std::string_view text() const { return text_; }

private:
	/// @brief Read the report; the text changes, and the frame is owed, only when the count did.
	void read();

	const bind::AudioFacts* audio_ = nullptr; ///< the installed port; null reads no export
	std::optional<bind::StemExportProgress> shown_;
	std::string text_;
	bool moved_ = false; ///< the count moved since the last frame
};

StemExportScene& stem_export_scene();

} // namespace deluge::ui::scenes::overlay
