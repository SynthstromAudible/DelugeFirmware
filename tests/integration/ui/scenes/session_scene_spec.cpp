/// @file
/// @brief `session::SessionScene`'s grid launch playhead against fake facts: legacy hands it to the PIC beside the pad
///        image, so the differential's frames never carry it.

#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/widgets/grid/columns.h"

#include "cppspec.hpp"

#include <optional>
#include <vector>

#include "support/spec_main.h"

using deluge::project::ClipAddress;
using deluge::project::TrackKind;
namespace bind = deluge::ui::scenes::bind;
namespace grid = deluge::ui::widgets::grid;

namespace {

/// @brief A grid session whose queued launch is @p countdown sixteenths away, the playhead setting @p enabled.
struct CountdownFacts final : bind::SessionFacts {
	std::optional<int32_t> countdown;
	bool enabled = true;
	[[nodiscard]] std::vector<bind::SessionClipFact> clips() const override { return {}; }
	[[nodiscard]] std::vector<uint32_t> grid_tracks() const override { return {}; }
	[[nodiscard]] std::optional<bind::SessionClipFact> clip_at(uint32_t, uint8_t) const override { return {}; }
	[[nodiscard]] bind::SectionFact section(uint8_t) const override { return {}; }
	[[nodiscard]] bind::RowImage row_image(ClipAddress) const override { return {}; }
	[[nodiscard]] bind::SessionScreen screen() const override { return {}; }
	[[nodiscard]] std::optional<int32_t> launch_countdown() const override { return countdown; }
	[[nodiscard]] bool arrangement_playing() const override { return false; }
	[[nodiscard]] bool session_playing() const override { return true; }
	[[nodiscard]] bool any_soloing() const override { return false; }
	[[nodiscard]] int32_t rows_scroll() const override { return 0; }
	[[nodiscard]] bool grid_layout() const override { return true; }
	[[nodiscard]] bind::GridSettings grid_settings() const override { return {.launch_playhead = enabled}; }
	[[nodiscard]] int32_t grid_scroll_x() const override { return 0; }
	[[nodiscard]] int32_t grid_scroll_y() const override { return 0; }
	[[nodiscard]] bind::SessionNavigation navigation() const override { return {}; }
	[[nodiscard]] bool transitioning() const override { return false; }
	[[nodiscard]] bool arm_flash_on() const override { return false; }
	[[nodiscard]] TrackKind new_clip_kind(std::optional<TrackKind>) const override { return TrackKind::SYNTH; }
};

/// @brief Each row's playhead column, bottom row first.
std::vector<int> columns(const deluge::ui::views::grid::Playhead& d) {
	std::vector<int> out;
	for (const grid::TickSquare& t : d.per_row) {
		out.push_back(t.col);
	}
	return out;
}

constexpr int kNone = grid::kNoTickSquare;

} // namespace

// clang-format off
describe session_scene("scenes/session SessionScene's grid launch playhead", $ {
	it("counts down the top row over a queued launch's last sixteen sixteenths, and nowhere else", _ {
		CountdownFacts facts;
		bind::Ports ports{};
		ports.session = &facts;
		auto& scene = deluge::ui::scenes::session::session_scene();
		scene.set_ports(&ports);

		facts.countdown = 5;
		expect(columns(scene.present_playhead()))
		    .to_equal(std::vector<int>{kNone, kNone, kNone, kNone, kNone, kNone, kNone, 11});
		facts.countdown = 16;
		expect(columns(scene.present_playhead()))
		    .to_equal(std::vector<int>{kNone, kNone, kNone, kNone, kNone, kNone, kNone, 0});
		facts.countdown = 17;
		expect(columns(scene.present_playhead())).to_equal(std::vector<int>(8, kNone));
		facts.countdown = std::nullopt;
		expect(columns(scene.present_playhead())).to_equal(std::vector<int>(8, kNone));
		facts.countdown = 5;
		facts.enabled = false;
		expect(columns(scene.present_playhead())).to_equal(std::vector<int>(8, kNone));
		scene.set_ports(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(session_scene_spec, session_scene)
