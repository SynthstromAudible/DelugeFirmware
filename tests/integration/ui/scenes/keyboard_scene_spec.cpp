/// @file
/// @brief The keyboard scene's recording tick square, which legacy hands to the PIC rather than the pad image, and the
///        requests whose effect only the root host carries out.

#include "fakes.h"
#include "project/clip_address.h"
#include "project/drum_type.h"
#include "project/keyboard_state.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "support/popup_capture.h"
#include "support/scene_steps.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_notes.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/pad_colour.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/profile.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/views/grid/playhead.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/grid/columns.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "support/spec_main.h"

import deluge.music.core;

#include "cppspec.hpp"

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace grid = deluge::ui::widgets::grid;

/// @brief Facts with a synth clip on screen, or none, and a recording tick square.
struct TickFacts final : bind::KeyboardFacts {
	bind::TickSquare square;
	bool has_clip = false;
	bool on_automation = false;
	std::array<uint8_t, 128> none{};
	[[nodiscard]] std::optional<bind::KeyboardClip> current() const override {
		if (!has_clip) {
			return std::nullopt;
		}
		bind::KeyboardClip clip{};
		clip.kind = deluge::project::TrackKind::SYNTH;
		clip.on_automation = on_automation;
		return clip;
	}
	[[nodiscard]] std::optional<deluge::project::KeyboardState>
	keyboard_state(deluge::project::ClipAddress) const override {
		return has_clip ? std::optional<deluge::project::KeyboardState>{deluge::project::KeyboardState{}}
		                : std::nullopt;
	}
	[[nodiscard]] bind::PadColour note_colour(deluge::project::ClipAddress, int32_t) const override { return {}; }
	[[nodiscard]] std::span<const uint8_t> highlighted_notes() const override { return none; }
	[[nodiscard]] std::span<const uint8_t> norns_notes() const override { return none; }
	[[nodiscard]] uint32_t highlights_generation() const override { return 0; }
	[[nodiscard]] bool note_in_open_range(int32_t) const override { return false; }
	[[nodiscard]] bind::KeyboardSettings settings() const override { return {}; }
	[[nodiscard]] bind::TickSquare recording_tick_square() const override { return square; }
	[[nodiscard]] bool note_names_shown() const override { return names_shown; }
	bool names_shown = true;
};

/// @brief Note play that records each start and end.
struct RecordingNotes final : bind::ClipNotes {
	std::string log;
	bind::NoteOnResult note_on(bind::PadNote note, uint8_t, std::array<int16_t, 3>, bind::NoteOnCause) override {
		log += "on " + std::to_string(note.note) + ";";
		return {.sounded = true};
	}
	void note_off(bind::PadNote note) override { log += "off " + std::to_string(note.note) + ";"; }
	void select_drum(bind::PadNote) override {}
	void set_auditioning(bool) override {}
};

/// @brief Clip edits that record which view the clip goes back to, and do nothing else.
struct ViewEdits final : bind::ClipEdits {
	std::string log;
	bind::ScaleOutcome enter_scale_mode(deluge::project::ClipAddress, bind::ScaleEntry) override {
		return {.ran = false};
	}
	bool exit_scale_mode(deluge::project::ClipAddress, bind::ScalePresentation) override { return false; }
	bool hold_scale_button(deluge::project::ClipAddress) override { return false; }
	void release_scale_button() override {}
	bind::ScaleOutcome root_from_row(deluge::project::ClipAddress, uint8_t) override { return {.ran = false}; }
	bind::ScaleOutcome learn_user_scale(deluge::project::ClipAddress) override { return {.ran = false}; }
	bool change_root_note(deluge::project::ClipAddress, int8_t) override { return false; }
	bool cycle_scale() override { return false; }
	bool set_scale(deluge::music::ScaleChoice) override { return false; }
	bool change_device(deluge::project::ClipAddress, deluge::project::TrackKind) override { return false; }
	std::expected<bool, deluge::ui::scenes::bind::ErrorCode> add_kit_row(deluge::project::ClipAddress) override {
		return false;
	}
	void set_affect_entire(deluge::project::ClipAddress, bool) override {}
	void toggle_wrap_editing(deluge::project::ClipAddress, std::optional<deluge::project::RowAddress>) override {}
	void set_on_keyboard(deluge::project::ClipAddress, bool) override {}
	void set_on_automation(deluge::project::ClipAddress, bool on) override { log += on ? "automation;" : "clip;"; }
	void shift_colour(deluge::project::ClipAddress, int32_t) override {}
	void set_keyboard_state(deluge::project::ClipAddress, const deluge::project::KeyboardState&) override {}
	std::vector<deluge::project::NoteRowAddress>
	quantize(deluge::project::ClipAddress, std::optional<std::span<const deluge::project::NoteRowAddress>>, int8_t,
	         uint32_t) override {
		return {};
	}
	bool transpose_screen(deluge::project::ClipAddress, int32_t, int32_t, int8_t, bool) override { return false; }
	std::expected<bool, bind::ErrorCode> create_drum(deluge::project::NoteRowAddress,
	                                                 deluge::project::DrumType) override {
		return false;
	}
	std::expected<std::optional<deluge::project::NoteRowAddress>, bind::ErrorCode>
	create_drum_row(deluge::project::ClipAddress, bind::KitRowEnd, deluge::project::DrumType) override {
		return std::nullopt;
	}
	bool delete_kit_row(deluge::project::NoteRowAddress) override { return false; }
	bind::RowSweep delete_unused_kit_rows(deluge::project::ClipAddress) override { return bind::RowSweep::NotAKit; }
	bool move_kit_row(deluge::project::NoteRowAddress, int32_t) override { return false; }
	bool reorder_kit_row(deluge::project::NoteRowAddress, deluge::project::NoteRowAddress) override { return false; }
	std::expected<std::optional<deluge::project::KitRowId>, bind::ErrorCode> flip_drum(deluge::project::NoteRowAddress,
	                                                                                   int8_t) override {
		return std::nullopt;
	}
	void remove_drum(deluge::project::ClipAddress, deluge::project::KitRowId) override {}
};

