#pragma once
/// @file
/// @brief The performance view's rig: a song with the view over it, the sides that drive the scene on its own shell
///        and through its root view, and the model digest their frames carry.
///
/// The digest reads the song's sixteen FX params through the song itself (their knob positions at the play position)
/// and the undo log's depth, never through either side.

#include "board_config.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_root_view.h"
#include "libdeluge/control_surface.h"
#include "model/session/session_model.h"
#include "modulation/params/param_behaviour.h"
#include "plugin/types/param.h"
#include "ports/knob_focus.h"
#include "processing/players/playing_value.h"
#include "project/param_address.h"
#include "storage/flash_storage.h"
#include "support/arranger_rig.h"
#include "support/held_gestures.h"
#include "support/mocks/fake_surfaces.h"
#include "support/popup_capture.h"
#include "support/real_services.h"
#include "support/root_input.h"
#include "support/root_view_is.h"
#include "support/scene_steps.h"
#include "support/session_song.h"
#include "support/shell_drive.h"
#include "support/song_fixture.h"

#include "base/notify/notice_queue.h"
#include "ports/host_ports.h"
#include "ports/root_views.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/scenes/bind/ports/performance_layouts.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/root_kinds.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/notices.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/service.h"
#include "ui/shell/shell.h"

#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "hid/button.h"
#include "hid/display/oled.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "host/chains/params.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/params/param_collection.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "ui/scenes/profile.h"
#include "ui/shell/profile.h"
#include "unit/ui/gfx/support/pbm.h"

#include "board_config.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "plugin/types/param.h"
#include "project/param_address.h"
#include "ui/scenes/bind/ports/performance_layouts.h"
#include "ui/scenes/bind/ports/ports.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>

import deluge.ui.gfx.grid.pad_grid;

/// @name Legacy's own held-button state, reached by bare `extern` (file-local in `hid/buttons.cpp`, no header): what
///       `isButtonPressed` / `isShiftButtonPressed` read.
/// @{
namespace Buttons {
extern bool buttonStates[NUM_BUTTON_COLS + 1][NUM_BUTTON_ROWS];
extern bool shiftCurrentlyPressed;
extern bool shiftCurrentlyStuck;
} // namespace Buttons
/// @}

/// `gui/ui/ui.cpp`'s count of open UIs (no header declares it): a step that opens or closes one is followed by a
/// redraw.

/// @name `PadLEDs`' greyout, which a session the grid jump opened can leave set.
/// @{
namespace PadLEDs {
extern uint32_t greyoutCols;
extern uint32_t greyoutRows;
} // namespace PadLEDs
/// @}

