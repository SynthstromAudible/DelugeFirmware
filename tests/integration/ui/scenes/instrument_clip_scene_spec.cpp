/// @file
/// @brief `InstrumentClipScene` on fake ports: what it claims, what it draws opened on a clip, and what its edit pads
///        and the held notes' encoders ask of the model.

#include "base/error.h"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "project/clip_address.h"
#include "project/drum_type.h"
#include "project/keyboard_state.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "serialization/value.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/audition_voices.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/note_writes.h"
#include "ui/scenes/bind/ports/pad_colour.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"
#include "unit/ui/widgets/support/frames.h"

#include "support/note_edit_fakes.h"

#include "fakes.h"
#include "support/popup_capture.h"

#include "project/device_settings.h"
#include "project/features.h"

#include "ui/scenes/bind/ports/clip_rows.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/velocity_edits.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/services/note_edit_session.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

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

/// @brief A clip with no rows: a loop of sixteen squares at the spec's zoom, its screen facts as @ref facts says.
struct EmptyClipRows final : bind::ClipRowFacts {
	[[nodiscard]] std::array<std::optional<bind::RowFact>, 8> rows_on_screen(ClipAddress, int32_t) const override {
		return {};
	}
	[[nodiscard]] bind::RowCells row_cells(NoteRowAddress, const bind::SquareEdges&) const override { return {}; }
	[[nodiscard]] std::array<bind::SquareFact, bind::kClipRowColumns> squares(NoteRowAddress,
	                                                                          const bind::SquareEdges&) const override {
		return {};
	}
	[[nodiscard]] bind::NoteStarts note_starts(NoteRowAddress, uint32_t, uint32_t) const override { return {}; }
	[[nodiscard]] std::optional<int32_t> row_live_pos(NoteRowAddress) const override { return std::nullopt; }
	[[nodiscard]] bind::OffScreenRows off_screen_rows(ClipAddress) const override { return {}; }
	[[nodiscard]] bind::RowIndices clip_rows(ClipAddress, bind::RowSpan) const override { return {}; }
	[[nodiscard]] std::optional<bind::RowCellsFact> clip_row_cells(ClipAddress, int32_t,
	                                                               const bind::SquareEdges&) const override {
		return std::nullopt;
	}
	[[nodiscard]] std::optional<std::array<bind::PadColour, bind::kClipRowColumns>>
	keyboard_gradient(ClipAddress) const override {
		return std::nullopt;
	}
	[[nodiscard]] std::optional<bind::ClipScreenFacts> screen(ClipAddress) const override { return facts; }
	[[nodiscard]] std::optional<std::string> drum_name(NoteRowAddress) const override { return std::nullopt; }
	static constexpr uint32_t kZoom = 48;
	bind::ClipScreenFacts facts{.loop_length = 16 * kZoom, .max_length = 16 * kZoom}; ///< what `screen` answers
};

/// @brief A clip screen that names the clip's output and does nothing else.
struct NamingScreen final : bind::ClipScreen {
	[[nodiscard]] bind::SaveLoadHold hold() const override { return bind::SaveLoadHold::None; }
	void end_hold() override {}
	bool open_preset_save() override { return false; }
	std::expected<bool, bind::PatternRefusal> open_pattern_save(bool) override { return false; }
	bool open_midi_device_browser(bool) override { return false; }
	std::expected<bool, bind::PatternRefusal> open_pattern_load(bind::PatternPaste, bool) override { return false; }
	bool open_preset_load(deluge::project::TrackKind) override { return false; }
	bool open_menu(bind::MenuOpening) override {
		++menus;
		return false;
	}
	bind::ClearedWhat clear_clip() override {
		++clears;
		return bind::ClearedWhat::Everything;
	}
	void navigate_presets(int8_t) override {}
	[[nodiscard]] bool selecting_midi_cc() const override { return false; }
	bind::MidiCcTurn turn_midi_cc(int8_t, bool) override { return std::nullopt; }
	int menus = 0;  ///< the sound menus opened
	int clears = 0; ///< the clears asked for
	[[nodiscard]] bind::ClipScreenName name(ClipAddress) const override {
		return {.type_text = "SYNTH", .name = "LEAD", .info = "Section 1"};
	}
	[[nodiscard]] bool wrap_editing(ClipAddress) const override { return false; }
	[[nodiscard]] std::string key_name() const override {
		++keys_shown;
		return "C MAJOR";
	}
	bool open_scale_list() override { return false; }
	mutable int32_t keys_shown = 0; ///< how many times the key was read to be shown
};

/// @brief The keyboard facts' current clip, a synth, which the clip screens' own arms (SELECT, BACK) act on.
struct CurrentClip final : bind::KeyboardFacts {
	std::array<uint8_t, 128> none{};
	[[nodiscard]] std::optional<bind::KeyboardClip> current() const override { return bind::KeyboardClip{}; }
	[[nodiscard]] std::optional<deluge::project::KeyboardState>
	keyboard_state(deluge::project::ClipAddress) const override {
		return deluge::project::KeyboardState{};
	}
	[[nodiscard]] bind::PadColour note_colour(deluge::project::ClipAddress, int32_t) const override { return {}; }
	[[nodiscard]] std::span<const uint8_t> highlighted_notes() const override { return none; }
	[[nodiscard]] std::span<const uint8_t> norns_notes() const override { return none; }
	[[nodiscard]] uint32_t highlights_generation() const override { return 0; }
	[[nodiscard]] bool note_in_open_range(int32_t) const override { return false; }
	[[nodiscard]] bind::KeyboardSettings settings() const override { return {}; }
	[[nodiscard]] bind::TickSquare recording_tick_square() const override { return {}; }
	[[nodiscard]] bool note_names_shown() const override { return false; }
};

/// @brief A clip screen holding SAVE or LOAD as `held` says, recording the pattern browsers it opens.
struct HoldingScreen final : bind::ClipScreen {
	bind::SaveLoadHold held = bind::SaveLoadHold::None;
	std::vector<std::string> calls;
	[[nodiscard]] bind::SaveLoadHold hold() const override { return held; }
	void end_hold() override {
		held = bind::SaveLoadHold::None;
		calls.emplace_back("end_hold");
	}
	bool open_preset_save() override { return false; }
	std::expected<bool, bind::PatternRefusal> open_pattern_save(bool) override {
		calls.emplace_back("open_pattern_save");
		return true;
	}
	bool open_midi_device_browser(bool) override { return false; }
	std::expected<bool, bind::PatternRefusal> open_pattern_load(bind::PatternPaste, bool) override {
		calls.emplace_back("open_pattern_load");
		return true;
	}
	bool open_preset_load(deluge::project::TrackKind) override { return false; }
	bool open_menu(bind::MenuOpening) override { return false; }
	bind::ClearedWhat clear_clip() override { return bind::ClearedWhat::Everything; }
	void navigate_presets(int8_t) override {}
	[[nodiscard]] bool selecting_midi_cc() const override { return false; }
	bind::MidiCcTurn turn_midi_cc(int8_t, bool) override { return std::nullopt; }
	[[nodiscard]] bind::ClipScreenName name(ClipAddress) const override { return {}; }
	[[nodiscard]] bool wrap_editing(ClipAddress) const override { return false; }
	[[nodiscard]] std::string key_name() const override { return "C MAJOR"; }
	bool open_scale_list() override { return false; }
};

