#pragma once
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/performance/performance_state.h"
#include "ui/shell/scene.h"
#include "ui/views/grid/performance.h"
#include "ui/views/oled/performance.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/oled/frame.h"

#include "project/clip_address.h"

#include <optional>

/// @file
/// @brief `PerformanceScene`: the performance view, a root scene. Sixteen FX columns, one song param each; a pad sets
///        its column's param to its row's value while held or latched, and the editing modes (SHIFT + KEYBOARD) edit
///        the rows' values and the columns' params, saved to the card's layout file.
///
/// Its columns' lit rows follow the song: after any model change (an undo, a redo, an outside write) a column lights
/// the row whose value its param holds, else none, so no undo record carries the scene's own state.

namespace deluge::project {
struct Song;
}

namespace deluge::ui::scenes::performance {

/// @brief The scene's kind: the next free application kind.
inline constexpr deluge::ui::shell::SceneKind kPerformanceSceneKind =
    static_cast<deluge::ui::shell::SceneKind>(static_cast<uint8_t>(deluge::ui::shell::SceneKind::FirstApp) + 13);

class PerformanceScene final : public deluge::ui::shell::Scene {
public:
	/// @brief Bind the scene for a visit: the song's model (the root host's contract; the clip is unused) and the
	///        default layout until the card's layout file is read.
	void open(std::optional<deluge::project::ClipAddress> clip, const deluge::project::Song* model);
	/// @brief The app's ports, through which the scene reads and writes the song.
	void set_ports(const deluge::ui::scenes::bind::Ports* ports) { ports_ = ports; }

	[[nodiscard]] const PerformanceState& state() const { return state_; }

	deluge::ui::shell::SceneKind kind() const override { return kPerformanceSceneKind; }
	void render_oled(deluge::ui::shell::SurfaceRole role, deluge::ui::widgets::oled::OledFrame& frame) override;
	void render_grid(deluge::ui::widgets::grid::GridFrame& frame) override;
	void leds(deluge::ui::widgets::core::LedFrame& frame) override;
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent& event,
	                                 const deluge::ui::shell::UiContext& ctx) override;
	bool on_enter(const deluge::ui::shell::SceneId& id) override;
	bool is_root() const override { return true; }
	bool is_grid_overlay() const override { return false; }
	bool occludes_grid() const override { return true; }
	bool oled_transparent(deluge::ui::shell::SurfaceRole) const override { return false; }
	bool input_transparent() const override { return false; }
	/// @brief The two sidebar columns while an editing mode is on, as `PerformanceView::getGreyoutColsAndRows`.
	deluge::ui::widgets::grid::GreyoutMask greyout_mask() const override;

	/// @name Present steps (`scenes/performance/present.cpp`): what the views draw, from the state alone.
	/// @{
	[[nodiscard]] deluge::ui::views::oled::PerformanceDisplay present_display() const;
	[[nodiscard]] deluge::ui::views::grid::PerformancePads present_pads() const;
	/// @}

private:
	const deluge::ui::scenes::bind::Ports* ports_ = nullptr;
	const deluge::project::Song* model_ = nullptr;
	PerformanceState state_{};
};

/// @brief The one instance.
PerformanceScene& performance_scene();

} // namespace deluge::ui::scenes::performance