namespace deluge::ui::test::performance {

namespace diff = deluge::ui::test::differential;
using deluge::ui::shell::ButtonId;

/// @brief The sixteen FX params of the performance view's default layout, by plugin id, in column order. The digest's
///        list: it names the song's params, not either side's layout.
inline constexpr std::array<deluge::plugin::ParamId, 16> kDigestParams = [] {
	namespace gp = deluge::host::chains::param;
	return std::array<deluge::plugin::ParamId, 16>{
	    gp::kLpfFrequency, gp::kLpfResonance,  gp::kHpfFrequency,  gp::kHpfResonance,        gp::kBass,
	    gp::kTreble,       gp::kReverbAmount,  gp::kDelayFeedback, gp::kDelayRate,           gp::kModFXRate,
	    gp::kModFXDepth,   gp::kModFXFeedback, gp::kModFXOffset,   gp::kSampleRateReduction, gp::kBitcrushAmount,
	    gp::kStutterRate};
}();

/// @brief The song's knob position for @p id at the play position, or none when the song has no such param.
inline std::optional<int32_t> song_knob_pos(deluge::plugin::ParamId id) {
	const std::optional<deluge::bridge::LaneTarget> param = deluge::bridge::lane_exact(
	    *currentSong, {.owner = project::OwnerId::song(), .space = project::ParamSpace::ENGINE, .id = id});
	if (!param || param->auto_param == nullptr) {
		return std::nullopt;
	}
	const int32_t value =
	    deluge::players::valuePossiblyAtPos(*param, deluge::ports::mod_pos()); // what plays, or the lane
	return deluge::modulation::params::knob_pos_for(param->kind, param->param_id, value);
}

/// @brief How many steps the undo log holds. (Steps holding only legacy's column-press records are not counted; the
///        scene never makes them.)
inline int32_t undo_steps() {
	int32_t n = 0;
	for (const Action* a = actionLogger.firstAction[BEFORE]; a != nullptr; a = a->nextAction) {
		n++;
	}
	return n;
}

/// @brief Whether the case plays over a session song, whose clips, launches and the root view the digest then names
///        too (`Rig::reseed` sets it).
inline bool g_session_digest = false;
/// @brief Whether the case plays over the arranged song, whose tracks, arrangement and the root view the digest then
///        names (`Rig::reseed` sets it).
inline bool g_arranger_digest = false;

/// @brief The digest both sides are compared on: each FX param's knob position, then the undo depth; over a session
///        song, the session's song and launch log and which view is the root (`p` this view, `s` the session); over
///        the arranged song, its tracks' arrangement states, the arrangement's scroll, the transport and the undo log
///        (`arranger::model_digest`, no instance touched under the view), and the root.
inline std::string model_digest() {
	if (g_arranger_digest) {
		return std::format("{} | root={}", arranger::model_digest("-"),
		                   deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kPerformance) ? 'p'
		                                                                                                      : '?');
	}
	if (g_session_digest) {
		const char root = deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kPerformance) ? 'p'
		                  : deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kSession)   ? 's'
		                                                                                                     : '?';
		return std::format("{} | {} | root={}", session::song_digest(), session::launch_log(), root);
	}
	std::string out;
	for (const deluge::plugin::ParamId id : kDigestParams) {
		const std::optional<int32_t> pos = song_knob_pos(id);
		out += pos ? std::format("{} ", *pos) : std::string{"- "};
	}
	out += std::format("undo={}", undo_steps());
	return out;
}

/// @brief The `(x, y)` the button matrix gives @p b.
inline std::pair<uint8_t, uint8_t> matrix_xy(ButtonId b) {
	const deluge::ui::shell::BoardProfile& p = deluge::ui::scenes::deluge_profile();
	for (uint8_t y = 0; y < p.button_rows; y++) {
		for (uint8_t x = 0; x < p.button_cols; x++) {
			const size_t i = static_cast<size_t>(y) * p.button_cols + x;
			if (i < p.button_by_matrix.size() && p.button_by_matrix[i] == b) {
				return {x, y};
			}
		}
	}
	return {255, 255};
}

/// @brief Legacy's button for @p b, through legacy's own constructor.
inline deluge::hid::Button legacy_button(ButtonId b) {
	const auto [x, y] = matrix_xy(b);
	return deluge::hid::button::fromXY(x, y);
}

/// @brief Hold or release @p b on legacy's side: what `isButtonPressed` / `isShiftButtonPressed` read, and nothing of
///        `Buttons::buttonAction`'s pre-section.
inline void legacy_hold(ButtonId b, bool on) {
	const auto xy = deluge::hid::button::toXY(legacy_button(b));
	::Buttons::buttonStates[xy.x][xy.y] = on;
	if (b == ButtonId::Shift) {
		::Buttons::shiftCurrentlyPressed = on;
		::Buttons::shiftCurrentlyStuck = false;
	}
}