/// @brief A clip with one row on pad row 0: a note starts on each square of `notes`.
struct OneRowClip final : bind::ClipRowFacts {
	static constexpr uint32_t kZoom = 48;
	bool kit = false;     ///< a kit clip, its one row playing a drum
	int32_t kit_rows = 1; ///< a kit clip's rows, the one on screen and any above it
	bool scale_mode = false;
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
	[[nodiscard]] bind::NoteStarts note_starts(NoteRowAddress, uint32_t, uint32_t) const override { return {}; }
	[[nodiscard]] std::optional<int32_t> row_live_pos(NoteRowAddress) const override { return std::nullopt; }
	[[nodiscard]] bind::OffScreenRows off_screen_rows(ClipAddress) const override { return {}; }
	[[nodiscard]] bind::RowIndices clip_rows(ClipAddress, bind::RowSpan) const override { return {}; }
	[[nodiscard]] std::optional<bind::RowCellsFact> clip_row_cells(ClipAddress, int32_t,
	                                                               const bind::SquareEdges&) const override {
		return std::nullopt;
	}
	[[nodiscard]] std::optional<std::array<bind::PadColour, bind::kClipRowColumns>>
	keyboard_gradient(ClipAddress) const override {
		return std::nullopt;
	}
	[[nodiscard]] std::optional<bind::ClipScreenFacts> screen(ClipAddress) const override {
		return bind::ClipScreenFacts{.scale_mode = scale_mode,
		                             .loop_length = 16 * kZoom,
		                             .kit = kit,
		                             .kit_rows = kit ? kit_rows : 0,
		                             .max_length = 16 * kZoom};
	}
	[[nodiscard]] std::optional<std::string> drum_name(NoteRowAddress) const override {
		return kit ? std::optional<std::string>{"KICK"} : std::nullopt;
	}
};

/// @brief Pad row @p y shows `OneRowClip::kRow` on row 0, nothing elsewhere.
struct RowAt final : bind::VelocityFacts {
	[[nodiscard]] bind::VelocityRow row_squares(deluge::project::RowAddress, bind::LaneWindow) const override {
		return {};
	}
	[[nodiscard]] uint8_t default_velocity(ClipAddress) const override { return 64; }
	[[nodiscard]] std::string row_name(ClipAddress, std::optional<deluge::project::RowAddress>) const override {
		return {};
	}
	[[nodiscard]] std::optional<int32_t> scroll_to_selected_drum(ClipAddress, uint8_t) const override {
		return std::nullopt;
	}
	[[nodiscard]] deluge::project::RowAddress row_at(ClipAddress, uint8_t y) const override;
	[[nodiscard]] bind::FoldLayout fold_layout(ClipAddress, bind::LaneWindow) const override { return {}; }
	void fold_bars(ClipAddress, bind::FoldBars&) const override {}
};

/// @brief The scene opened on `OneRowClip`, its edits recorded.
struct EditFixture {
	OneRowClip rows;
	deluge::ui::scenes::spec::RecordingNoteWrites writes;
	deluge::ui::scenes::spec::RecordingNoteHolds holds;
	deluge::ui::scenes::spec::RecordingAuditionVoices voices;
	deluge::ui::scenes::spec::RecordingNoteEdits edits;
	deluge::ui::scenes::spec::RecordingNoteRowEdits row_edits;
	deluge::ui::scenes::spec::RecordingClipEdits clip_edits;
	deluge::ui::scenes::spec::RecordingDrumCreator creator;
	NamingScreen screen;
	RowAt row_at;
	deluge::ui::scenes::services::NoteEditSession session;
	const deluge::project::Song song{};
	bind::Ports ports{};
	ic::InstrumentClipScene scene;

	EditFixture() {
		ports.clip_rows = &rows;
		ports.note_writes = &writes;
		ports.note_holds = &holds;
		ports.audition_voices = &voices;
		voices.session = &session;
		voices.row = deluge::project::RowAddress{OneRowClip::kRow};
		ports.note_edits = &edits;
		ports.note_session = &session;
		ports.note_row_edits = &row_edits;
		ports.velocity_facts = &row_at;
		ports.clip_edits = &clip_edits;
		ports.drum_creator = &creator;
		ports.clip_screen = &screen;
		scene.set_ports(&ports);
		scene.open(ClipAddress{}, &song);
		scene.timeline().x_zoom = OneRowClip::kZoom;
	}

