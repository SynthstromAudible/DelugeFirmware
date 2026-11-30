/// @file
/// @brief What the keyboard scene draws that legacy hands to the PIC rather than the pad image, so the differential
///        driver cannot compare it: the recording tick square.

#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/keyboard/keyboard_scene.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

#include <array>

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace grid = deluge::ui::widgets::grid;

/// @brief Facts with nothing on screen but a recording tick square.
struct TickFacts final : bind::KeyboardFacts {
	bind::TickSquare square;
	std::array<uint8_t, 128> none{};
	[[nodiscard]] std::optional<bind::KeyboardClip> current() const override { return std::nullopt; }
	[[nodiscard]] std::optional<deluge::project::KeyboardState>
	keyboard_state(deluge::project::ClipAddress) const override {
		return std::nullopt;
	}
	[[nodiscard]] bind::PadColour note_colour(deluge::project::ClipAddress, int32_t) const override { return {}; }
	[[nodiscard]] std::span<const uint8_t> highlighted_notes() const override { return none; }
	[[nodiscard]] std::span<const uint8_t> norns_notes() const override { return none; }
	[[nodiscard]] uint32_t highlights_generation() const override { return 0; }
	[[nodiscard]] bool note_in_open_range(int32_t) const override { return false; }
	[[nodiscard]] bind::KeyboardSettings settings() const override { return {}; }
	[[nodiscard]] bind::TickSquare recording_tick_square() const override { return square; }
};

} // namespace

// clang-format off
describe keyboard_scene("scenes/keyboard KeyboardScene's recording tick square", $ {
	it("puts the square on the top row only, red while recording linearly", _ {
		TickFacts facts;
		facts.square = bind::TickSquare{.x = 5, .linear = true};
		bind::Ports ports{};
		ports.keyboard = &facts;
		auto& scene = deluge::ui::scenes::keyboard::keyboard_scene();
		scene.set_ports(&ports);
		const deluge::ui::views::grid::Playhead d = scene.present_playhead();
		for (size_t y = 0; y + 1 < d.per_row.size(); ++y) {
			expect(static_cast<int>(d.per_row[y].col)).to_equal(static_cast<int>(grid::kNoTickSquare));
		}
		expect(static_cast<int>(d.per_row.back().col)).to_equal(5);
		expect(static_cast<int>(d.per_row.back().colour)).to_equal(static_cast<int>(grid::TickColour::Red));
		expect(d.flash).to_equal(true);

		facts.square = bind::TickSquare{.x = 9, .linear = false};
		const deluge::ui::views::grid::Playhead basic = scene.present_playhead();
		expect(static_cast<int>(basic.per_row.back().col)).to_equal(9);
		expect(static_cast<int>(basic.per_row.back().colour)).to_equal(static_cast<int>(grid::TickColour::Normal));
		scene.set_ports(nullptr);
	});

	it("draws no square while nothing records", _ {
		TickFacts facts;
		bind::Ports ports{};
		ports.keyboard = &facts;
		auto& scene = deluge::ui::scenes::keyboard::keyboard_scene();
		scene.set_ports(&ports);
		const deluge::ui::views::grid::Playhead d = scene.present_playhead();
		expect(static_cast<int>(d.per_row.back().col)).to_equal(static_cast<int>(grid::kNoTickSquare));
		expect(d.paint).to_equal(false);
		scene.set_ports(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(keyboard_scene_spec, keyboard_scene)
