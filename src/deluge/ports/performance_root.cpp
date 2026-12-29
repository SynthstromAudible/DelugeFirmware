/// @file
/// @brief What the performance view leaves to the session or arranger beneath it, run as `PerformanceView`'s arms run
///        it; its transitions out deferred to `dispatchPerformanceRootOpens`, after the scene's turn. The sidebar, its
///        pads and the select and vertical turns are the session's or arranger's scene's own.

#include "ui/scenes/bind/ports/performance_root.h"
#include "base/notify/dirty_set.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/l10n/strings.h"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/root_knobs.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/string_notice.h"
#include "hid/led/indicator_leds.h"
#include "model/action/action.h"
#include "model/session/session_model.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/playback_handler.h"
#include "plugin/types/param.h"
#include "ports/automation_view.h"
#include "ports/board.h"
#include "ports/host_ports.h"
#include "ports/knob_focus.h"
#include "ports/performance_root.h"
#include "ports/root_views.h"
#include "ports/view.h"
#include "processing/engines/audio_engine.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/root_kinds.h"
#include "ui/shell/gesture.h"
#include "ui/widgets/grid/columns.h"
#include "util/menu_entry.h"

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "ui/controls/knob_focus.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/ports.h"
import std.compat;

namespace deluge::ports {
namespace {

/// Is the song in the arranger, which the performance view was entered from?
bool in_arranger() {
	return currentSong->persistentView.lastClipInstanceEnteredStartPos != -1;
}

class HostPerformanceRoot final : public deluge::ui::scenes::bind::PerformanceRoot {
public:
	[[nodiscard]] bool over_arranger() const override { return in_arranger(); }

	[[nodiscard]] bool sidebar_taken() const override { return sidebar_pads_taken(); }

	[[nodiscard]] std::optional<deluge::ui::scenes::bind::VuLevels> arranger_vu_meter() const override {
		const deluge::ui::scenes::bind::ArrangementRows* const rows = host_ports().arrangement;
		if (!in_arranger() || rows == nullptr || !rows->vu_meter()) {
			return std::nullopt;
		}
		// The level the graphics routine last took, whose rows it compared: one sample, as legacy drew the rows it
		// cached; the level now before the routine has run.
		return vu_levels_ ? vu_levels_
		                  : std::optional{deluge::ui::scenes::bind::VuLevels{.left = AudioEngine::approxRMSLevel.l,
		                                                                     .right = AudioEngine::approxRMSLevel.r}};
	}

	[[nodiscard]] bool sidebar_pad_leaves(uint8_t x, uint8_t y) const override {
		return sidebar_pads_taken() && !in_arranger()
		       && currentSong->persistentView.sessionLayout != SessionLayoutType::SessionLayoutTypeRows
		       && x != kDisplayWidth && (y == GridMode::GREEN || y == GridMode::BLUE);
	}

	void to_session_with_pad(uint8_t x, uint8_t y, bool on) override {
		pending_ = Open::SESSION_GRID;
		grid_pad_ = {x, y, on};
	}

	/// @brief `PerformanceView::graphicsRoutine`: the compressor's LEDs and the sidebar's VU meter, unless a track is
	///        held in the arranger beneath. Over the arranger the view draws the meter into its frame
	///        (`arranger_vu_meter`), as legacy's sidebar render drew it into the image it sent: the sidebar is drawn
	///        again when the meter shows, goes or moves a pad. Over the session it is redrawn through the scene's
	///        frame, and the scene shows the launch countdown and playhead itself.
	void frame() override {
		updateCompressorLeds();
		if (in_arranger()) {
			vu_levels_.reset();
			if (deluge::ui::scenes::arranger::arranger_scene().clip_for_selection()) {
				return;
			}
			// The meter's own state (whether it last showed), which its showing reads, kept as legacy's render keeps
			// it.
			std::optional<std::pair<int32_t, int32_t>> rows;
			if (deluge::gui::ui::root_knobs::update_vu_meter_shown() && arranger_vu_meter()) {
				vu_levels_ = deluge::ui::scenes::bind::VuLevels{.left = AudioEngine::approxRMSLevel.l,
				                                                .right = AudioEngine::approxRMSLevel.r};
				rows = std::pair{deluge::ui::widgets::grid::vu_max_row(vu_levels_->left),
				                 deluge::ui::widgets::grid::vu_max_row(vu_levels_->right)};
			}
			if (rows != vu_rows_) {
				vu_rows_ = rows;
				deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
				deluge::gui::ui::ShellRuntime::armTickSoon();
			}
			return;
		}
		if (deluge::ports::knob_focus().vu_meter
		    && (deluge::ports::knob_mode() == 0 || deluge::gui::ui::root_knobs::vu_rendered())) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
			deluge::gui::ui::ShellRuntime::armTickSoon();
		}
	}