	/// @brief Pad (@p x, row @p y) pressed or released at @p ms, with @p held down.
	void pad(uint8_t x, bool on, uint32_t ms, const ButtonSet& held = {}, uint8_t y = 0) {
		(void)scene.handle(UiEvent{.kind = UiEvent::Kind::Pad, .x = x, .y = y, .velocity = uint8_t(on ? 100 : 0)},
		                   UiContext{held, {}, false, false, ms, deluge::ui::scenes::deluge_profile()});
	}
	/// @brief Button @p b pressed or released at @p ms, with @p held down.
	bool button(ButtonId b, bool on, uint32_t ms, const ButtonSet& held = {}) {
		return scene
		    .handle(UiEvent{.kind = UiEvent::Kind::Button, .button = b, .on = on},
		            UiContext{held, {}, false, false, ms, deluge::ui::scenes::deluge_profile()})
		    .handled;
	}
	/// @brief A note on row 0's square @p x held, as the host's hold records it in the session.
	void hold_note(uint8_t x, uint32_t ms) {
		pad(x, true, ms);
		(void)session.press({.x = x, .y = 0, .row = OneRowClip::kRow});
	}
	/// @brief Row 0's audition held, as the host's audition records it in the session.
	void audition_row0(uint32_t ms) {
		pad(ic::kAuditionColumn, true, ms);
		session.audition_press(0, deluge::project::RowAddress{OneRowClip::kRow});
	}
	/// @brief A turn of @p encoder by @p delta at @p ms, with @p held down and SHIFT held when @p shift.
	bool turn(deluge::ui::widgets::core::EncoderRole encoder, int8_t delta, uint32_t ms, const ButtonSet& held = {},
	          bool shift = false) {
		return scene
		    .handle(UiEvent{.kind = UiEvent::Kind::Encoder, .encoder = encoder, .delta = delta},
		            UiContext{held, {}, shift, false, ms, deluge::ui::scenes::deluge_profile()})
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

deluge::project::RowAddress RowAt::row_at(ClipAddress, uint8_t y) const {
	if (y == 0) {
		return OneRowClip::kRow;
	}
	return deluge::project::PitchRow{.pitch = static_cast<int16_t>(60 + y)};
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
			if (r.grid.at(x, y) != Color{}) {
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

	it("follows a linear recording past the screen's edge only with nothing open over the view", _ {
		using Write = bind::test::RecordingClipWrites::Call;
		constexpr uint32_t kZoom = EmptyClipRows::kZoom;
		EmptyClipRows rows;
		rows.facts.recording = true;
		rows.facts.unarmed = true;
		rows.facts.playing = true;
		rows.facts.live_pos = 16 * kZoom;
		rows.facts.max_length = 64 * kZoom;
		NamingScreen screen;
		bind::test::RecordingClipWrites clip_writes;
		bind::test::FakeUiFacts ui;
		ui.root_is_current = false;
		bind::test::FakeDeviceSettings device;
		device.values.insert_or_assign(std::string{deluge::project::device_path::kPlayCursor},
		                               deluge::serialization::Value::make_integer(
		                                   static_cast<int32_t>(deluge::project::FlashCursor::SLOW)));
		const deluge::project::Song song{};
		bind::Ports ports{};
		ports.clip_rows = &rows;
		ports.clip_screen = &screen;
		ports.clip_writes = &clip_writes;
		ports.ui = &ui;
		ports.device = &device;
		deluge::ui::scenes::services::NoteEditSession session;
		ports.note_session = &session;
		ic::InstrumentClipScene scene;
		scene.set_ports(&ports);
		scene.open(ClipAddress{}, &song);
		scene.timeline().x_zoom = kZoom;

		GridRig grid;
		grid.begin_tick(0);
		scene.render_grid(grid.frame);
		expect(clip_writes.calls.size()).to_equal(size_t{0});
		expect(scene.timeline().x_scroll).to_equal(int32_t{0});

		ui.root_is_current = true;
		grid.begin_tick(10);
		scene.render_grid(grid.frame);
		expect(scene.timeline().x_scroll).to_equal(static_cast<int32_t>(16 * kZoom));
		expect(clip_writes.calls.size()).to_equal(size_t{1});
		expect(clip_writes.calls.at(0).kind).to_equal(Write::Kind::NAVIGATION);
		expect(clip_writes.calls.at(0).value).to_equal(int64_t{16 * kZoom});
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
		(void)f.button(ButtonId::XEnc, true, 990);
		f.pad(4, true, 1000, holding(ButtonId::XEnc));
		expect(f.writes.calls).to_equal(std::vector<std::string>{"press_square 0.3 192..240 extend"});
	});

	it("turns the held notes' velocity with the horizontal encoder, and nudges them with X held", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		EditFixture f;
		f.writes.pressed = head_at(2 * OneRowClip::kZoom, OneRowClip::kZoom);
		f.pad(2, true, 1000);
		expect(f.turn(deluge::ui::widgets::core::EncoderRole::Horizontal, 2, 1050)).to_be_true();
		expect(f.edits.calls.back()).to_equal(std::string{"change_notes VELOCITY 0.3@96 +2 read"});
		(void)f.button(ButtonId::XEnc, true, 1090, holding(ButtonId::XEnc));
		expect(f.turn(deluge::ui::widgets::core::EncoderRole::Horizontal, 3, 1100, holding(ButtonId::XEnc)))
		    .to_be_true();
		expect(f.writes.calls.back()).to_equal(std::string{"nudge_held +1"});
		expect(popups.last_popup()).to_equal(std::string{"Note nudge: 0"});
	});

	it("shows the error a press met, and holds nothing", _ {
		using deluge::ui::scenes::spec::PopupEvent;
		deluge::ui::scenes::spec::PopupCapture popups;
		EditFixture refused;
		refused.writes.error = bind::ErrorCode{.code = static_cast<int16_t>(deluge::Error::INSUFFICIENT_RAM)};
		refused.pad(2, true, 1000);
		expect(popups.last(PopupEvent::Kind::ERROR_CODE)).to_have_value();
		expect(refused.holds.calls).to_equal(std::vector<std::string>{});
	});

	it("shows the error a nudge of the held notes met, and no nudge", _ {
		using deluge::ui::scenes::spec::PopupEvent;
		deluge::ui::scenes::spec::PopupCapture popups;
		EditFixture f;
		f.writes.pressed = head_at(2 * OneRowClip::kZoom, OneRowClip::kZoom);
		f.pad(2, true, 1000);
		f.writes.error = bind::ErrorCode{.code = static_cast<int16_t>(deluge::Error::INSUFFICIENT_RAM)};
		(void)f.button(ButtonId::XEnc, true, 1090, holding(ButtonId::XEnc));
		(void)f.turn(deluge::ui::widgets::core::EncoderRole::Horizontal, 1, 1100, holding(ButtonId::XEnc));
		expect(f.writes.calls.back()).to_equal(std::string{"nudge_held +1"});
		expect(popups.last(PopupEvent::Kind::ERROR_CODE)).to_have_value();
		expect(popups.last(PopupEvent::Kind::POPUP)).not_().to_have_value("no nudge popup");
	});

	it("names the note a semitone move of the held notes lands on, after the error a press met", _ {
		using deluge::ui::scenes::spec::PopupEvent;
		deluge::ui::scenes::spec::PopupCapture popups;
		EditFixture f;
		f.rows.scale_mode = true;
		f.writes.pressed = head_at(2 * OneRowClip::kZoom, OneRowClip::kZoom);
		f.pad(2, true, 1000);
		f.writes.shown = bind::NoteShown{.note_code = 61, .sharps = true};
		f.writes.error = bind::ErrorCode{.code = static_cast<int16_t>(deluge::Error::INSUFFICIENT_RAM)};
		popups.clear();
		expect(f.turn(deluge::ui::widgets::core::EncoderRole::Vertical, 1, 1100, {}, /*shift=*/true)).to_be_true();
		expect(f.writes.calls.back().starts_with("move_by_semitone")).to_be_true();
		const std::vector<PopupEvent>& seen = popups.events();
		expect(seen.size()).to_equal(size_t{2});
		if (seen.size() == 2) {
			expect(static_cast<int>(seen[0].kind)).to_equal(static_cast<int>(PopupEvent::Kind::ERROR_CODE));
			expect(seen[1].text).to_equal(std::string{"C#3"});
		}
	});

	it("refuses a press while an audition is held", _ {
		EditFixture f;
		f.session.audition_press(0, deluge::project::RowAddress{OneRowClip::kRow});
		f.pad(2, true, 1000);
		expect(f.writes.calls.empty()).to_be_true();
	});
});

describe instrument_clip_rows("scenes/instrument_clip InstrumentClipScene mute and audition pads", ${
	it("auditions a row, drawing its note code before and after the drum selection, and ends the audition on release", _ {
		EditFixture f;
		f.pad(ic::kAuditionColumn, true, 1000);
		f.pad(ic::kAuditionColumn, false, 1100);
		expect(f.voices.calls)
		    .to_equal(std::vector<std::string>{"sound y0 v100", "show y0", "show y0", "silence y0", "ended"});
	});

	it("turns a held note's repeat with Y over an audition only in the note-row editor", _ {
		using deluge::ui::widgets::core::EncoderRole;
		EditFixture root;
		root.audition_row0(1000);
		root.hold_note(3, 1010);
		expect(root.turn(EncoderRole::Vertical, 1, 1020, holding(ButtonId::YEnc))).to_equal(true);
		expect(root.row_edits.calls).to_equal(std::vector<std::string>{});
		EditFixture menu;
		menu.session.take(deluge::ui::scenes::services::NoteSurface::MENU_NOTE_ROW);
		menu.audition_row0(1000);
		menu.hold_note(3, 1010);
		expect(menu.turn(EncoderRole::Vertical, 1, 1020, holding(ButtonId::YEnc))).to_equal(true);
		expect(menu.row_edits.calls).to_equal(std::vector<std::string>{"change_note_repeat 0.3 +1"});
	});

	it("scrolls with SHIFT held in the note-row editor, where the clip view shifts colour", _ {
		const auto shift_turn = [](EditFixture& f, uint32_t ms) {
			(void)f.scene.handle(
			    UiEvent{.kind = UiEvent::Kind::Encoder,
			            .encoder = deluge::ui::widgets::core::EncoderRole::Vertical,
			            .delta = 1},
			    UiContext{holding(ButtonId::Shift), {}, true, false, ms, deluge::ui::scenes::deluge_profile()});
		};
		EditFixture root;
		shift_turn(root, 1000);
		expect(std::ranges::contains(root.row_edits.calls, std::string{"scroll_rows 0 +1"})).to_equal(false);
		EditFixture menu;
		menu.session.take(deluge::ui::scenes::services::NoteSurface::MENU_NOTE_ROW);
		shift_turn(menu, 1000);
		expect(menu.row_edits.calls).to_equal(std::vector<std::string>{"scroll_rows 0 +1"});
		expect(menu.clip_edits.calls).to_equal(std::vector<std::string>{});
	});

	it("toggles wrap editing on CROSS_SCREEN's release with no mode held", _ {
		const auto toggles = [](const EditFixture& f) {
			return std::ranges::count_if(
			    f.clip_edits.calls, [](const std::string& c) { return c.starts_with("toggle_wrap_editing"); });
		};
		EditFixture idle;
		expect(idle.button(ButtonId::CrossScreen, true, 1000)).to_equal(true);
		expect(toggles(idle)).to_equal(std::ptrdiff_t{0});
		expect(idle.button(ButtonId::CrossScreen, false, 1010)).to_equal(true);
		expect(toggles(idle)).to_equal(std::ptrdiff_t{1});
		EditFixture held;
		held.hold_note(3, 1000);
		(void)held.button(ButtonId::CrossScreen, true, 1010);
		(void)held.button(ButtonId::CrossScreen, false, 1020);
		expect(toggles(held)).to_equal(std::ptrdiff_t{0});
	});

	it("steps a held note's or an auditioned row's fill with SYNC_SCALING under the Fill setting", _ {
		const auto fill_setting = [](bind::test::FakeDeviceSettings& device, deluge::project::SyncScalingAction action) {
			device.values.insert_or_assign(
			    std::string{deluge::project::device_path::feature(deluge::project::Feature::SYNC_SCALING_ACTION)},
			    deluge::serialization::Value::make_integer(static_cast<int32_t>(action)));
		};
		const auto fill_steps = [](const EditFixture& f) {
			return std::ranges::count_if(f.edits.calls, [](const std::string& c) {
				return c.starts_with("change_notes FILL") || c.starts_with("change_row FILL");
			});
		};
		bind::test::FakeDeviceSettings device;
		fill_setting(device, deluge::project::SyncScalingAction::FILL);
		EditFixture notes;
		notes.ports.device = &device;
		notes.hold_note(3, 1000);
		expect(notes.button(ButtonId::SyncScaling, true, 1010)).to_equal(true);
		expect(notes.button(ButtonId::SyncScaling, false, 1020)).to_equal(false); // the release is the fill mode's
		expect(fill_steps(notes)).to_equal(std::ptrdiff_t{1});
		EditFixture row;
		row.ports.device = &device;
		row.audition_row0(1000);
		expect(row.button(ButtonId::SyncScaling, true, 1010)).to_equal(true);
		expect(fill_steps(row)).to_equal(std::ptrdiff_t{1});
		EditFixture none;
		none.ports.device = &device;
		expect(none.button(ButtonId::SyncScaling, true, 1010)).to_equal(false);
		bind::test::FakeDeviceSettings scaling;
		fill_setting(scaling, deluge::project::SyncScalingAction::SYNC_SCALING);
		EditFixture off;
		off.ports.device = &scaling;
		off.hold_note(3, 1000);
		expect(off.button(ButtonId::SyncScaling, true, 1010)).to_equal(false);
	});

	it("turns the auditioned row's length, and with X held its rotation", _ {
		EditFixture f;
		f.audition_row0(1000);
		expect(f.turn(deluge::ui::widgets::core::EncoderRole::Horizontal, -1, 1050)).to_be_true();
		expect(f.turn(deluge::ui::widgets::core::EncoderRole::Horizontal, 1, 1100, holding(ButtonId::XEnc)))
		    .to_be_true();
		expect(f.row_edits.calls).to_equal(std::vector<std::string>{"change_length 0.3 -1", "rotate 0.3 +1"});
	});

	it("turns the auditioned row's euclidean events with Y held", _ {
		EditFixture f;
		f.audition_row0(1000);
		expect(f.turn(deluge::ui::widgets::core::EncoderRole::Vertical, 2, 1050, holding(ButtonId::YEnc))).to_be_true();
		expect(f.row_edits.calls).to_equal(std::vector<std::string>{"change_euclidean_events 0.3 +2"});
	});

	it("presses a row's mute pad, but not while a note is held", _ {
		EditFixture f;
		f.pad(ic::kMuteColumn, true, 1000);
		expect(f.row_edits.calls).to_equal(std::vector<std::string>{"mute_pad 0.3"});
		f.writes.pressed = head_at(2 * OneRowClip::kZoom, OneRowClip::kZoom);
		f.pad(2, true, 1100);
		f.pad(ic::kMuteColumn, true, 1150);
		expect(f.row_edits.calls.size()).to_equal(size_t{1});
	});

	it("takes LOAD and KIT over a synth's audition, opening its file selector through the creator", _ {
		EditFixture f;
		f.audition_row0(1000);
		// The press is in the held set as the shell hands it over
		expect(f.button(ButtonId::Load, true, 1050, holding(ButtonId::Load))).to_equal(true);
		expect(f.button(ButtonId::Load, false, 1060)).to_equal(true);
		expect(f.button(ButtonId::Kit, true, 1100, holding(ButtonId::Kit))).to_equal(true);
		expect(f.creator.calls).to_equal(std::vector<std::string>{"open_on_audition", "open_on_audition"});
	});
});

describe instrument_clip_kit("scenes/instrument_clip InstrumentClipScene kit rows", ${
	it("drags the selected kit row while its mute pad is held over its audition alone", _ {
		EditFixture f;
		f.rows.kit = true;
		f.audition_row0(1000);
		f.pad(ic::kMuteColumn, true, 1050);
		expect(f.scene.gestures().has(deluge::ui::shell::Gesture::DraggingKitRow)).to_be_true("dragging while the mute pad is held");
		expect(f.turn(deluge::ui::widgets::core::EncoderRole::Vertical, 1, 1100)).to_be_true();
		f.pad(ic::kMuteColumn, false, 1150);
		expect(f.scene.gestures().has(deluge::ui::shell::Gesture::DraggingKitRow)).to_be_false("the drag ends with the pad's release");
		expect(f.turn(deluge::ui::widgets::core::EncoderRole::Vertical, 1, 1200)).to_be_true();
		expect(f.clip_edits.calls).to_equal(std::vector<std::string>{"move_kit_row 0.3 +1"});
		expect(f.row_edits.calls).to_equal(std::vector<std::string>{"scroll_rows 0 +1"});
	});

	// `origin/main:src/deluge/gui/views/instrument_clip_view.cpp` `InstrumentClipView::padAction`'s mute arm drags only
	// with `isUIModeActiveExclusively(UI_MODE_AUDITIONING)`; a record count-in beside the audition sends the press to
	// the mute pads, whose `mutePadActionUIModes` refuse it too.
	it("neither drags nor mutes the selected kit row from its mute pad during a record count-in", _ {
		EditFixture f;
		deluge::ui::scenes::bind::test::FakeTransport transport;
		f.ports.transport = &transport;
		f.rows.kit = true;
		f.audition_row0(1000);
		transport.count_in = 4;
		f.pad(ic::kMuteColumn, true, 1050);
		f.pad(ic::kMuteColumn, false, 1150);
		expect(f.scene.gestures().has(deluge::ui::shell::Gesture::DraggingKitRow)).to_be_false("no drag");
		expect(f.row_edits.calls).to_equal(std::vector<std::string>{}, "no mute");
	});

	it("opens the drum creator on a pad row with no drum, chooses a drum with SELECT and makes its row on release", _ {
		EditFixture f;
		f.rows.kit = true;
		f.pad(ic::kAuditionColumn, true, 1000, {}, 3);
		expect(f.scene.gestures().has(deluge::ui::shell::Gesture::AddingDrumRow)).to_be_true("adding while the pad is held");
		expect(f.turn(deluge::ui::widgets::core::EncoderRole::Select, 1, 1050, holding(ButtonId::SelectEnc)))
		    .to_be_true();
		f.pad(ic::kAuditionColumn, false, 1100, {}, 3);
		expect(f.scene.gestures().has(deluge::ui::shell::Gesture::AddingDrumRow)).to_be_false("the row made on the release");
		// One row past the kit's one row: pad row 1
		expect(f.creator.calls)
		    .to_equal(std::vector<std::string>{"show_drum none", "show_drum 1", "release y1 drum 1"});
		expect(f.holds.calls).to_equal(std::vector<std::string>{"press_without_row 0"});
	});

	it("makes a MIDI drum for the creator's row, and BACK closes the creator", _ {
		EditFixture f;
		f.rows.kit = true;
		f.pad(ic::kAuditionColumn, true, 1000, {}, 1);
		expect(f.button(ButtonId::Midi, true, 1050)).to_be_true();
		f.pad(ic::kAuditionColumn, false, 1100, {}, 1);
		f.pad(ic::kAuditionColumn, true, 1200, {}, 1);
		expect(f.button(ButtonId::Back, true, 1250)).to_be_true();
		f.pad(ic::kAuditionColumn, false, 1300, {}, 1);
		expect(f.creator.calls)
		    .to_equal(std::vector<std::string>{"show_drum none",
		                                       std::format("create_drum y1 type {}",
		                                                   std::to_underlying(deluge::project::DrumType::MIDI)),
		                                       "show_drum none"});
		expect(f.scene.gestures().has(deluge::ui::shell::Gesture::AddingDrumRow)).to_be_false("BACK closed the creator");
	});

	it("names the drum the creator's MIDI made, and the drum CV put on the auditioned row", _ {
		EditFixture f;
		f.rows.kit = true;
		f.creator.made = bind::DrumShown{.name = "MIDI 1", .type = deluge::project::DrumType::MIDI};
		deluge::ui::scenes::spec::PopupCapture popups;
		f.pad(ic::kAuditionColumn, true, 1000, {}, 1);
		expect(f.button(ButtonId::Midi, true, 1050)).to_be_true();
		expect(popups.last_popup()).to_equal(std::string{"MIDI 1"});
		f.pad(ic::kAuditionColumn, false, 1100, {}, 1);

		EditFixture g;
		g.rows.kit = true;
		g.creator.made = bind::DrumShown{.name = "GATE 3", .type = deluge::project::DrumType::GATE};
		g.audition_row0(2000);
		expect(g.button(ButtonId::Cv, true, 2050)).to_be_true();
		expect(popups.last_popup()).to_equal(std::string{"GATE 3"});
	});

	it("flips the auditioned kit row's drum with SELECT held, naming it, and replaces it with CV", _ {
		EditFixture f;
		f.rows.kit = true;
		f.creator.flipped = 0;
		f.audition_row0(1000);
		f.voices.calls.clear();
		expect(f.turn(deluge::ui::widgets::core::EncoderRole::Select, -1, 1050, holding(ButtonId::SelectEnc)))
		    .to_be_true();
		expect(f.voices.calls).to_equal(std::vector<std::string>{"show y0"});
		expect(f.button(ButtonId::Cv, true, 1100)).to_be_true();
		expect(f.creator.calls)
		    .to_equal(std::vector<std::string>{"flip_auditioned -1",
		                                       std::format("replace_drum type {}",
		                                                   std::to_underlying(deluge::project::DrumType::GATE))});
	});

	it("takes SAVE over one held note, deleting its kit row only while the kit keeps another", _ {
		EditFixture last;
		last.rows.kit = true;
		last.hold_note(2, 1000);
		expect(last.button(ButtonId::Save, true, 1050)).to_be_true();
		expect(last.creator.calls).to_equal(std::vector<std::string>{});

		EditFixture f;
		f.rows.kit = true;
		f.rows.kit_rows = 2;
		f.hold_note(2, 1000);
		expect(f.button(ButtonId::Save, true, 1050)).to_be_true();
		expect(f.creator.calls).to_equal(std::vector<std::string>{"delete_row 0.3 y=0"});
		expect(f.session.count()).to_equal(size_t{0});
	});

	it("deletes the kit's rows without notes with SHIFT, KIT and SAVE", _ {
		EditFixture f;
		f.rows.kit = true;
		ButtonSet held = holding(ButtonId::Shift);
		held.set(ButtonId::Kit, true);
		expect(f.button(ButtonId::Save, true, 1000, held)).to_be_true();
		expect(f.clip_edits.calls).to_equal(std::vector<std::string>{"delete_unused_kit_rows 0"});
	});

	it("says what SHIFT, KIT and SAVE's sweep did: the rows deleted, that a row needs notes, or nothing", _ {
		const auto said = [](bind::RowSweep sweep) {
			deluge::ui::scenes::spec::PopupCapture popups;
			EditFixture f;
			f.rows.kit = true;
			f.clip_edits.sweep = sweep;
			ButtonSet held = holding(ButtonId::Shift);
			held.set(ButtonId::Kit, true);
			(void)f.button(ButtonId::Save, true, 1000, held);
			return popups.seen();
		};
		expect(said(bind::RowSweep::Deleted)).to_equal(std::vector<std::string>{
		    std::string{"popup: "} + deluge::l10n::get(deluge::l10n::String::STRING_FOR_DELETED_UNUSED_ROWS)});
		expect(said(bind::RowSweep::NoNotes)).to_equal(std::vector<std::string>{
		    std::string{"popup: "} + deluge::l10n::get(deluge::l10n::String::STRING_FOR_AT_LEAST_ONE_ROW_NEEDS_TO_HAVE_NOTES)});
		expect(said(bind::RowSweep::NotAKit)).to_equal(std::vector<std::string>{});
	});

	it("shows the error the creator's new drum ran into, and closes the creator", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		EditFixture f;
		f.rows.kit = true;
		f.creator.error = bind::ErrorCode{.code = static_cast<int16_t>(deluge::Error::INSUFFICIENT_RAM)};
		f.pad(ic::kAuditionColumn, true, 1000, {}, 1);
		expect(f.button(ButtonId::Midi, true, 1050)).to_be_true();
		expect(popups.last(deluge::ui::scenes::spec::PopupEvent::Kind::ERROR_CODE)).to_have_value();
		expect(f.scene.gestures().has(deluge::ui::shell::Gesture::AddingDrumRow)).to_be_false("the creator closed");
	});

	it("starts the Drum Randomizer from its pad with LOAD held, and leaves the press to the edit pads otherwise", _ {
		EditFixture f;
		f.rows.kit = true;
		f.pad(15, true, 1000, holding(ButtonId::Load), 2);
		expect(f.creator.calls).to_equal(std::vector<std::string>{"randomize"});
		expect(f.session.count()).to_equal(size_t{0});
	});
});