/// @brief A synth song with the performance view as its root, its knobs on the song, as its `focusRegained` leaves
///        them. `reseed()` puts a fresh song in its place, so every case starts from the same model.
struct Rig {
	/// The popups both sides raise: each side clears it on entry and takes a step's popups from it.
	deluge::ui::scenes::spec::PopupCapture popups{deluge::ui::scenes::spec::PopupCapture::Mode::RECORD};
	deluge::ui::scenes::spec::SongFixture f{};
	Song* const saved_song = currentSong;
	Rig() { reseed(); }
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
	~Rig() {
		deluge::ui::test::root_input::let_go(); // a press an example left held goes before the next example
		g_session_digest = false;
		g_arranger_digest = false;
		if (playbackHandler.playbackState != 0) {
			playbackHandler.endPlayback();
		}
		deluge::ports::release_knobs();
		nullifyUIs();
		actionLogger.deleteAllLogs();
		deluge::ui::scenes::spec::make_current(saved_song);
	}
	/// @brief The session song the next reseeds build instead of the synth song (the session's sidebar cases), its
	///        layout, and whether it plays.
	struct SessionSong {
		session::SongKind kind = session::SongKind::EightClips;
		bool grid = false;
		bool playing = false;
	};
	std::optional<SessionSong> session_song;
	/// @brief Whether the next reseeds build the arranger's arranged song (`arranger::SongKind::ARRANGED`), entered
	///        from the arranger, instead of the synth song.
	bool arranged = false;

	/// @brief A fresh synth song (or the session song asked for), current, with the view as its root and an empty
	///        undo log; the song it replaces freed.
	void reseed() {
		if (playbackHandler.playbackState != 0) {
			playbackHandler.endPlayback();
		}
		actionLogger.deleteAllLogs();
		Song* const previous = f.song;
		g_session_digest = session_song.has_value();
		g_arranger_digest = arranged;
		// The session beneath afresh: the scene's holds from an earlier case gone, and the grid in Edit (the mode a
		// case before selected, which the view keeps across visits as legacy's member does, is not this case's).
		{
			const GridDefaultActiveMode saved = FlashStorage::defaultGridActiveMode;
			FlashStorage::defaultGridActiveMode = GridDefaultActiveModeBlue;
			(void)deluge::ui::scenes::session::session_scene().on_enter(deluge::ui::shell::SceneId{});
			FlashStorage::defaultGridActiveMode = saved;
		}
		if (session_song) {
			session::build_song(f, session_song->kind);
			deluge::ui::scenes::session::session_scene().open(&f.song->project);
			if (session_song->grid) {
				f.song->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeGrid;
			}
			::session.cancelAllArming();
			::session.cancelAllLaunchScheduling();
			::session.lastSectionArmed = 255;
			::session.numRepeatsTilLaunch = 0;
		}
		else if (arranged) {
			deluge::model::session_model::restart_track_hues();
			arranger::detail::build_arranged(f);
			arranger::detail::home_arrangement(*f.song);
			f.song->persistentView.lastClipInstanceEnteredStartPos = 0; // the view entered from the arranger
			// The arranger beneath afresh: no hold, RECORD hold or arming view from an earlier case (the arming view is
			// the shell's shared one).
			auto& arranger_scene = deluge::ui::scenes::arranger::arranger_scene();
			std::destroy_at(&arranger_scene);
			std::construct_at(&arranger_scene);
			deluge::ports::shared_record_arming().reset();
			arranger_scene.set_ports(&deluge::ports::host_ports());
		}
		else {
			f = deluge::ui::scenes::spec::make_synth_song();
			deluge::ui::scenes::spec::make_current(f.song);
		}
		f.song->persistentView.affectEntire = true;
		nullifyUIs();
		// Legacy's mode and its timer, which a case's arm (RECORD's arming view, a section's hold) can leave set.
		deluge::ui::scenes::spec::stage({});
		deluge::gui::ui::ShellRuntime::cancelWake();
		::PadLEDs::greyoutCols = 0;
		::PadLEDs::greyoutRows = 0;
		seat_root(deluge::ui::scenes::root_kind::kPerformance);
		deluge::ports::focus_knobs_on(f.song, false);
		if (session_song && session_song->playing) {
			playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		}
		if (previous != nullptr && previous != saved_song && previous != currentSong) {
			AudioEngine::retire(previous);
			AudioEngine::awaitRetired();
		}
	}
};

/// @brief Seconds pass between visits on the device, so whatever an earlier case armed has expired by the next.
inline constexpr uint32_t kGapBetweenCasesMs = 10'000;