	void session_button(bool on, bool record_held, bool grid_pad_held) override {
		// `PerformanceView::buttonAction`'s SESSION_VIEW arm: the session's own arrangement record and its end.
		const bool was_active = session_active_;
		session_active_ = on;
		if (on) {
			session_used_ = false;
			// Only from stopped: RECORD's press is used up only then, as the view's own arm had it.
			if (record_held && playbackHandler.playbackState == 0) {
				deluge::ports::board::spend_record_press();
				if (deluge::model::session_model::record_arrangement(deluge::gui::ui::play_request())) {
					session_used_ = true;
				}
			}
			return;
		}
		if (deluge::ports::view::held_within({deluge::ui::shell::Gesture::Stuttering})
		    && !deluge::gui::ui::engine_mode_active() && was_active && !session_used_ && !grid_pad_held) {
			(void)deluge::model::session_model::end_arrangement_record();
			session_used_ = false;
		}
	}

	void show_root_note_and_scale() override { currentSong->displayCurrentRootNoteAndScaleName(); }

	[[nodiscard]] bool clip_may_leave() const override {
		// A row held in the arranger's scene beneath is main's arranger UI mode, which refuses CLIP as any mode does.
		return deluge::ports::view::held_within({deluge::ui::shell::Gesture::Stuttering})
		       && !deluge::gui::ui::engine_mode_active() && playbackHandler.recording != RecordingMode::ARRANGEMENT
		       && !(in_arranger() && deluge::ui::scenes::arranger::arranger_scene().holding_row());
	}

	void to_view_for_clip() override {
		if (!in_arranger()) {
			pending_ = Open::CLIP;
		}
	}

	void leave() override { pending_ = Open::LEAVE; }

	void open_menu() override {
		if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
			(void)deluge::base::notify::notice_popup(deluge::l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT, 0,
			                                         false);
			return;
		}
		pending_ = Open::MENU;
	}

	void focus_regained() override {
		// `PerformanceView::focusRegained`'s statements on the shared state: the layout's first read and its undo-log
		// clear are the scene's. The knobs' LEDs follow the focus (`ModKnobs::leds`); the rest are the LEDs the view
		// does not own (`setCentralLEDStates`' first six, `View::setLedStates`).
		if (currentSong != nullptr) {
			currentSong->persistentView.affectEntire = true;
		}
		focus_knobs_on(currentSong);
		for (const IndicatorLED led : {IndicatorLED::SYNTH, IndicatorLED::KIT, IndicatorLED::MIDI, IndicatorLED::CV,
		                               IndicatorLED::SCALE_MODE, IndicatorLED::CROSS_SCREEN_EDIT}) {
			indicator_leds::setLedState(led, false);
		}
		rewrite_view_leds();
	}

	[[nodiscard]] bool stutter_knob(uint8_t which) const override { return knob_mode() == 6 && which == 1; }

