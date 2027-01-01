/// @file
/// @brief `AudioClipScene` driven through a real `Shell` over `uitest::FakeSurfaceSet`, against a real `AudioClip` and
/// a
///        real `Sample`: its registration and layer traits, scroll and zoom from the song, the play cursor, the slides,
///        the SHIFT overview, the OLED page, BACK's claim, undo of a clear, the length refusal and the edit routing.
///
/// @par The sample fixture, and why it never touches the card
///
/// Identical in shape and reason to `marker_scene_spec.cpp`'s and `slicer_scene_spec.cpp`'s: a spec process has no
/// mounted card, so the fixture seeds the sample's peak index (`support/peak_seed.h`) with every block complete and
/// its level-0 value kept. A column on 256-frame block boundaries is answered from the index with no frame read.
///
/// @par What is NOT covered here, and why
///
///   * **The `UI_MODE_HOLDING_SONG_BUTTON` macro arm of `renderSidebar`.** Compared against legacy in
///   * **The four `PadLEDs` (`origin/main:src/deluge/hid/led/pad_leds.h`) transition modes**
///     (`UI_MODE_INSTRUMENT_CLIP_COLLAPSING`, `UI_MODE_IMPLODE_ANIMATION`, `UI_MODE_EXPLODE_ANIMATION`,
///     `UI_MODE_AUDIO_CLIP_COLLAPSING`). The port carries no transitions at all, so those early returns have no
///     counterpart to compare.
///   * **`AudioClipView::renderOLED` at 64 rows.** `OLED_MAIN_HEIGHT_PIXELS` is a compile-time 48
///     (`board_config.h`), so legacy could not be run at the other geometry; the 64-row coverage
///     is a golden, exactly as `marker_scene_spec`'s and `browser_scene_spec`'s are.
///
/// @note The spec may include `gui/` and `hid/` (for the model's legacy globals and the pad driver); the
///       library may not. Same rule `marker_scene_spec.cpp` and `slicer_scene_spec.cpp` run under.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "fakes.h"
#include "libdeluge/control_surface.h"
#include "model/action/action_logger.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/audio_input_for.h"
#include "model/edits/edit.h"
#include "model/edits/preview_scope.h"
#include "model/edits/record_pairs.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/sample/sample_recorder.h"
#include "model/settings/runtime_feature_settings.h"
#include "modulation/action/action_type.h"
#include "playback/playback_handler.h"
#include "ports/host_ports.h"
#include "ports/menu_view_of.h"
#include "processing/audio_output.h"
#include "project/device_settings.h"
#include "project/lane_write_scope.h"
#include "project/setting_group.h"
#include "storage/browse/sample_claim.h"
#include "storage/flash_storage.h"
#include "support/card_access.h"
#include "support/menu_context.h"
#include "ui/scenes/arranger/arranger_state.h"
#include "ui/scenes/audio_clip/audio_clip_scene.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/clip_writes.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/relevance.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/session/session_scene.h"

#include "model/edits/sample_writes.h"
#include "model/model_stack.h"
#include "ui/scenes/timeline/timeline.h"
#include "util/menu_entry.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "support/audio_clip_rig.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.gfx.palette;
import deluge.project.transaction;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.grid.scroll_transition;
import deluge.ui.widgets.grid.zoom_transition;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

using deluge::ui::gfx::Color;

namespace {
/// @brief Press or release @p b through the rig's own shell at @p at_ms, and render the frame.
void press_through_shell(Rig& r, ButtonId b, bool on, uint32_t at_ms) {
	const auto [x, y] = matrix_xy(b);
	r.shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(on ? 255 : 0)}, at_ms);
	r.tick(at_ms);
}

/// @brief Whether every main pad of @p r is @p colours' pad greyed at full strength; and how many were not black,
///        through @p lit.
bool main_pads_are_greyed(Rig& r, const Color (&colours)[kDisplayHeight][kDisplayWidth], int32_t& lit) {
	const deluge::ui::gfx::grid::PadGrid& g = r.fake.grid().grid();
	bool same = true;
	lit = 0;
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		for (int32_t x = 0; x < kDisplayWidth; x++) {
			Color c = colours[y][x];
			lit += c == Color{} ? 0 : 1;
			same = same && g.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y)) == c.grey_out(6500000);
		}
	}
	return same;
}

/// @brief The rig's whole grid as text, one pad's colour after another, for comparing frames.
std::string grid_text(Rig& r) {
	std::string out;
	const deluge::ui::gfx::grid::PadGrid& g = r.fake.grid().grid();
	for (uint8_t y = 0; y < 8; y++) {
		for (uint8_t x = 0; x < 18; x++) {
			const auto c = g.at(x, y);
			out += std::to_string(c.r) + ',' + std::to_string(c.g) + ',' + std::to_string(c.b) + ' ';
		}
		out += '\n';
	}
	return out;
}
} // namespace

