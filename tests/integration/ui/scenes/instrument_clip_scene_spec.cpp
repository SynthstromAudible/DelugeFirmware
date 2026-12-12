/// @file
/// @brief `InstrumentClipScene` on fake ports: what it claims, what it draws opened on a clip, and what its edit pads
///        and the held notes' encoders ask of the model.

#include "unit/ui/widgets/support/frames.h"

#include "support/note_edit_fakes.h"
#include "support/popup_capture.h"

#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/services/note_edit_session.h"

#include "cppspec.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "support/spec_main.h"

namespace ic = deluge::ui::scenes::instrument_clip;
namespace bind = deluge::ui::scenes::bind;
using deluge::project::ClipAddress;
using deluge::project::NoteRowAddress;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::ButtonSet;
using deluge::ui::shell::UiContext;
using deluge::ui::shell::UiEvent;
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

/// @brief A clip with one row on pad row 0: a note starts on each square of `notes`.
struct OneRowClip final : bind::ClipRowFacts {
	static constexpr uint32_t kZoom = 48;
	static constexpr NoteRowAddress kRow{.clip = deluge::project::ClipId{0}, .row = deluge::project::NoteRowId{3}};
	std::vector<uint8_t> notes;

	[[nodiscard]] std::array<std::optional<bind::RowFact>, 8> rows_on_screen(ClipAddress, int32_t) const override {
		std::array<std::optional<bind::RowFact>, 8> out{};
		out[0] = bind::RowFact{.row = kRow, .note = 60, .loop_length = 16 * kZoom};
		return out;
	}
	[[nodiscard]] bind::RowCells row_cells(NoteRowAddress, const bind::SquareEdges&) const override { return {}; }
	[[nodiscard]] std::array<bind::SquareFact, bind::kClipRowColumns> squares(NoteRowAddress,
	                                                                          const bind::SquareEdges&) const override {
		std::array<bind::SquareFact, bind::kClipRowColumns> out{};
		for (const uint8_t x : notes) {
			out[x] = {.notes = 1, .first_pos = x * kZoom, .first_length = kZoom};
		}
		return out;
	}
	[[nodiscard]] std::optional<int32_t> row_live_pos(NoteRowAddress) const override { return std::nullopt; }
	[[nodiscard]] std::optional<bind::ClipScreenFacts> screen(ClipAddress) const override {
		return bind::ClipScreenFacts{.loop_length = 16 * kZoom, .max_length = 16 * kZoom};
	}
	[[nodiscard]] std::optional<std::string> drum_name(NoteRowAddress) const override { return std::nullopt; }
};

/// @brief The scene opened on `OneRowClip`, its edits recorded.
struct EditFixture {
	OneRowClip rows;
	deluge::ui::scenes::spec::RecordingNoteWrites writes;
	deluge::ui::scenes::spec::RecordingNoteHolds holds;
	deluge::ui::scenes::spec::RecordingNoteEdits edits;
	deluge::ui::scenes::services::NoteEditSession session;
	const deluge::project::Song song{};
	bind::Ports ports{};
	ic::InstrumentClipScene scene;

	EditFixture() {
		ports.clip_rows = &rows;
		ports.note_writes = &writes;
		ports.note_holds = &holds;
		ports.note_edits = &edits;
		ports.note_session = &session;
		scene.set_ports(&ports);
		scene.open(ClipAddress{}, &song);
		scene.timeline().x_zoom = OneRowClip::kZoom;
	}

	/// @brief Pad (@p x, row 0) pressed or released at @p ms, with @p held down.
	void pad(uint8_t x, bool on, uint32_t ms, const ButtonSet& held = {}) {
		(void)scene.handle(UiEvent{.kind = UiEvent::Kind::Pad, .x = x, .y = 0, .velocity = uint8_t(on ? 100 : 0)},
		                   UiContext{held, {}, false, false, ms, deluge::ui::scenes::deluge_profile()});
	}
	/// @brief A turn of @p encoder by @p delta at @p ms, with @p held down.
	bool turn(deluge::ui::widgets::core::EncoderRole encoder, int8_t delta, uint32_t ms, const ButtonSet& held = {}) {
		return scene
		    .handle(UiEvent{.kind = UiEvent::Kind::Encoder, .encoder = encoder, .delta = delta},
		            UiContext{held, {}, false, false, ms, deluge::ui::scenes::deluge_profile()})
		    .handled;
	}
};