	void dispatch() {
		const Open open = std::exchange(pending_, Open::NONE);
		switch (open) {
		case Open::CLIP:
			sessionToClipView(std::nullopt); // may fail with no current clip, as legacy's may
			break;
		case Open::LEAVE:
			if (in_arranger()) {
				const deluge::ui::shell::SceneKind to = automation_on_arranger_view()
				                                            ? deluge::ui::scenes::root_kind::kAutomation
				                                            : deluge::ui::scenes::root_kind::kArranger;
				// A held track's hold goes on into the arranger, whose pad release ends it. Another view could never
				// end it, nor does the view's exit always reach the scene there: the scene's leave runs now, ending it.
				if (to == deluge::ui::scenes::root_kind::kArranger) {
					deluge::ui::scenes::arranger::arranger_scene().carry_track_hold();
				}
				else {
					deluge::ui::scenes::arranger::arranger_scene().performance_left();
				}
				if (to == deluge::ui::scenes::root_kind::kAutomation) {
					// Back into the arrangement context it left for the performance view.
					open_automation_from_arranger();
				}
				else {
					change_root(to);
				}
				// A carry the view's leave did not take (the root not changed) does not wait for a later leave.
				deluge::ui::scenes::arranger::arranger_scene().carry_ended();
			}
			else {
				sessionAsRoot();
			}
			break;
		case Open::MENU:
			(void)deluge::gui::ui::openMenu(/*clip=*/nullptr, /*sourceIndex=*/0, /*performanceView=*/true,
			                                /*sessionOrArrangerRoot=*/false, /*sessionViewRoot=*/false,
			                                /*kitGlobalFx=*/false);
			break;
		case Open::SESSION_GRID:
			// The session the root, the mode pad's press its own.
			sessionAsRoot();
			deluge::gui::ui::padToRoot(grid_pad_.x, grid_pad_.y, grid_pad_.on);
			break;
		case Open::NONE:
			break;
		}
	}

private:
	/// @return Whether the sidebar's pads are the view's now: not under the VU meter, which takes them
	///         (`PerformanceView::padAction`'s guard), and not under a menu, which hands every pad on: a grid-mode
	///         pad's transition there would wait for the menu to close.
	[[nodiscard]] static bool sidebar_pads_taken() {
		return !(deluge::ports::knob_focus().vu_meter && deluge::ports::knob_mode() == 0)
		       && deluge::ports::view::root_takes_input();
	}

	enum class Open : uint8_t { NONE, CLIP, LEAVE, MENU, SESSION_GRID };
	struct GridPad {
		uint8_t x = 0;
		uint8_t y = 0;
		bool on = false;
	};
	Open pending_ = Open::NONE;
	GridPad grid_pad_{};
	bool session_active_ = false;
	bool session_used_ = false;
	/// The VU meter's top rows (left, right) last drawn over the arranger's sidebar; none while it does not show.
	std::optional<std::pair<int32_t, int32_t>> vu_rows_;
	/// The VU meter's levels the graphics routine last took, which the view draws; none while it does not show.
	std::optional<deluge::ui::scenes::bind::VuLevels> vu_levels_;
};

HostPerformanceRoot& host_performance_root() {
	static HostPerformanceRoot host;
	return host;
}

} // namespace

deluge::ui::scenes::bind::PerformanceRoot& performance_root() {
	return host_performance_root();
}

void dispatchPerformanceRootOpens() {
	host_performance_root().dispatch();
}

bool performance_shows_param(deluge::plugin::ParamId param, int32_t knob_pos) {
	if (!view::root_is(deluge::ui::scenes::root_kind::kPerformance)) {
		return false;
	}
	auto& scene = deluge::ui::scenes::performance::performance_scene();
	const bool had = scene.state().fx_display.has_value();
	const bool shown = scene.showing_param(param, knob_pos);
	if (shown || had != scene.state().fx_display.has_value()) {
		// The redraw is the FX display's own when it shows the write: the notice drain's whole-screen render it causes
		// must not take it down.
		if (shown) {
			scene.expect_own_render();
		}
		base::notify::raise(base::notify::Dirty::Oled);
		gui::ui::ShellRuntime::armTickSoon();
	}
	return shown;
}

void performance_opened_by_keyboard() {
	deluge::ui::scenes::performance::performance_scene().keyboard_peek_from(gui::ui::shellRuntime().nowMs());
}

} // namespace deluge::ports