// clang-format off
// NOLINTBEGIN(readability-function-cognitive-complexity)
describe audio_clip_scene_spec_body("scenes/audio_clip AudioClipScene", $ {
	// --- the scene's identity and predicates ----------------------------------------------------

	it("is registered at FirstApp + 9 and reports that kind", _ {
		expect(static_cast<int32_t>(kAudioClipSceneKind))
		    .to_equal(static_cast<int32_t>(deluge::ui::shell::SceneKind::FirstApp) + 9);
		expect(scene_registry().find(kAudioClipSceneKind)).to_equal(&audio_clip_scene());
		expect(audio_clip_scene().kind()).to_equal(kAudioClipSceneKind);
	});

	it("is one of the registry's seven root scenes, with the performance, keyboard, session, arranger, instrument clip "
	   "and automation views",
	   _ {
		// `AudioClipView` -> ... -> `TimelineView : public RootUI`, and `PerformanceView`, `KeyboardScreen`,
		// the session's, the arranger's, the instrument clip view's and the automation view's are roots too; every other
		// registered scene is a plain `UI` in legacy -- asserted over the whole table so a later scene claiming it
		// wrongly shows up here.
		const deluge::ui::shell::SceneRegistry reg = scene_registry();
		int32_t roots = 0;
		for (deluge::ui::shell::Scene* s : reg.by_kind) {
			if (s != nullptr && s->is_root()) {
				roots++;
				const bool known = s->kind() == kAudioClipSceneKind
				                   || s->kind() == deluge::ui::scenes::performance::kPerformanceSceneKind
				                   || s->kind() == deluge::ui::scenes::keyboard::kKeyboardSceneKind
				                   || s->kind() == deluge::ui::scenes::session::kSessionSceneKind
				                   || s->kind() == deluge::ui::scenes::arranger::kArrangerSceneKind
				                   || s->kind() == deluge::ui::scenes::instrument_clip::kInstrumentClipSceneKind
				                   || s->kind() == deluge::ui::scenes::automation::kAutomationSceneKind;
				expect(std::to_string(static_cast<int>(s->kind())) + (known ? " known" : " unknown"))
				    .to_equal(std::to_string(static_cast<int>(s->kind())) + " known");
			}
		}
		expect(roots).to_equal(7);
	});

	it("is the grid base, occludes what is beneath, dims nothing and takes input", _ {
		AudioClipScene& s = audio_clip_scene();
		expect(s.is_grid_overlay()).to_be_false();
		expect(s.occludes_grid()).to_be_true();
		expect(s.oled_transparent(deluge::ui::shell::SurfaceRole::Main)).to_be_false();
		expect(s.input_transparent()).to_be_false();
		// `greyout_mask()` is left at the base's all-zero: `getUIGreyoutColsAndRows`
		// (`origin/main:src/deluge/gui/ui/ui.cpp`) finds no `getGreyoutColsAndRows` anywhere on this chain.
		expect(s.greyout_mask().rows).to_equal(0u);
		expect(s.greyout_mask().cols).to_equal(0u);
	});

	// --- the navigation answers -----------------------------------------------------------------

	it("answers scrollable_and_zoomable from the clip, as setupScroll's guard does", _ {
		Rig r;
		r.seed(Sentinel{});
		r.open();
		expect(r.scene().scrollable_and_zoomable()).to_equal(r.f.clip->currentlyScrollableAndZoomable());
		expect(r.scene().scrollable_and_zoomable()).to_be_true();
	});

	it("adopts the song's scroll and zoom, with supportsTriplets false as AudioClipView has it", _ {
		Rig r;
		r.seed(Sentinel{.x_scroll = 96, .x_zoom = 24});
		r.open();
		expect(r.scene().timeline().x_scroll).to_equal(96);
		expect(static_cast<int32_t>(r.scene().timeline().x_zoom)).to_equal(24);
		// `AudioClipView::supportsTriplets()` returns false (`origin/main:src/deluge/gui/views/audio_clip_view.h`), and `adopt`
		// must not overwrite it with the song's `tripletsOn`.
		r.f.song->persistentView.tripletsOn = true;
		r.open();
		expect(r.scene().timeline().supports_triplets).to_be_false();
		expect(r.scene().timeline().in_triplets_view()).to_be_false();
		r.f.song->persistentView.tripletsOn = false;
	});

	// --- the render, against legacy, at both geometries ------------------------------------------

	// --- the playhead ---------------------------------------------------------------------------

	it("flashes the cursor through the PIC with the flash cursor FAST, once per square, and paints none", _ {
		// `PadLEDs::setTickSquares` (`origin/main:src/deluge/hid/led/pad_leds.h`)' fast arm: `flashMainPad` for each
		// row whose square moved.
		Rig r;
		FlashStorage::flashCursor = std::to_underlying(deluge::project::FlashCursor::FAST);
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		r.seed(Sentinel{.last_processed_pos = 240});
		const size_t from = r.fake.flashes_sent.size();
		r.open();
		r.tick(0);
		expect(r.scene().last_tick_square()).to_equal(5);
		size_t at_five = 0;
		for (size_t i = from; i < r.fake.flashes_sent.size(); i++) {
			at_five += r.fake.flashes_sent[i].x == 5 ? 1 : 0;
		}
		expect(at_five).to_equal(static_cast<size_t>(kDisplayHeight));
		expect(cursor_pads(r)).to_equal(0);
		const size_t after = r.fake.flashes_sent.size();
		r.tick(1);
		expect(r.fake.flashes_sent.size()).to_equal(after);
		playbackHandler.playbackState = 0;
	});

	// --- timers ---------------------------------------------------------------------------------

	it("is frame-driven while the cursor is live, and asks for nothing when it is not", _ {
		Rig r;
		r.seed(Sentinel{});
		r.open();
		r.tick(0);
		// Stopped: no playhead, no marker, no timer at all.
		expect(r.scene().frame_driven()).to_equal(false);
		expect(r.scene().next_timer().has_value()).to_be_false();

		// Playing: woken every frame, with no deadline of its own.
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		expect(r.scene().frame_driven()).to_equal(true);
		expect(r.scene().next_timer().has_value()).to_be_false();
		playbackHandler.playbackState = 0;

		// A visible marker arms the blink instead, at the phase's own interval.
		r.scene().set_end_marker_visible(true);
		expect(r.scene().next_timer().value()).to_equal(deluge::ui::scenes::audio_clip::kMarkerBlinkMs);
	});

	// --- the scroll and zoom slides -----------------------------------------------------------------

	it("slides a scroll in a column a step, holding the pads until its last step, then settles on the new view", _ {
		Rig r;
		r.seed(Sentinel{});
		r.open();
		r.tick(0);
		const std::string before = grid_text(r);
		// Zoomed out so the clip spans two screens, then a scroll right.
		r.f.song->persistentView.xZoom[NAVIGATION_CLIP] = 24;
		r.open();
		r.tick(100);
		const std::string settled_left = grid_text(r);
		(void)audio_clip_scene().handle(
		    UiEvent{.kind = UiEvent::Kind::Encoder, .encoder = deluge::ui::widgets::core::EncoderRole::Horizontal,
		            .delta = 1},
		    UiContext{{}, {}, false, false, 101, deluge_profile()});
		r.tick(101); // the frame the input asked for: the slide's first step
		expect(audio_clip_scene().sliding()).to_equal(true);
		expect((audio_clip_scene().ui_mode() & deluge::ui::scenes::audio_clip::kUiModeHorizontalScroll) != 0).to_equal(true);
		r.tick(101 + 5 * deluge::ui::widgets::grid::kScrollStepMs);
		const std::string mid = grid_text(r);
		expect(mid).not_().to_equal(settled_left);
		// A pad struck mid-slide does nothing, as legacy's mode word refuses it.
		(void)audio_clip_scene().handle(UiEvent{.kind = UiEvent::Kind::Pad, .x = 15, .y = 0, .velocity = 64, .on = true},
		                                UiContext{{}, {}, false, false, 140, deluge_profile()});
		expect(audio_clip_scene().end_marker_visible()).to_equal(false);
		r.tick(101 + 15 * deluge::ui::widgets::grid::kScrollStepMs);
		expect(audio_clip_scene().sliding()).to_equal(false);
		expect(audio_clip_scene().ui_mode()).to_equal(deluge::ui::scenes::audio_clip::kUiModeNone);
		const std::string settled_right = grid_text(r);
		expect(settled_right).not_().to_equal(mid);
		expect(settled_right).not_().to_equal(settled_left);
		(void)before;
	});

	it("slides a zoom about the pin square for its 110 ms, holding input, then settles", _ {
		Rig r;
		r.seed(Sentinel{});
		r.open();
		r.tick(0);
		const std::string settled_before = grid_text(r);
		const deluge::ui::shell::ButtonSet x = [] {
			deluge::ui::shell::ButtonSet b{};
			b.set(ButtonId::XEnc, true);
			return b;
		}();
		(void)audio_clip_scene().handle(UiEvent{.kind = UiEvent::Kind::Button, .on = true, .button = ButtonId::XEnc},
		                                UiContext{x, {}, false, false, 1, deluge_profile()});
		(void)audio_clip_scene().handle(
		    UiEvent{.kind = UiEvent::Kind::Encoder, .encoder = deluge::ui::widgets::core::EncoderRole::Horizontal,
		            .delta = -1},
		    UiContext{x, {}, false, false, 2, deluge_profile()});
		r.tick(2); // the frame the input asked for: the slide's first step
		expect(audio_clip_scene().sliding()).to_equal(true);
		expect((audio_clip_scene().ui_mode() & 255) == deluge::ui::scenes::audio_clip::kUiModeHorizontalZoom).to_equal(true);
		r.tick(2 + 55);
		const std::string mid = grid_text(r);
		expect(mid).not_().to_equal(settled_before);
		r.tick(2 + deluge::ui::widgets::grid::kZoomSpeed + deluge::ui::widgets::grid::kZoomStepMs);
		expect(audio_clip_scene().sliding()).to_equal(false);
		expect(audio_clip_scene().ui_mode()).to_equal(deluge::ui::scenes::audio_clip::kUiModeHoldingHorizontalEncoder);
		expect(grid_text(r)).not_().to_equal(mid);
		(void)audio_clip_scene().handle(UiEvent{.kind = UiEvent::Kind::Button, .on = false, .button = ButtonId::XEnc},
		                                UiContext{{}, {}, false, false, 300, deluge_profile()});
	});

	it("claims the grid and NOT the OLED, because nothing time-driven reaches the OLED page", _ {
		// The mask is a claim about surfaces, and an over-claimed OLED is a permanent
		// unconditional blit (`ui/shell/scene.cppm`'s `timer_repaints`). Both halves asserted, and the
		// second half is checked against what the page actually draws in the OLED group below --
		// the output's name, which no timer here can change.
		expect(audio_clip_scene().timer_repaints().grid).to_be_true();
		expect(audio_clip_scene().timer_repaints().oled).to_be_false();
		expect(audio_clip_scene().timer_repaints().any()).to_be_true();
	});

	// --- the SHIFT shortcut overview -------------------------------------------------------------

	it("covers the main pads with the shortcut overview while SHIFT is held, greying every column at once", _ {
		const uint32_t saved = runtimeFeatureSettings.get(RuntimeFeatureSettingType::ShortcutOverlay);
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShortcutOverlay,
		                           static_cast<uint32_t>(RuntimeFeatureStateShortcutOverlay::MenuAndClip));
		Rig r;
		r.seed(Sentinel{});
		r.open();
		r.tick(0);
		const std::string waveform = grid_text(r);
		expect(audio_clip_scene().overview_shown()).to_be_false();

		press_through_shell(r, ButtonId::Shift, true, 20);
		expect(audio_clip_scene().overview_shown()).to_be_true();
		expect(audio_clip_scene().greyout_mask().cols).to_equal(0xFFFFFFFFu);
		expect(audio_clip_scene().greyout_mask().rows).to_equal(0u);
		expect(audio_clip_scene().greyout_changes_instantly()).to_be_true();
		// The pads are the host's overview for this clip (`clipShortcutsOverviewColours`), greyed.
		Color colours[kDisplayHeight][kDisplayWidth]{};
		deluge::gui::ui::clipShortcutsOverviewColours(colours);
		int32_t lit = 0;
		expect(main_pads_are_greyed(r, colours, lit)).to_be_true();
		expect(lit).to_be_greater_than(0);

		// Released, the view draws itself again, and the greyout fades away
		// (`PadLEDs::reassessGreyout` (`origin/main:src/deluge/hid/led/pad_leds.h`)).
		press_through_shell(r, ButtonId::Shift, false, 40);
		expect(audio_clip_scene().overview_shown()).to_be_false();
		expect(audio_clip_scene().greyout_mask().cols).to_equal(0u);
		expect(audio_clip_scene().greyout_changes_instantly()).to_be_false();
		expect(grid_text(r)).not_().to_equal(waveform); // still fading
		r.tick(400);
		expect(grid_text(r)).to_equal(waveform);
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShortcutOverlay, saved);
	});

	it("ends the overview on any other press, and starts it again on the next SHIFT edge", _ {
		const uint32_t saved = runtimeFeatureSettings.get(RuntimeFeatureSettingType::ShortcutOverlay);
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShortcutOverlay,
		                           static_cast<uint32_t>(RuntimeFeatureStateShortcutOverlay::MenuAndClip));
		Rig r;
		r.seed(Sentinel{});
		r.open();
		r.tick(0);
		const std::string waveform = grid_text(r);
		press_through_shell(r, ButtonId::Shift, true, 20);
		expect(audio_clip_scene().overview_shown()).to_be_true();
		// `ClipView::maybeStartShortcutOverview`'s other press: the overview ends with SHIFT still held.
		press_through_shell(r, ButtonId::YEnc, true, 40);
		press_through_shell(r, ButtonId::YEnc, false, 60);
		expect(audio_clip_scene().overview_shown()).to_be_false();
		r.tick(460); // past the greyout's fade out
		expect(grid_text(r)).to_equal(waveform);
		// Released and pressed again, SHIFT starts it afresh.
		press_through_shell(r, ButtonId::Shift, false, 480);
		press_through_shell(r, ButtonId::Shift, true, 500);
		expect(audio_clip_scene().overview_shown()).to_be_true();
		press_through_shell(r, ButtonId::Shift, false, 520);
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShortcutOverlay, saved);
	});

	it("ends the overview on a horizontal or a vertical turn, as stopShortcutOverview does", _ {
		spec_fixture::QuietAudio quiet;
		const uint32_t saved = runtimeFeatureSettings.get(RuntimeFeatureSettingType::ShortcutOverlay);
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShortcutOverlay,
		                           static_cast<uint32_t>(RuntimeFeatureStateShortcutOverlay::MenuAndClip));
		for (const auto role :
		     {deluge::ui::widgets::core::EncoderRole::Horizontal, deluge::ui::widgets::core::EncoderRole::Vertical}) {
			Rig r;
			Input in;
			r.reseed(Sentinel{});
			r.open_scene_only();
			(void)in.press(ButtonId::Shift, true);
			expect(audio_clip_scene().overview_shown()).to_be_true();
			(void)in.turn(role, 1);
			expect(audio_clip_scene().overview_shown()).to_be_false();
			(void)in.press(ButtonId::Shift, false);
			r.reseed(Sentinel{});
		}
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShortcutOverlay, saved);
	});

	it("shows no overview with the setting on the menu only, its factory value", _ {
		const uint32_t saved = runtimeFeatureSettings.get(RuntimeFeatureSettingType::ShortcutOverlay);
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShortcutOverlay,
		                           static_cast<uint32_t>(RuntimeFeatureStateShortcutOverlay::MenuOnly));
		Rig r;
		r.seed(Sentinel{});
		r.open();
		r.tick(0);
		const std::string waveform = grid_text(r);
		press_through_shell(r, ButtonId::Shift, true, 20);
		expect(audio_clip_scene().overview_shown()).to_be_false();
		expect(audio_clip_scene().greyout_mask().cols).to_equal(0u);
		expect(grid_text(r)).to_equal(waveform);
		press_through_shell(r, ButtonId::Shift, false, 40);
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::ShortcutOverlay, saved);
	});

	// --- the OLED page --------------------------------------------------------------------------

	it("starts a name too wide to fit from its start each time the view opens, as main's side-scroller did", _ {
		Rig r;
		name_track(r, "A TRACK NAME FAR TOO WIDE");
		name_clip(r, "AND A CLIP NAME FAR TOO WIDE TO FIT");
		r.f.clip->setSection(0);
		r.seed(Sentinel{});
		r.open();
		r.tick(0);
		const std::string first = r.oled();
		r.tick(400 + 15 * 4);
		expect(r.oled()).not_().to_equal(first);
		// Opened again later with the names unchanged: `AudioClipView::renderOLED` set the scrollers up afresh, so the
		// names stand at their start for the pause before they move, whatever the last visit left.
		(void)r.scene().on_enter(SceneId{kAudioClipSceneKind, 0});
		r.tick(2000);
		expect(r.oled()).to_equal(first);
		r.tick(2000 + 399);
		expect(r.oled()).to_equal(first);
		r.tick(2000 + 400 + 15 * 2);
		expect(r.oled()).not_().to_equal(first);
		name_clip(r, "");
		name_track(r, "TAPE");
	});

	// --- goldens --------------------------------------------------------------------------------

	it("draws the output name and section on a 48-row panel", _ {
		Rig r;
		name_track(r, "TAPE");
		name_clip(r, "");
		r.f.clip->setSection(2);
		r.seed(Sentinel{});
		r.open();
		r.tick(0);
		expect_golden(self, "ui/scenes/audio_clip_oled_48.pbm", r.oled());
	});

	it("draws the output name and section on a 64-row panel", _ {
		Rig r{board_64(), profile_64()};
		name_track(r, "TAPE");
		name_clip(r, "");
		r.f.clip->setSection(2);
		r.seed(Sentinel{});
		r.open();
		r.tick(0);
		expect_golden(self, "ui/scenes/audio_clip_oled_64.pbm", r.oled());
	});

	// --- BACK while the horizontal encoder is held ------------------------------------------------------

	it("claims BACK while the horizontal encoder is held, so GlobalControls never undoes", _ {
		spec_fixture::QuietAudio quiet;
		// The routing half of the defect. `services::GlobalControls` gates `View::buttonAction`'s
		// undo/redo arm on `stack_.input_top().is_root()` (`GlobalControls::handle`),
		// which this scene answers true; the ONLY thing that keeps the undo from happening is
		// this scene claiming the event first, which is what `handled` says.
		Rig r;
		Input in;
		r.reseed(Sentinel{});
		r.open_scene_only();

		// With no mode set, BACK is not this scene's: it must fall through, which is how
		// undo/redo keeps working everywhere else.
		expect(in.press(ButtonId::Back, true, 1).handled).to_be_false();
		// Released before the next press: `InputLowering` reports EDGES, so a second press of
		// a button already down produces no event at all and the assertion below would be
		// reading the previous result. Found by that assertion failing.
		(void)in.press(ButtonId::Back, false, 2);

		// With the horizontal encoder held it IS this scene's, and the claim is what closes
		// the defect.
		(void)in.press(ButtonId::XEnc, true, 3);
		const Result claimed = in.press(ButtonId::Back, true, 4);
		expect(claimed.handled).to_be_true();
		// The release is claimed too -- legacy's `if (on)` in `AudioClipView::buttonAction`'s BACK arm guards
		// the BODY, not the arm, so a release with the mode set also returns DEALT_WITH rather than reaching
		// `View::buttonAction`.
		expect(in.press(ButtonId::Back, false, 5).handled).to_be_true();
		(void)in.press(ButtonId::XEnc, false, 6);
	});

	it("undoing a clear gives the clip its name back with its sample, and redoing it takes the name again", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		r.reseed(Sentinel{});
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			r.f.clip->setName("TAKE");
		}
		actionLogger.deleteAllLogs();
		const bool allowed = actionLogger.steps_allowed(); // the rig's root is no View
		actionLogger.set_steps_allowed(true);
		Action* step = actionLogger.getNewAction(ActionType::CLIP_CLEAR, ActionAddition::NOT_ALLOWED);
		expect(step).not_().to_be_null();
		// What a clear does (`AudioClip::clearSample`)
		deluge::edits::record_sample_writes(*step, *r.f.song, *r.f.clip, "", [&] { r.f.clip->setSampleFilePath(""); });
		actionLogger.closeAction(ActionType::CLIP_CLEAR);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(r.f.clip->name).to_equal(std::string{"TAKE"});
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(r.f.clip->name).to_equal(std::string{});
		actionLogger.deleteAllLogs();
		actionLogger.set_steps_allowed(allowed);
		r.f.clip->sampleHolder.setAudioFile(r.sample);
		r.reseed(Sentinel{});
	});

	// --- stop_following()'s refused turn ----------------------------------------------------------

	// --- the edits ---------------------------------------------------------------------------------

	it("refuses a length change without timestretching to no length or past the longest a clip may be", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		r.reseed(Sentinel{});
		const ModelSnapshot seeded = model_snapshot(r);
		bind::ClipWrites& clip_writes = *deluge::ports::host_ports().clip_writes;
		expect(clip_writes.resize_audio_clip(r.address(), bind::ResizeKind::NO_STRETCH, 0, 768)).to_be_false();
		expect(model_snapshot(r)).to_equal(seeded);
		expect(clip_writes.resize_audio_clip(r.address(), bind::ResizeKind::NO_STRETCH,
		                                     static_cast<int32_t>(kMaxSequenceLength) + 1, 768))
		    .to_be_false();
		expect(model_snapshot(r)).to_equal(seeded);
	});

	it("hands each clip edit to the clip port, and the rest to the menu's sink, by the clip's address", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		Input in;
		r.reseed(Sentinel{});
		const ModelSnapshot seeded = model_snapshot(r);
		bind::test::RecordingWrites recording;
		bind::test::RecordingClipWrites clip_writes;
		// The app's ports with the two recorders in place of its sinks, kept alive for the case.
		bind::Ports held = deluge::ports::host_ports();
		held.writes = &recording;
		held.clip_writes = &clip_writes;
		audio_clip_scene().set_ports(&held);
		r.open_scene_only();
		using Kind = bind::test::RecordingClipWrites::Call::Kind;
		using Resize = bind::ResizeKind;
		// The last call of a kind: a length change also records the view a redo returns to, after its resize.
		const auto last = [&clip_writes, &self](Kind kind) {
			const auto found = std::ranges::find_if(clip_writes.calls.rbegin(), clip_writes.calls.rend(),
			                                        [kind](const auto& call) { return call.kind == kind; });
			const bool present = found != clip_writes.calls.rend();
			expect(present).to_be_true();
			return present ? *found : bind::test::RecordingClipWrites::Call{};
		};

		(void)in.pad(end_square_of(r), 0, true);
		(void)in.pad(9, 0, true);
		expect(clip_writes.calls.size()).to_equal(size_t{1});
		if (clip_writes.calls.empty()) {
			return;
		}
		expect(clip_writes.calls.back().kind).to_equal(Kind::RESIZE);
		expect(last(Kind::RESIZE).clip).to_equal(r.address());
		expect(last(Kind::RESIZE).resize).to_equal(Resize::END);
		expect(last(Kind::RESIZE).value).to_equal(int64_t{480});
		expect(last(Kind::RESIZE).old_length).to_equal(768);
		(void)in.pad(end_square_of(r), 0, true); // the marker back down

		(void)in.press(ButtonId::Shift, true);
		(void)in.turn(deluge::ui::widgets::core::EncoderRole::Horizontal, -1);
		expect(last(Kind::RESIZE).resize).to_equal(Resize::STRETCH);
		expect(last(Kind::RESIZE).value).to_equal(int64_t{720});
		expect(last(Kind::RESIZE).old_length).to_equal(768);
		expect(clip_writes.calls.back().kind).to_equal(Kind::UNDO_SCROLL);
		(void)in.press(ButtonId::XEnc, true);
		(void)in.turn(deluge::ui::widgets::core::EncoderRole::Horizontal, 1);
		expect(last(Kind::RESIZE).resize).to_equal(Resize::NO_STRETCH);
		expect(last(Kind::RESIZE).value).to_equal(int64_t{816});
		(void)in.press(ButtonId::XEnc, false);
		(void)in.turn(deluge::ui::widgets::core::EncoderRole::Vertical, 3);
		expect(clip_writes.calls.back().kind).to_equal(Kind::RECOLOUR);
		expect(last(Kind::RECOLOUR).clip).to_equal(r.address());
		expect(last(Kind::RECOLOUR).value).to_equal(int64_t{3});
		(void)in.press(ButtonId::Shift, false);

		(void)in.press(ButtonId::YEnc, true);
		(void)in.press(ButtonId::XEnc, true);
		expect(last(Kind::RESIZE).resize).to_equal(Resize::TO_SAMPLE_LENGTH);
		expect(clip_writes.calls.back().kind).to_equal(Kind::UNDO_SCROLL);
		(void)in.press(ButtonId::XEnc, false);
		(void)in.press(ButtonId::YEnc, false);

		(void)in.press(ButtonId::XEnc, true);
		(void)in.press(ButtonId::Back, true);
		(void)in.press(ButtonId::XEnc, false);
		expect(clip_writes.calls.back().kind).to_equal(Kind::CLEAR);
		expect(last(Kind::CLEAR).clip).to_equal(r.address());
		expect(last(Kind::CLEAR).clear_automation).to_equal(!FlashStorage::automationClear);
		expect(last(Kind::CLEAR).clear_sequence_and_mpe).to_be_true();

		(void)in.turn(deluge::ui::widgets::core::EncoderRole::Select, 1);
		expect(recording.requests.size()).to_equal(size_t{1});
		if (!recording.requests.empty()) {
			const bind::WriteRequest& mode = recording.requests.back();
			expect(mode.target.path).to_equal("mode");
			expect(mode.target.group).to_equal(deluge::project::SettingGroupId::AUDIO_INPUT);
			expect(mode.where.track.has_value()).to_be_true();
			if (mode.where.track.has_value()) {
				expect(mode.where.track->output_id).to_equal(*r.f.output->id());
			}
			expect(mode.menu_value).to_equal(1);
		}
		// Only requests: nothing else wrote.
		expect(model_snapshot(r)).to_equal(seeded);
		audio_clip_scene().set_ports(&deluge::ports::host_ports()); // before `held` goes
	});

	// --- the first parked MenuAction gets a real callee -------------------------------------------

	// --- the remaining encoder arms ---------------------------------------------------------------

	// --- notifications -----------------------------------------------------------------------------

	it("draws the waveform, the grey region and the play cursor on the pads", _ {
		Rig r;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		// Zoomed out to 96 ticks per column: the clip fills columns 0..7, 8..15 are grey, and the
		// cursor sits in column 2 (`240 / 96`).
		r.seed(Sentinel{.x_zoom = 96, .last_processed_pos = 240});
		r.open();
		r.tick(0);
		// A golden of a black grid would record nothing and pass forever, so the floor is
		// asserted before the golden is compared.
		expect_grid_has_content(self, r, 64 + 8);
		expect_golden(self, "ui/scenes/audio_clip_pads.state", r.grid());
		playbackHandler.playbackState = 0;
	});

	it("offers the Waveform item on a clip whose file is loaded, and not while the clip is still recording", _ {
		// Legacy tests the clip's own file, which a linear recording has not attached yet.
		Rig r;
		const deluge::ui::scenes::menu::MenuContext ctx = deluge::ui::scenes::spec::ctx_of(
		    *r.f.song, deluge::gui::menuViewOf(r.f.clip), 0, false, false, false, false);
		expect(deluge::ui::scenes::menu::relevance::audio_clip_has_sample(ctx)).to_be_true();
		auto* recorder = new SampleRecorder(); // left to the heap: its destructor would free the take
		recorder->sample = r.sample;
		r.f.clip->recorder = recorder;
		expect(deluge::ui::scenes::menu::relevance::audio_clip_has_sample(ctx)).to_be_false();
		r.f.clip->recorder = nullptr;
	});

	it("keeps one length and one set of record versions for two samples landed in one visit", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		r.reseed(Sentinel{});
		actionLogger.deleteAllLogs();
		const int32_t length = r.f.clip->loopLength();
		deluge::edits::PreviewScope scope;
		scope.open(ActionType::TRACK_EDIT);
		for (const int32_t times : {2, 4}) {
			{
				const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
				r.f.clip->setSampleTranspose(times); // the landing sets it back to 0
			}
			deluge::storage::browse::land_audio_clip_sample(*r.f.clip, length * times);
		}
		int32_t pairs = 0;
		for (const Consequence* c = actionLogger.firstAction[BEFORE]->firstConsequence; c != nullptr; c = c->next) {
			const auto* edit = c->type == Consequence::CONSEQUENCE_EDIT ? static_cast<const ConsequenceEdit*>(c) : nullptr;
			pairs += edit != nullptr && edit->merge_key() == deluge::edits::MergeKey::RECORD_PAIRS ? 1 : 0;
		}
		expect(pairs).to_equal(1);
		scope.commit();
		actionLogger.deleteAllLogs();
		r.reseed(Sentinel{});
	});

	it("names for an undo's pre-load the sample file its step puts back", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		r.reseed(Sentinel{});
		const std::string seeded = r.f.clip->doc()->file_path;
		const std::string before = "SAMPLES/BEFORE.WAV";
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			r.f.clip->setSampleFilePath(before.c_str());
		}
		deluge::project::Transaction transaction{r.f.song->project};
		const deluge::edits::RecordInto recording{transaction};
		{
			const deluge::project::LaneWriteScope edit{deluge::project::LaneWrite::Edit};
			r.f.clip->setSampleFilePath("SAMPLES/OTHER.WAV");
		}
		const deluge::edits::RecordPairs step{transaction.take(), r.f.song};
		std::vector<std::string> files;
		step.files_needed(files);
		expect(files).to_equal(std::vector<std::string>{before});
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed back
			r.f.clip->setSampleFilePath(seeded.c_str());
		}
		r.reseed(Sentinel{});
	});

	it("undoes a step on the clip's sample settings after a write of its overdub cloning outside any step", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		r.reseed(Sentinel{});
		const int16_t transpose = r.f.clip->doc()->transpose;
		deluge::project::Transaction transaction{r.f.song->project};
		const deluge::edits::RecordInto recording{transaction};
		{
			const deluge::project::LaneWriteScope edit{deluge::project::LaneWrite::Edit};
			r.f.clip->setSampleTranspose(transpose + 3);
		}
		deluge::edits::RecordPairs step{transaction.take(), r.f.song};
		{
			// What a linear record's arming writes, in no step
			const deluge::project::LaneWriteScope runtime{deluge::project::LaneWrite::Runtime};
			r.f.clip->setOverdubsShouldCloneOutput(!r.f.clip->overdubsShouldCloneOutput);
		}
		deluge::edits::Context ctx{*r.f.song, r.f.song->project};
		const deluge::project::LaneWriteScope undoing{deluge::project::LaneWrite::Undo};
		expect(step.apply(ctx).has_value()).to_be_true();
		expect(r.f.clip->doc()->transpose).to_equal(transpose);
		r.reseed(Sentinel{});
	});

});
// NOLINTEND(readability-function-cognitive-complexity)
// clang-format on
DELUGE_SPEC(audio_clip_scene_spec, audio_clip_scene_spec_body)