describe instrument_clip_scale("scenes/instrument_clip InstrumentClipScene scale mode", ${
	using Calls = std::vector<std::string>;

	it("toggles scale mode on a short SCALE press, and not on a held one", _ {
		EditFixture f;
		expect(f.button(ButtonId::Scale, true, 1000)).to_be_true();
		expect(f.button(ButtonId::Scale, false, 1050)).to_be_true();
		expect(f.clip_edits.calls).to_equal(Calls{"hold_scale_button 0", "enter_scale_mode 0 -"});

		EditFixture held;
		(void)held.button(ButtonId::Scale, true, 1000);
		(void)held.button(ButtonId::Scale, false, 1100);
		expect(held.clip_edits.calls).to_equal(Calls{"hold_scale_button 0"});
	});

	it("refuses SCALE on a kit", _ {
		EditFixture f;
		f.rows.kit = true;
		expect(f.button(ButtonId::Scale, true, 1000)).to_be_true();
		(void)f.button(ButtonId::Scale, false, 1050);
		expect(f.clip_edits.calls).to_equal(Calls{});
	});

	it("enters scale mode on the row of the one audition held", _ {
		EditFixture f;
		f.audition_row0(1000);
		(void)f.button(ButtonId::Scale, true, 1050);
		expect(f.clip_edits.calls).to_equal(Calls{"enter_scale_mode 0 -"});
	});

	it("spends a held SCALE on the audition pad pressed, its release toggling nothing", _ {
		EditFixture f;
		(void)f.button(ButtonId::Scale, true, 1000);
		f.pad(ic::kAuditionColumn, true, 1020);
		(void)f.button(ButtonId::Scale, false, 1040);
		expect(f.clip_edits.calls)
		    .to_equal(Calls{"hold_scale_button 0", "enter_scale_mode 0 -"});
		expect(f.session.auditioning()).to_be_false();
	});

	it("learns the scale with LEARN held, entering scale mode first", _ {
		EditFixture f;
		(void)f.button(ButtonId::Scale, true, 1000, holding(ButtonId::Learn));
		expect(f.clip_edits.calls).to_equal(Calls{"enter_scale_mode 0 -", "learn_user_scale 0"});
	});

	it("shows what a scale command did: the refusal, the key, then USER over it", _ {
		using Outcome = deluge::ui::scenes::bind::ScaleOutcome;
		{
			deluge::ui::scenes::spec::PopupCapture popups;
			EditFixture f;
			f.clip_edits.scale_outcome = Outcome{.ran = true, .refused = true};
			(void)f.button(ButtonId::Scale, true, 1000);
			(void)f.button(ButtonId::Scale, false, 1050);
			expect(popups.last_popup()).to_equal(std::string{"Can't enter scale mode, MIDI transpose is chromatic"});
			expect(f.screen.keys_shown).to_equal(0);
		}
		{
			deluge::ui::scenes::spec::PopupCapture popups;
			EditFixture f;
			f.clip_edits.scale_outcome = Outcome{.ran = true, .key = true};
			(void)f.button(ButtonId::Scale, true, 1000);
			(void)f.button(ButtonId::Scale, false, 1050);
			expect(f.screen.keys_shown).to_equal(1);
			expect(popups.last_popup()).to_equal(std::string{"C MAJOR"}); // the scene shows the key the port names
		}
		{
			deluge::ui::scenes::spec::PopupCapture popups;
			EditFixture f;
			f.clip_edits.scale_outcome = Outcome{.ran = true, .user = true};
			(void)f.button(ButtonId::Scale, true, 1000, holding(ButtonId::Learn));
			expect(popups.last_popup()).to_equal(std::string{"USER"});
		}
	});

	it("lets the held notes go before a scale change", _ {
		EditFixture f;
		f.hold_note(2, 1000);
		(void)f.button(ButtonId::Scale, true, 1050);
		expect(f.session.count()).to_equal(size_t{0});
		expect(f.holds.calls.back()).to_equal(std::string{"end_press y0"});
	});
});
describe instrument_clip_navigation("scenes/instrument_clip InstrumentClipScene navigation and quantize", ${
	using Calls = std::vector<std::string>;
	using Write = deluge::ui::scenes::bind::test::RecordingClipWrites::Call;
	using deluge::ui::widgets::core::EncoderRole;

	/// @brief The fixture with the commands, writes, clipboard and device bound, quantize on as @p quantize says.
	struct NavFixture : EditFixture {
		deluge::ui::scenes::spec::RecordingClipCommands commands;
		deluge::ui::scenes::bind::test::RecordingClipWrites clip_writes;
		deluge::ui::scenes::spec::RecordingNoteClipboard clipboard;
		deluge::ui::scenes::bind::test::FakeDeviceSettings device;
		HoldingScreen screen;
		explicit NavFixture(bool quantize = true) {
			device.values.insert_or_assign(
			    std::string{deluge::project::device_path::feature(deluge::project::Feature::QUANTIZE)},
			    deluge::serialization::Value::make_integer(quantize ? 1 : 0));
			ports.clip_commands = &commands;
			ports.clip_writes = &clip_writes;
			ports.note_clipboard = &clipboard;
			ports.device = &device;
			ports.clip_screen = &screen;
		}
		/// @return The triplets and navigation writes made, each as "<kind> <value> <zoom>".
		[[nodiscard]] Calls writes_made() const {
			Calls out;
			for (const Write& w : clip_writes.calls) {
				if (w.kind == Write::Kind::TRIPLETS || w.kind == Write::Kind::NAVIGATION) {
					out.push_back(std::format("{} {} {}", w.kind == Write::Kind::TRIPLETS ? "triplets" : "navigation",
					                          w.value, w.x_zoom));
				}
			}
			return out;
		}
	};

	it("starts a quantize on the first tempo detent over an audition, quantizes on the next and stops on the release", _ {
		NavFixture f;
		f.audition_row0(1000);
		expect(f.turn(EncoderRole::Tempo, 1, 1010)).to_be_true();
		expect(f.commands.calls).to_equal(Calls{"start_quantize 0"});
		expect(f.clip_edits.calls).to_equal(Calls{});
		expect(f.turn(EncoderRole::Tempo, 1, 1020)).to_be_true();
		expect(f.clip_edits.calls.size()).to_equal(size_t{1});
		expect(f.clip_edits.calls[0].starts_with("quantize 0")).to_be_true();
		f.pad(ic::kAuditionColumn, false, 1030);
		f.session.audition_release(0);
		expect(f.commands.calls.back()).to_equal(std::string{"stop_quantize 0"});
	});

	it("leaves the tempo turn to the tempo with no audition, or with the feature off", _ {
		NavFixture f;
		expect(f.turn(EncoderRole::Tempo, 1, 1000)).to_be_false();
		NavFixture off{false};
		off.audition_row0(1000);
		expect(off.turn(EncoderRole::Tempo, 1, 1010)).to_be_false();
		expect(off.commands.calls).to_equal(Calls{});
	});

	it("refuses the edit pads while a quantize runs", _ {
		NavFixture f;
		f.audition_row0(1000);
		(void)f.turn(EncoderRole::Tempo, 1, 1010);
		const size_t holds = f.holds.calls.size();
		f.pad(3, true, 1020, {}, 1);
		expect(f.holds.calls.size()).to_equal(holds);
	});

	it("takes TEMPO's press and release over an audition as the quantize-all hint", _ {
		NavFixture f;
		expect(f.button(ButtonId::TempoEnc, true, 1000)).to_be_false();
		f.audition_row0(1010);
		expect(f.button(ButtonId::TempoEnc, true, 1020)).to_be_true();
		expect(f.button(ButtonId::TempoEnc, false, 1030)).to_be_true();
	});

	it("toggles triplets, writing the song's", _ {
		NavFixture f;
		expect(f.button(ButtonId::Triplets, true, 1000)).to_be_true();
		expect(f.writes_made()).to_equal(Calls{"triplets 1 64"});
	});

	it("zooms in with X held, writing the song's navigation", _ {
		NavFixture f;
		(void)f.button(ButtonId::XEnc, true, 1000);
		expect(f.turn(EncoderRole::Horizontal, 1, 1010, holding(ButtonId::XEnc))).to_be_true();
		expect(f.writes_made()).to_equal(Calls{std::format("navigation 0 {}", OneRowClip::kZoom / 2)});
		expect(f.scene.sliding()).to_be_true();
	});

	it("copies the screen's notes with LEARN and X, and SHIFT pastes them", _ {
		NavFixture f;
		(void)f.button(ButtonId::XEnc, true, 1000, holding(ButtonId::Learn));
		(void)f.scene.handle(UiEvent{.kind = UiEvent::Kind::Button, .button = ButtonId::XEnc, .on = true},
		                     UiContext{holding(ButtonId::Learn), {}, true, false, 1010, deluge::ui::scenes::deluge_profile()});
		expect(f.clipboard.calls.size()).to_equal(size_t{2});
		expect(f.clipboard.calls[0].starts_with("copy_notes")).to_be_true();
		expect(f.clipboard.calls[1].starts_with("paste_notes")).to_be_true();
	});

	it("opens the pattern browsers on X with SAVE or LOAD held, ending the hold", _ {
		NavFixture f;
		f.screen.held = bind::SaveLoadHold::Load;
		(void)f.button(ButtonId::XEnc, true, 1000);
		f.screen.held = bind::SaveLoadHold::Save;
		(void)f.button(ButtonId::XEnc, true, 1010);
		expect(f.screen.calls).to_equal(Calls{"end_hold", "open_pattern_load", "end_hold", "open_pattern_save"});
	});
});
describe instrument_clip_screens("scenes/instrument_clip InstrumentClipScene screens, learn and song macros", ${
	using Calls = std::vector<std::string>;

	/// @brief The fixture with the commands and the song's macros bound.
	struct ScreenFixture : EditFixture {
		deluge::ui::scenes::spec::RecordingClipCommands commands;
		deluge::ui::scenes::bind::test::FakeSessionMacros macros;
		ScreenFixture() {
			ports.clip_commands = &commands;
			ports.macros = &macros;
		}
	};

	it("draws the resting name screen on a 48- and a 64-row panel", _ {
		const EmptyClipRows rows;
		NamingScreen screen;
		const deluge::project::Song song{};
		bind::Ports ports{};
		ports.clip_rows = &rows;
		ports.clip_screen = &screen;
		ic::InstrumentClipScene scene;
		scene.set_ports(&ports);
		scene.open(ClipAddress{}, &song);
		const auto lit_rows = [](auto& rig, int height) {
			int first = height;
			int last = -1;
			for (int y = 0; y < height; ++y) {
				for (int x = 0; x < 128; ++x) {
					if (rig.lit(x, y)) {
						first = std::min(first, y);
						last = std::max(last, y);
					}
				}
			}
			return std::pair{first, last};
		};
		Rig48 short_panel;
		short_panel.begin_tick(0);
		scene.render_oled(deluge::ui::shell::SurfaceRole::Main, short_panel.frame);
		deluge::ui::test::Rig64 tall_panel;
		tall_panel.begin_tick(0);
		scene.render_oled(deluge::ui::shell::SurfaceRole::Main, tall_panel.frame);
		const auto [first48, last48] = lit_rows(short_panel, 48);
		const auto [first64, last64] = lit_rows(tall_panel, 64);
		expect(last48).to_be_greater_than(first48);
		expect(last64).to_be_greater_than(first64);
		expect(last64).to_be_less_than(64);
	});

	it("learns a mute pad and an audition pad with LEARN held, on the press and the release", _ {
		ScreenFixture f;
		f.pad(ic::kMuteColumn, true, 1000, holding(ButtonId::Learn));
		f.pad(ic::kMuteColumn, false, 1010, holding(ButtonId::Learn));
		f.pad(ic::kAuditionColumn, true, 1020, holding(ButtonId::Learn));
		f.pad(ic::kAuditionColumn, false, 1030, holding(ButtonId::Learn));
		expect(f.commands.calls.size()).to_equal(size_t{4});
		expect(f.commands.calls[0].starts_with("learn_mute_pad")).to_be_true();
		expect(f.commands.calls[0].ends_with(" on")).to_be_true();
		expect(f.commands.calls[1].ends_with(" off")).to_be_true();
		expect(f.commands.calls[2].starts_with("learn_audition_pad")).to_be_true();
		expect(f.row_edits.calls).to_equal(Calls{});
	});

	it("runs a row's song macro on a mute pad's release while SESSION is held from rest", _ {
		ScreenFixture f;
		(void)f.button(ButtonId::Session, true, 1000);
		expect(f.scene.session_held()).to_be_true();
		f.pad(ic::kMuteColumn, true, 1010, holding(ButtonId::Session), 2);
		expect(f.macros.activations.size()).to_equal(size_t{0});
		f.pad(ic::kMuteColumn, false, 1020, holding(ButtonId::Session), 2);
		expect(f.macros.activations.size()).to_equal(size_t{1});
		expect(static_cast<int>(f.macros.activations[0].first)).to_equal(2);
		expect(f.row_edits.calls).to_equal(Calls{});
		(void)f.button(ButtonId::Session, false, 1030);
		expect(f.scene.session_held()).to_be_false();
	});

	it("takes no SESSION hold over a held note", _ {
		ScreenFixture f;
		f.hold_note(2, 1000);
		(void)f.button(ButtonId::Session, true, 1010);
		expect(f.scene.session_held()).to_be_false();
	});
});