/// @brief A layout file the card does not have: every case opens on the default layout, as legacy's side does; a write
///        is kept, not sent to the card.
struct AbsentLayouts final : deluge::ui::scenes::bind::PerformanceLayouts {
	std::optional<deluge::ui::scenes::bind::PerformanceLayout> written;
	void request_read() override {}
	[[nodiscard]] deluge::ui::scenes::bind::LayoutRead poll(deluge::ui::scenes::bind::PerformanceLayout&) override {
		return deluge::ui::scenes::bind::LayoutRead::Absent;
	}
	bool write(const deluge::ui::scenes::bind::PerformanceLayout& layout) override {
		written = layout;
		return true;
	}
};

/// @brief `PerformanceScene` hosted as legacy's root view (the one root view, `gui/ui/shell_root_view.h`) on the
///        firmware's one shell: fed through the root view's own hooks, as legacy's `Buttons` and `MatrixDriver` call
///        them, ticked through its `timerCallback`, and read back as legacy's frame is (its OLED render, its pads
///        through the pad driver, greyout included).
class ShimSide final : public diff::Side {
public:
	/// @param reseed Puts a fresh song in place for each case (the same as legacy's side uses).
	ShimSide(void (*reseed)(), deluge::ui::scenes::spec::PopupCapture& popups)
	    : reseed_(reseed), popups_(popups), idle_ms_(deluge::gui::ui::shellRuntime().shell().screensaver_idle_ms()) {
		// The gap between cases is idle time on the shell's clock: the screensaver stays off, as it does on legacy's
		// side.
		deluge::gui::ui::shellRuntime().shell().set_screensaver_idle_ms(0);
	}
	~ShimSide() override {
		deluge::gui::ui::shellRuntime().shell().set_screensaver_idle_ms(idle_ms_);
		nullifyUIs();
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		deluge::gui::ui::ShellRuntime::cancelWake();
		// The scene as the firmware leaves it (the host's ports, the guest's controls), at a boot's first visit, and
		// the sample clock where the side found it.
		deluge::gui::ui::wireShellGuestServices();
		deluge::ui::scenes::performance::performance_scene().reset();
		AudioEngine::audioSampleTimer = saved_samples_;
	}
	ShimSide(const ShimSide&) = delete;
	ShimSide& operator=(const ShimSide&) = delete;

