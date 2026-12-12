/// @file
/// @brief `InstrumentClipScene` on fake ports: what it claims, and what it draws opened on a clip.

#include "unit/ui/widgets/support/frames.h"

#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"

#include "cppspec.hpp"

#include <array>
#include <optional>
#include <string>

#include "support/spec_main.h"

namespace ic = deluge::ui::scenes::instrument_clip;
namespace bind = deluge::ui::scenes::bind;
using deluge::project::ClipAddress;
using deluge::project::NoteRowAddress;
using deluge::ui::test::GridRig;
using deluge::ui::test::Rig48;

namespace {

/// @brief A clip with no rows: a loop of sixteen squares at the spec's zoom.
struct EmptyClipRows final : bind::ClipRowFacts {
	[[nodiscard]] std::array<std::optional<bind::RowFact>, 8> rows_on_screen(ClipAddress, int32_t) const override {
		return {};
	}
	[[nodiscard]] bind::RowCells row_cells(NoteRowAddress, const bind::SquareEdges&) const override { return {}; }
	[[nodiscard]] std::array<bind::SquareFact, bind::kClipRowColumns> squares(NoteRowAddress,
	                                                                          const bind::SquareEdges&) const override {
		return {};
	}
	[[nodiscard]] std::optional<int32_t> row_live_pos(NoteRowAddress) const override { return std::nullopt; }
	[[nodiscard]] std::optional<bind::ClipScreenFacts> screen(ClipAddress) const override {
		return bind::ClipScreenFacts{.loop_length = 16 * kZoom, .max_length = 16 * kZoom};
	}
	[[nodiscard]] std::optional<std::string> drum_name(NoteRowAddress) const override { return std::nullopt; }
	static constexpr uint32_t kZoom = 48;
};

/// @brief A clip screen that names the clip's output and does nothing else.
struct NamingScreen final : bind::ClipScreen {
	[[nodiscard]] bind::SaveLoadHold hold() const override { return bind::SaveLoadHold::None; }
	void end_hold() override {}
	bool open_preset_save() override { return false; }
	bool open_pattern_save() override { return false; }
	bool open_midi_device_browser(bool) override { return false; }
	bool open_pattern_load(bind::PatternPaste) override { return false; }
	bool open_preset_load(deluge::project::TrackKind) override { return false; }
	bool open_menu(bind::MenuOpening) override { return false; }
	void clear_clip() override {}
	void navigate_presets(int8_t) override {}
	[[nodiscard]] bool selecting_midi_cc() const override { return false; }
	void turn_midi_cc(int8_t, bool) override {}
	[[nodiscard]] bind::ClipScreenName name(ClipAddress) const override {
		return {.type_text = "SYNTH", .name = "LEAD", .info = "Section 1"};
	}
	[[nodiscard]] bool wrap_editing(ClipAddress) const override { return false; }
	void show_key() override {}
	bool open_scale_list() override { return false; }
};

/// @brief Whether any pad of rig @p r's main columns is lit.
bool any_main_pad_lit(GridRig& r) {
	for (int32_t y = 0; y < ic::kRows; ++y) {
		for (int32_t x = 0; x < ic::kMainColumns; ++x) {
			if (r.grid.at(x, y) != RGB{}) {
				return true;
			}
		}
	}
	return false;
}

/// @brief Whether any pixel of rig @p r's screen is lit.
bool any_pixel_lit(Rig48& r) {
	for (int y = 0; y < 48; ++y) {
		for (int x = 0; x < 128; ++x) {
			if (r.lit(x, y)) {
				return true;
			}
		}
	}
	return false;
}

} // namespace

// clang-format off
describe instrument_clip_open("scenes/instrument_clip InstrumentClipScene opened", ${
	it("claims the main pads and the audition column for the same-moment path, not the mute column", _ {
		ic::InstrumentClipScene scene;
		for (uint8_t y = 0; y < ic::kRows; ++y) {
			for (uint8_t x = 0; x < ic::kMainColumns; ++x) {
				expect(scene.claims_live_pad(x, y)).to_be_true();
			}
			expect(scene.claims_live_pad(ic::kAuditionColumn, y)).to_be_true();
			expect(scene.claims_live_pad(ic::kMuteColumn, y)).to_be_false();
		}
	});

	it("draws black main pads on a clip with no rows, and the resting name screen", _ {
		const EmptyClipRows rows;
		NamingScreen screen;
		const deluge::project::Song song{};
		bind::Ports ports{};
		ports.clip_rows = &rows;
		ports.clip_screen = &screen;
		ic::InstrumentClipScene scene;
		scene.set_ports(&ports);
		scene.open(ClipAddress{}, &song);
		scene.timeline().x_zoom = EmptyClipRows::kZoom;

		GridRig grid;
		grid.begin_tick(0);
		scene.render_grid(grid.frame);
		expect(any_main_pad_lit(grid)).to_be_false();

		Rig48 oled;
		oled.begin_tick(0);
		scene.render_oled(deluge::ui::shell::SurfaceRole::Main, oled.frame);
		expect(any_pixel_lit(oled)).to_be_true();
	});

	it("draws nothing with no clip open", _ {
		const EmptyClipRows rows;
		bind::Ports ports{};
		ports.clip_rows = &rows;
		ic::InstrumentClipScene scene;
		scene.set_ports(&ports);
		scene.open(std::nullopt, nullptr);

		Rig48 oled;
		oled.begin_tick(0);
		scene.render_oled(deluge::ui::shell::SurfaceRole::Main, oled.frame);
		expect(any_pixel_lit(oled)).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(instrument_clip_scene_spec, instrument_clip_open)