/// @brief A press on a note found there: its first note at @p pos, @p length long.
bind::SquareHold head_at(uint32_t pos, uint32_t length) {
	return {.kind = bind::SquarePress::Head,
	        .start = pos,
	        .width = length,
	        .first = pos,
	        .last = pos,
	        .last_length = length,
	        .velocity = 90};
}

ButtonSet holding(ButtonId b) {
	ButtonSet out{};
	out.set(b, true);
	return out;
}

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

describe instrument_clip_edit_pads("scenes/instrument_clip InstrumentClipScene edit pads", ${
	it("presses the square under the pad and holds its note, which a quick release on a found note deletes", _ {
		EditFixture f;
		f.writes.pressed = head_at(2 * OneRowClip::kZoom, OneRowClip::kZoom);
		f.pad(2, true, 1000);
		f.pad(2, false, 1100);
		expect(f.writes.calls).to_equal(std::vector<std::string>{"press_square 0.3 96..144", "remove 0.3@96+48"});
		expect(f.holds.calls).to_equal(std::vector<std::string>{"hold 0.3@96 y0 w48 s0", "release y0 last"});
	});

	it("keeps a placed note on release, its velocity the instrument's default", _ {
		EditFixture f;
		bind::SquareHold placed = head_at(5 * OneRowClip::kZoom, OneRowClip::kZoom);
		placed.kind = bind::SquarePress::Placed;
		f.writes.pressed = placed;
		f.pad(5, true, 1000);
		f.pad(5, false, 1100);
		expect(f.writes.calls).to_equal(std::vector<std::string>{"press_square 0.3 240..288"});
		expect(f.holds.calls.at(1)).to_equal(std::string{"default_velocity 0 v90"});
	});

	it("takes a second pad right of a note held long enough as the note's tail", _ {
		EditFixture f;
		f.writes.pressed = head_at(2 * OneRowClip::kZoom, OneRowClip::kZoom);
		f.writes.tailed = 5 * OneRowClip::kZoom;
		f.pad(2, true, 1000);
		f.pad(6, true, 1200);
		expect(f.writes.calls).to_equal(
		    std::vector<std::string>{"press_square 0.3 96..144", "press_tail 0.3 96+48 288..336"});
		// The tail took the press's delete away.
		f.pad(2, false, 1250);
		expect(f.writes.calls.size()).to_equal(size_t{2});
	});

	it("extends the note before an empty square with X held", _ {
		EditFixture f;
		f.pad(4, true, 1000, holding(ButtonId::XEnc));
		expect(f.writes.calls).to_equal(std::vector<std::string>{"press_square 0.3 192..240 extend"});
	});

	it("turns the held notes' velocity with the horizontal encoder, and nudges them with X held", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		EditFixture f;
		f.writes.pressed = head_at(2 * OneRowClip::kZoom, OneRowClip::kZoom);
		f.pad(2, true, 1000);
		expect(f.turn(deluge::ui::widgets::core::EncoderRole::Horizontal, 2, 1050)).to_be_true();
		expect(f.edits.calls.back()).to_equal(std::string{"change_notes VELOCITY 0.3@96 +2"});
		expect(f.turn(deluge::ui::widgets::core::EncoderRole::Horizontal, 3, 1100, holding(ButtonId::XEnc)))
		    .to_be_true();
		expect(f.writes.calls.back()).to_equal(std::string{"nudge_held +1"});
		expect(popups.last_popup()).to_equal(std::string{"Note nudge: 0"});
	});

	it("refuses a press while an audition is held", _ {
		EditFixture f;
		f.session.audition_press(0, deluge::project::RowAddress{OneRowClip::kRow});
		f.pad(2, true, 1000);
		expect(f.writes.calls.empty()).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(instrument_clip_scene_spec, instrument_clip_open, instrument_clip_edit_pads)