	void enter() override {
		for (uint8_t b = 1; b < static_cast<uint8_t>(ButtonId::Count); ++b) {
			legacy_hold(static_cast<ButtonId>(b), false);
		}
		for (auto& column : matrixDriver.padStates) {
			std::ranges::fill(column, false);
		}
		deluge::ui::scenes::spec::stage({});
		nullifyUIs();
		// Input the last case fed after its last tick waits in the shell's window: dropped, or this case's first tick
		// hands it to whatever root is up by then.
		deluge::gui::ui::shellRuntime().shell().discard_pending_input();
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		reseed_();
		deluge::gui::ui::wireShellGuestServices();
		ports_ = deluge::ports::host_ports();
		ports_.performance_layouts = &layouts_;
		auto& scene = deluge::ui::scenes::performance::performance_scene();
		scene.set_ports(&ports_);
		scene.reset();
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
		base_samples_ = AudioEngine::audioSampleTimer + kGapBetweenCasesMs * kSamplesPerMs;
		AudioEngine::audioSampleTimer = base_samples_;
		seat_root(deluge::ui::scenes::root_kind::kPerformance);
		(void)deluge::gui::ui::shellRootView.open(deluge::ui::scenes::root_kind::kPerformance);
		(void)deluge::gui::ui::shellRootView.timerCallback();
		popups_.clear();
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		// Input reaches the board, and the shell hands it to the top scene: the session's once a jump left for it.
		AudioEngine::audioSampleTimer = base_samples_ + at_ms * kSamplesPerMs;
		switch (s.kind) {
		case diff::Step::Kind::Button:
			legacy_hold(s.button, s.down);
			deluge::test::ShellDrive::queue_button(s.button, s.down);
			break;
		case diff::Step::Kind::Pad:
			matrixDriver.padStates[s.x][s.y] = s.down;
			deluge::test::ShellDrive::queue_pad(s.x, s.y, s.down ? 64 : 0);
			break;
		case diff::Step::Kind::Encoder:
			deluge::test::ShellDrive::queue_turn(s.encoder, s.detents);
			break;
		}
		deluge::test::ShellDrive::pass();
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		AudioEngine::audioSampleTimer = base_samples_ + at_ms * kSamplesPerMs;
		// The root's timer (the performance view's, or the session's once a jump left for it): the shell draws and
		// sends its frame.
		(void)deluge::gui::ui::shellRuntime().rootHost()->timerCallback();
		// A popup the shell put up is recorded, as legacy's side records its popups, and taken down before the frame is
		// read: legacy's side draws none. The knob value popup, legacy's display drew on its popup layer, is taken down
		// unrecorded.
		bool took = false;
		deluge::ui::shell::SceneStack& stack = deluge::gui::ui::shellRuntime().shell().stack();
		while (stack.depth() > 1
		       && (stack.top().kind() == deluge::ui::shell::SceneKind::Popup || stack.top().in_popup_slot())) {
			if (stack.top().kind() == deluge::ui::shell::SceneKind::Popup) {
				popups_.shown(static_cast<const deluge::ui::shell::PopupScene&>(stack.top()).text());
			}
			stack.pop(stack.top().kind());
			took = true;
		}
		if (took) {
			(void)deluge::gui::ui::shellRuntime().rootHost()->timerCallback();
		}
		diff::Frame out;
		deluge::hid::display::OLED::clearMainImage();
		deluge::gui::ui::shellRuntime().copyOled(
		    deluge::hid::display::OLED::main); // the shell's frame, not a legacy render
		out.oled = page_major_to_pbm(deluge::hid::display::OLED::main.bytes().data(), 128, 48);
		std::memset(PadLEDs::image, 0, sizeof(PadLEDs::image));
		uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		(void)deluge::gui::ui::shellRuntime().rootHost()->renderMainPads(0xFFFFFFFFu, PadLEDs::image, occupancy, true);
		(void)deluge::gui::ui::shellRuntime().rootHost()->renderSidebar(0xFFFFFFFFu, PadLEDs::image, occupancy);
		for (size_t y = 0; y < diff::kPadRows; ++y) {
			for (size_t x = 0; x < diff::kPadColumns; ++x) {
				const gfx::Color c =
				    PadLEDs::prepareColour(static_cast<int32_t>(x), static_cast<int32_t>(y), PadLEDs::image[y][x]);
				out.pads[y][x] = {c.r, c.g, c.b};
			}
		}
		out.model = model_digest();
		out.popups = diff::popups_text(popups_.events());
		popups_.clear();
		return out;
	}

private:
	static constexpr uint32_t kSamplesPerMs = 44;
	void (*reseed_)();
	deluge::ui::scenes::spec::PopupCapture& popups_;
	uint32_t idle_ms_;
	uint32_t saved_samples_ = AudioEngine::audioSampleTimer;
	AbsentLayouts layouts_;
	deluge::ui::scenes::bind::Ports ports_{};
	uint32_t base_samples_ = 0;
};