describe instrument_clip_modes("scenes/instrument_clip InstrumentClipScene mode switches and menu editors", ${
	using Calls = std::vector<std::string>;
	struct ModeFixture : EditFixture {
		deluge::ui::scenes::spec::RecordingClipCommands commands;
		deluge::ui::scenes::bind::test::RecordingRootViews views;
		ModeFixture() {
			ports.clip_commands = &commands;
			ports.root_views = &views;
		}
	};

	it("leaves for the keyboard and the automation view from rest, and for neither over a held note", _ {
		ModeFixture f;
		(void)f.button(ButtonId::Keyboard, true, 1000);
		(void)f.button(ButtonId::Keyboard, false, 1010);
		(void)f.button(ButtonId::Clip, true, 1020);
		(void)f.button(ButtonId::Clip, false, 1030);
		expect(f.views.calls).to_equal(Calls{"keyboard", "automation"});
		f.hold_note(2, 1040);
		(void)f.button(ButtonId::Keyboard, true, 1050);
		(void)f.button(ButtonId::Clip, true, 1060);
		// The note's press asks the menu for a shortcut first, as legacy's edit pad does
		expect(f.views.calls).to_equal(Calls{"keyboard", "automation", "shortcut 2 0 on"});
	});

	it("leaves for the session or the arranger on SESSION's short press alone", _ {
		ModeFixture f;
		(void)f.button(ButtonId::Session, true, 1000);
		(void)f.button(ButtonId::Session, false, 1000 + 100);
		expect(f.views.calls).to_equal(Calls{"session"});
		(void)f.button(ButtonId::Session, true, 2000);
		(void)f.button(ButtonId::Session, false, 2000 + 600);
		expect(f.views.calls).to_equal(Calls{"session"});
	});

	it("opens the note editor over a held note and the note-row editor over an audition", _ {
		ModeFixture f;
		f.hold_note(2, 1000);
		(void)f.button(ButtonId::SelectEnc, true, 1010);
		expect(f.commands.calls).to_equal(Calls{"open_note_editor 0"});
		ModeFixture g;
		g.audition_row0(1000);
		(void)g.button(ButtonId::SelectEnc, true, 1010);
		expect(g.commands.calls).to_equal(Calls{"open_note_row_editor 0"});
	});

	it("refuses the note-row editor over two auditioned rows with main's popup, opening nothing", _ {
		deluge::ui::scenes::spec::PopupCapture popups;
		ModeFixture f;
		f.audition_row0(1000);
		f.pad(ic::kAuditionColumn, true, 1005, {}, 1);
		f.session.audition_press(1, deluge::project::RowAddress{OneRowClip::kRow});
		(void)f.button(ButtonId::SelectEnc, true, 1010);
		expect(f.commands.calls).to_equal(Calls{});
		expect(popups.last_popup()).to_equal(std::string{"Please select only one row"});
	});

	it("opens the automation view's velocity editor from the shortcut pad over an audition", _ {
		ModeFixture f;
		f.audition_row0(1000);
		f.pad(15, true, 1010, {}, 1);
		expect(f.views.calls).to_equal(Calls{"automation velocity 15 1"});
		ModeFixture g;
		g.pad(15, true, 1010, {}, 1);
		expect(g.views.calls).to_equal(Calls{"shortcut 15 1 on"});
	});

	// `origin/main:src/deluge/playback/playback_handler.cpp` `setupPlaybackUsingInternalClock` set
	// `UI_MODE_RECORD_COUNT_IN` and `StemExport::startStemExportProcess` `UI_MODE_STEM_EXPORT`: every arm of
	// `InstrumentClipView::buttonAction` and `InstrumentClipMinder::buttonAction` asking for no mode refused under them.
	it("opens no sound menu on SELECT during a record count-in, as it does from rest", _ {
		ModeFixture f;
		CurrentClip current;
		f.ports.keyboard = &current;
		deluge::ui::scenes::bind::test::FakeTransport transport;
		f.ports.transport = &transport;
		(void)f.button(ButtonId::SelectEnc, true, 1000);
		(void)f.button(ButtonId::SelectEnc, false, 1010);
		expect(f.screen.menus).to_equal(1, "the control: from rest");
		transport.count_in = 4;
		(void)f.button(ButtonId::SelectEnc, true, 1020);
		(void)f.button(ButtonId::SelectEnc, false, 1030);
		expect(f.screen.menus).to_equal(1, "none during the count-in");
	});

	it("leaves for no other view on KEYBOARD, CLIP or SESSION while a drum stem export runs", _ {
		ModeFixture f;
		deluge::ui::scenes::bind::test::FakeAudioFacts audio;
		f.ports.audio = &audio;
		audio.export_progress = bind::StemExportProgress{.done = 0, .total = 4, .kind = bind::StemExportKind::Drums};
		for (const ButtonId b : {ButtonId::Keyboard, ButtonId::Clip, ButtonId::Session}) {
			(void)f.button(b, true, 1000);
			(void)f.button(b, false, 1010);
		}
		expect(f.views.calls).to_equal(Calls{});
	});

	it("neither clears the clip on BACK with X held nor edits a square or a mute pad during a record count-in", _ {
		ModeFixture f;
		CurrentClip current;
		f.ports.keyboard = &current;
		deluge::ui::scenes::bind::test::FakeTransport transport;
		f.ports.transport = &transport;
		(void)f.button(ButtonId::Back, true, 990, holding(ButtonId::XEnc));
		expect(f.screen.clears).to_equal(1, "the control: BACK with X held from rest");
		transport.count_in = 4;
		(void)f.button(ButtonId::Back, true, 1000, holding(ButtonId::XEnc));
		(void)f.button(ButtonId::Back, false, 1010, holding(ButtonId::XEnc));
		expect(f.screen.clears).to_equal(1, "BACK with X held");
		f.writes.pressed = head_at(2 * OneRowClip::kZoom, OneRowClip::kZoom);
		f.pad(2, true, 1020);
		f.pad(2, false, 1030);
		expect(f.writes.calls).to_equal(Calls{}, "the grid");
		f.pad(ic::kMuteColumn, true, 1040);
		f.pad(ic::kMuteColumn, false, 1050);
		expect(f.row_edits.calls).to_equal(Calls{}, "the mute pad");
		transport.count_in = 0;
		f.pad(ic::kMuteColumn, true, 1060);
		expect(f.row_edits.calls.size()).to_equal(size_t{1}, "the control: the mute pad after the count-in");
	});
});
// clang-format on

DELUGE_SPEC(instrument_clip_scene_spec, instrument_clip_open, instrument_clip_edit_pads, instrument_clip_rows,
            instrument_clip_kit, instrument_clip_scale, instrument_clip_navigation, instrument_clip_screens,
            instrument_clip_modes)