/// @brief A button event.
deluge::ui::shell::UiEvent press(deluge::ui::shell::ButtonId b, bool on) {
	return deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::Button, .on = on, .button = b};
}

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

	it("asks the root host for song view on SESSION", _ {
		using deluge::ui::shell::ButtonId;
		using deluge::ui::shell::UiEvent;
		TickFacts facts;
		facts.has_clip = true;
		bind::test::RecordingRootViews views;
		bind::Ports ports{};
		ports.keyboard = &facts;
		ports.root_views = &views;
		auto& scene = deluge::ui::scenes::keyboard::keyboard_scene();
		scene.set_ports(&ports);
		scene.reset();
		deluge::ui::shell::ButtonSet held;
		deluge::ui::widgets::core::PadMask pads{};
		const deluge::ui::shell::UiContext ctx{held, pads, false, false, 0, deluge::ui::scenes::deluge_profile()};
		(void)scene.handle(UiEvent{.kind = UiEvent::Kind::Button, .on = true, .button = ButtonId::Session}, ctx);
		std::string calls;
		for (const std::string& call : views.calls) {
			calls += call + ";";
		}
		expect(calls).to_equal(std::string{"session;"});
		scene.set_ports(nullptr);
	});

	// `UI_MODE_RECORD_COUNT_IN` (`origin/main:src/deluge/playback/playback_handler.cpp`
	// `setupPlaybackUsingInternalClock`) closed `KeyboardScreen::buttonAction`'s SESSION and KEYBOARD arms, which ask
	// for no mode.
	it("leaves for no other view on SESSION or KEYBOARD during a record count-in", _ {
		using deluge::ui::shell::ButtonId;
		using deluge::ui::shell::UiEvent;
		TickFacts facts;
		facts.has_clip = true;
		bind::test::RecordingRootViews views;
		bind::test::FakeTransport transport;
		transport.count_in = 4;
		bind::Ports ports{};
		ports.keyboard = &facts;
		ports.root_views = &views;
		ports.transport = &transport;
		auto& scene = deluge::ui::scenes::keyboard::keyboard_scene();
		scene.set_ports(&ports);
		scene.reset();
		deluge::ui::shell::ButtonSet held;
		deluge::ui::widgets::core::PadMask pads{};
		const deluge::ui::shell::UiContext ctx{held, pads, false, false, 0, deluge::ui::scenes::deluge_profile()};
		(void)scene.handle(press(ButtonId::Session, true), ctx);
		(void)scene.handle(press(ButtonId::Session, false), ctx);
		(void)scene.handle(press(ButtonId::Keyboard, true), ctx);
		(void)scene.handle(press(ButtonId::Keyboard, false), ctx);
		expect(views.calls).to_equal(std::vector<std::string>{});
		scene.reset();
		scene.set_ports(nullptr);
	});

	it("goes back to the clip's own view when KEYBOARD is let go unused, and stays while a note is held", _ {
		using deluge::ui::shell::ButtonId;
		using deluge::ui::shell::UiEvent;
		TickFacts facts;
		facts.has_clip = true;
		bind::test::RecordingRootViews views;
		bind::Ports ports{};
		ports.keyboard = &facts;
		ports.root_views = &views;
		auto& scene = deluge::ui::scenes::keyboard::keyboard_scene();
		scene.set_ports(&ports);
		scene.reset();
		deluge::ui::shell::ButtonSet held;
		deluge::ui::widgets::core::PadMask pads{};
		const deluge::ui::shell::UiContext ctx{held, pads, false, false, 0, deluge::ui::scenes::deluge_profile()};
		(void)scene.handle(press(ButtonId::Keyboard, true), ctx);
		(void)scene.handle(press(ButtonId::Keyboard, false), ctx);
		facts.on_automation = true;
		(void)scene.handle(press(ButtonId::Keyboard, true), ctx);
		(void)scene.handle(press(ButtonId::Keyboard, false), ctx);
		(void)scene.handle(UiEvent{.kind = UiEvent::Kind::Pad, .x = 3, .y = 3, .velocity = 64, .on = true}, ctx);
		(void)scene.handle(press(ButtonId::Keyboard, true), ctx);
		(void)scene.handle(press(ButtonId::Keyboard, false), ctx);
		std::string calls;
		for (const std::string& call : views.calls) {
			calls += call + ";";
		}
		// The pad asks the shortcut first; with it held, KEYBOARD leaves nothing.
		expect(calls).to_equal(std::string{"instrument clip;automation;shortcut 3 3 on;"});
		scene.reset();
		scene.set_ports(nullptr);
	});

	it("turns the clip's own view between the clip view and its automation view on CLIP", _ {
		using deluge::ui::shell::ButtonId;
		TickFacts facts;
		facts.has_clip = true;
		ViewEdits edits;
		bind::Ports ports{};
		ports.keyboard = &facts;
		ports.clip_edits = &edits;
		auto& scene = deluge::ui::scenes::keyboard::keyboard_scene();
		scene.set_ports(&ports);
		scene.reset();
		deluge::ui::shell::ButtonSet held;
		deluge::ui::widgets::core::PadMask pads{};
		const deluge::ui::shell::UiContext ctx{held, pads, false, false, 0, deluge::ui::scenes::deluge_profile()};
		(void)scene.handle(press(ButtonId::Clip, true), ctx);
		(void)scene.handle(press(ButtonId::Clip, false), ctx);
		facts.on_automation = true;
		(void)scene.handle(press(ButtonId::Clip, true), ctx);
		expect(edits.log).to_equal(std::string{"automation;clip;"});
		scene.set_ports(nullptr);
	});

	it("ends every held note when the code outside asks (exitAuditionMode)", _ {
		using deluge::ui::shell::UiEvent;
		TickFacts facts;
		facts.has_clip = true;
		RecordingNotes notes;
		bind::Ports ports{};
		ports.keyboard = &facts;
		ports.clip_notes = &notes;
		auto& scene = deluge::ui::scenes::keyboard::keyboard_scene();
		scene.set_ports(&ports);
		scene.reset();
		deluge::ui::shell::ButtonSet held;
		deluge::ui::widgets::core::PadMask pads{};
		const deluge::ui::shell::UiContext ctx{held, pads, false, false, 0, deluge::ui::scenes::deluge_profile()};
		(void)scene.handle(UiEvent{.kind = UiEvent::Kind::Pad, .x = 3, .y = 3, .velocity = 64, .on = true}, ctx);
		(void)scene.handle(UiEvent{.kind = UiEvent::Kind::Pad, .x = 5, .y = 3, .velocity = 64, .on = true}, ctx);
		expect(notes.log).to_equal(std::string{"on 68;on 70;"});
		notes.log.clear();
		scene.exit_audition();
		// Both end, in whichever order the held set lists them.
		const bool both = notes.log == "off 68;off 70;" || notes.log == "off 70;off 68;";
		expect(both ? std::string{"off 68 and off 70"} : notes.log).to_equal(std::string{"off 68 and off 70"});
		expect(static_cast<int>(scene.notes().count)).to_equal(0);
		scene.reset();
		scene.set_ports(nullptr);
	});

	it("names a played note only while the view is the current UI, not under a menu", _ {
		using deluge::ui::shell::UiEvent;
		TickFacts facts;
		facts.has_clip = true;
		RecordingNotes notes;
		bind::Ports ports{};
		ports.keyboard = &facts;
		ports.clip_notes = &notes;
		auto& scene = deluge::ui::scenes::keyboard::keyboard_scene();
		scene.set_ports(&ports);
		scene.reset();
		deluge::ui::shell::ButtonSet held;
		deluge::ui::widgets::core::PadMask pads{};
		const deluge::ui::shell::UiContext ctx{held, pads, false, false, 0, deluge::ui::scenes::deluge_profile()};
		const auto popups = [&](bool shown) {
			facts.names_shown = shown;
			deluge::ui::scenes::spec::PopupCapture capture{deluge::ui::scenes::spec::PopupCapture::Mode::RECORD};
			(void)scene.handle(UiEvent{.kind = UiEvent::Kind::Pad, .x = 3, .y = 3, .velocity = 64, .on = true}, ctx);
			(void)scene.handle(UiEvent{.kind = UiEvent::Kind::Pad, .x = 3, .y = 3, .velocity = 0, .on = false}, ctx);
			return deluge::ui::test::differential::popups_text(capture.events());
		};
		expect(popups(true)).to_equal(std::string{"popup G#3\ncancel\n"});
		expect(popups(false)).to_equal(std::string{"cancel\n"});
		scene.reset();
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