/// @brief `PerformanceScene`, the root of a shell over fake surfaces, fed through a real input lowering, its popups
///        captured before the shell would draw them.
class SceneSide final : public diff::Side {
public:
	/// @param reseed Puts a fresh song in place for each case (the same as legacy's side uses).
	SceneSide(void (*reseed)(), deluge::ui::scenes::spec::PopupCapture& popups)
	    : reseed_(reseed), popups_(popups),
	      fake_(deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()),
	      shell_(fake_, deluge::ui::scenes::deluge_profile(), reg_, deluge::ui::shell::Services{},
		         deluge::ui::shell::ShellConfig{.frame_ms = deluge::ui::shell::kGraphicsRoutineMs}) {
		ports_ = deluge::ports::host_ports();
		ports_.performance_layouts = &layouts_;
		deluge::ui::scenes::performance::performance_scene().set_ports(&ports_);
		// The side takes the notices itself, recorded as they are pushed: its shell shows none.
		shell_.set_owns_notices(false);
	}
	~SceneSide() override {
		shell_.set_services({});
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
		deluge::ui::scenes::session::session_scene().set_learn(nullptr);
		deluge::ui::scenes::session::session_scene().set_controls(nullptr);
		deluge::ui::scenes::arranger::arranger_scene().set_learn(nullptr);
		deluge::ui::scenes::arranger::arranger_scene().set_controls(nullptr);
		// The scene as the firmware leaves it (the host's ports, the guest's controls), at a boot's first visit.
		deluge::gui::ui::wireShellGuestServices();
		deluge::ui::scenes::performance::performance_scene().reset();
	}
	SceneSide(const SceneSide&) = delete;
	SceneSide& operator=(const SceneSide&) = delete;
	/// @brief The MIDI learn this side's shell routes LEARN to, which the session's sidebar pads offer targets to.
	[[nodiscard]] const deluge::ui::scenes::services::MidiLearn& learn() const { return *services_->learn; }

	void enter() override {
		for (uint8_t b = 1; b < static_cast<uint8_t>(ButtonId::Count); ++b) {
			legacy_hold(static_cast<ButtonId>(b), false);
		}
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
		lowering_ = std::make_unique<deluge::ui::shell::InputLowering>(deluge::ui::scenes::deluge_profile(),
		                                                               deluge::ui::shell::LoweringConfig{});
		reseed_();
		// The real services over this shell, told about the case's song: an event the scene leaves goes to them, as the
		// shell's router sends it (the mod knobs, then the global controls, then MIDI learn).
		services_.emplace();
		services_->song = currentSong;
		services_->mod_target = currentSong; // the knobs on the song, where the rig's root view puts them
		services_->installer()(shell_);
		deluge::ui::scenes::performance::performance_scene().set_global_controls(&*services_->controls);
		deluge::ui::scenes::session::session_scene().set_learn(&*services_->learn);
		deluge::ui::scenes::session::session_scene().set_controls(&*services_->controls);
		deluge::ui::scenes::arranger::arranger_scene().set_learn(&*services_->learn);
		deluge::ui::scenes::arranger::arranger_scene().set_controls(&*services_->controls);
		// Notices an earlier spec left queued would otherwise be drawn as this case's popups.
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
		epoch_ms_ += kGapBetweenCasesMs;
		deluge::ui::scenes::performance::performance_scene().reset();
		deluge::ui::scenes::performance::performance_scene().open(std::nullopt, &currentSong->project);
		shell_.init(deluge::ui::shell::SceneId{deluge::ui::scenes::performance::kPerformanceSceneKind, 0});
		shell_.tick(epoch_ms_);
		popups_.clear();
	}

	void feed(const diff::Step& s, uint32_t case_ms) override {
		const uint32_t at_ms = epoch_ms_ + case_ms;
		lowering_->begin_tick(at_ms);
		using deluge::ui::shell::UiEvent;
		auto& scene = deluge::ui::scenes::performance::performance_scene();
		switch (s.kind) {
		case diff::Step::Kind::Button: {
			// What legacy's arms the host runs read of the buttons (`isButtonPressed`), as the board would set it.
			legacy_hold(s.button, s.down);
			const auto [x, y] = matrix_xy(s.button);
			lowering_->on_board_event(
			    DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(s.down ? 255 : 0)}, at_ms);
			UiEvent e{UiEvent::Kind::AllReleased};
			while (lowering_->next(e)) {
				route(e, at_ms);
			}
			break;
		}
		case diff::Step::Kind::Pad:
			shell_.lowering().on_host_pad(s.x, s.y, s.down ? 64 : 0, false, at_ms);
			shell_.lowering().discard_pending();
			note(scene.handle(UiEvent{.kind = UiEvent::Kind::Pad,
			                          .x = s.x,
			                          .y = s.y,
			                          .velocity = static_cast<uint8_t>(s.down ? 64 : 0),
			                          .on = s.down},
			                  ui_context(at_ms)));
			break;
		case diff::Step::Kind::Encoder:
			route(UiEvent{.kind = UiEvent::Kind::Encoder, .encoder = s.encoder, .delta = s.detents}, at_ms);
			break;
		}
		lowering_->end_tick(at_ms);
		// The root view or UI a press asked for opens after the tick, as the guest's host opens it.
		deluge::ports::dispatchRootViewOpens();
	}

	[[nodiscard]] diff::Frame frame(uint32_t case_ms) override {
		const uint32_t at_ms = epoch_ms_ + case_ms;
		// A notice was recorded as a popup when it was raised; the shell does not draw it into the frame.
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
		// Every frame repaints: on the device the root host relays legacy's renders of the root (an undo's among them)
		// to the scene, and this side has no root host; the scene's display is its state, so a repaint shows nothing a
		// device frame would not.
		repaint_ = false;
		shell_.boot();
		shell_.tick(at_ms);
		diff::Frame out;
		out.oled = fake_.pbm(0);
		const deluge::ui::gfx::grid::PadGrid& g = fake_.grid().grid();
		for (size_t y = 0; y < diff::kPadRows; ++y) {
			for (size_t x = 0; x < diff::kPadColumns; ++x) {
				const auto c = g.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
				out.pads[y][x] = {c.r, c.g, c.b};
			}
		}
		out.model = model_digest();
		out.popups = diff::popups_text(popups_.events());
		popups_.clear();
		return out;
	}

private:
	[[nodiscard]] deluge::ui::shell::UiContext ui_context(uint32_t at_ms) const {
		return deluge::ui::shell::UiContext{
		    lowering_->held(),    lowering_->held_pads(), lowering_->shift(), lowering_->sticky(), at_ms,
		    lowering_->profile(), lowering_.get()};
	}
	/// @brief The scene, then each service in the router's order until one handles @p e.
	void route(const deluge::ui::shell::UiEvent& e, uint32_t at_ms) {
		const deluge::ui::shell::UiContext ctx = ui_context(at_ms);
		const deluge::ui::shell::Result r = deluge::ui::scenes::performance::performance_scene().handle(e, ctx);
		note(r);
		if (r.handled) {
			return;
		}
		for (deluge::ui::shell::Service* service : {static_cast<deluge::ui::shell::Service*>(&*services_->knobs),
		                                            static_cast<deluge::ui::shell::Service*>(&*services_->controls),
		                                            static_cast<deluge::ui::shell::Service*>(&*services_->learn)}) {
			const deluge::ui::shell::Result sr = service->handle(e, ctx);
			note(sr);
			if (sr.handled) {
				return;
			}
		}
	}

	void note(const deluge::ui::shell::Result& r) {
		popups_.take(r);
		for (const deluge::ui::shell::Action& a : r.actions) {
			if (a.kind == deluge::ui::shell::Action::Kind::RepaintAll
			    || a.kind == deluge::ui::shell::Action::Kind::Repaint) {
				repaint_ = true;
			}
		}
	}

	void (*reseed_)();
	deluge::ui::scenes::spec::PopupCapture& popups_;
	AbsentLayouts layouts_;
	deluge::ui::scenes::bind::Ports ports_{};
	deluge::ui::shell::SceneRegistry reg_ = deluge::ui::scenes::scene_registry();
	::uitest::FakeSurfaceSet fake_;
	deluge::ui::shell::Shell shell_;
	std::unique_ptr<deluge::ui::shell::InputLowering> lowering_;
	std::optional<deluge::ui::scenes::spec::RealServices> services_;
	uint32_t epoch_ms_ = 0;
	bool repaint_ = false;
};

} // namespace deluge::ui::test::performance
