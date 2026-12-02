#pragma once
/// @file
/// @brief The session view's differential rig: a song of the case's kind, legacy's side of the differential driver,
///        and the model digest and launch log both sides are compared on.
///
/// The digest and the launch log read the song, the playback handler and the session playback mode, never either
/// side: each clip's place, type, names, colour and section, the sections' repeats, the layout and its scroll, the
/// undo depth, and per clip whether it plays, is armed, solos or records, with the tick a queued launch waits for. So
/// they stay valid when the legacy view is gone, and a launch one side makes and the other does not shows as a model
/// difference. The LEDs are each side's own: legacy's are its indicator state, the scene's its board's.

#include "support/differential/differential.h"
#include "support/mocks/fake_surfaces.h"
#include "support/popup_capture.h"
#include "support/real_services.h"
#include "support/session_song.h"
#include "support/song_fixture.h"

#include "base/notify/notice_queue.h"
#include "gui/ui/load/instrument_load.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/shell_host.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/session/session_scene.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/shell.h"

#include "gui/context_menu/clip_settings/new_clip_type.h"
#include "gui/ui/shell_host/session_model.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_view.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/performance_root.h"
#include "gui/views/session_root.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "ui/scenes/profile.h"
#include "ui/shell/notices.h"
#include "ui/shell/profile.h"
#include "unit/ui/gfx/support/pbm.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <format>
#include <memory>
#include <string>
#include <utility>
#include <vector>

/// @name Legacy's own held-button state, reached by bare `extern` (file-local in `hid/buttons.cpp`, no header): what
///       `isButtonPressed` / `isShiftButtonPressed` read.
/// @{
namespace Buttons {
extern bool buttonStates[NUM_BUTTON_COLS + 1][NUM_BUTTON_ROWS];
extern bool shiftCurrentlyPressed;
extern bool shiftCurrentlyStuck;
} // namespace Buttons
/// @}

/// @name `PadLEDs`' greyout and slow flash, which `prepareColour` applies and a shell another side ran can leave set.
/// @{
namespace PadLEDs {
extern uint32_t greyoutCols;
extern uint32_t greyoutRows;
extern uint8_t slowFlashSquares[kDisplayHeight];
extern int32_t greyProportion;
} // namespace PadLEDs
/// @}

namespace deluge::ui::test::session {

namespace diff = deluge::ui::test::differential;
using deluge::ui::shell::ButtonId;

/// @brief The root view and the transition both sides hand the host: which view is the root (`s` session, `a`
///        arranger, `i` instrument clip, `u` audio clip, `t` automation, `k` keyboard, `p` performance), the pad
///        animation under way (legacy's transition modes, `-` for none), and the song's current clip by session index
///        (`-1` for none or one outside the session).
inline std::string view_digest() {
	const RootUI* root = getRootUI();
	char r = '?';
	if (root == &sessionView || root == &sessionRootForTest()) {
		r = 's';
	}
	else if (root == &arrangerView) {
		r = 'a';
	}
	else if (root == &instrumentClipView) {
		r = 'i';
	}
	else if (root == &audioClipView) {
		r = 'u';
	}
	else if (root == &automationView) {
		r = 't';
	}
	else if (root == &keyboardScreen) {
		r = 'k';
	}
	else if (root == &performanceView) {
		r = 'p';
	}
	std::string anim = "-";
	for (const uint32_t mode : {UI_MODE_INSTRUMENT_CLIP_EXPANDING, UI_MODE_INSTRUMENT_CLIP_COLLAPSING,
	                            UI_MODE_AUDIO_CLIP_EXPANDING, UI_MODE_AUDIO_CLIP_COLLAPSING, UI_MODE_EXPLODE_ANIMATION,
	                            UI_MODE_IMPLODE_ANIMATION, UI_MODE_HOLDING_ARRANGEMENT_ROW}) {
		if (isUIModeActive(mode)) {
			anim = std::format("{}", mode);
		}
	}
	int32_t current = -1;
	const auto& clips = currentSong->live.clips.session_clips;
	for (int32_t i = 0; i < std::ssize(clips); ++i) {
		if (clips[i] == currentSong->getCurrentClip()) {
			current = i;
		}
	}
	return std::format("root={} anim={} current={}", r, anim, current);
}

/// @brief The digest both sides are compared on: the song and the launch log. Legacy's LEDs are its indicator state
///        and the scene's its board's, written by different hands (legacy's views set the mod LEDs the scene's
///        services set), so the LEDs are compared on the shared shell (`ShimSide`) and by the parity scripts.
/// @brief Whether the digest names the LEDs too: legacy's indicators against the root view's, which writes them to the
///        same indicators on the shared shell (`ShimSide`). The scene's own shell drives a fake board instead.
inline bool g_digest_leds = false;
/// @brief Whether the LEDs read the shared shell's blinks too (the root view's side writes then).
inline bool g_digest_shell_blinks = false;

inline std::string legacy_leds();

inline std::string model_digest() {
	// Under a UI over the session the LEDs are the UI's, which legacy's side never ticks (the guest drives a menu's).
	// New Clip Type is the exception: its LEDs (the option's type, BACK) are the scene's picker's.
	if (g_digest_leds
	    && (getCurrentUI() == &sessionView || getCurrentUI() == &sessionRootForTest()
	        || getCurrentUI() == &deluge::gui::context_menu::clip_settings::newClipType)
	    && deluge::gui::ui::shellRuntime().shell().stack().depth() <= 1) {
		return std::format("{} | {} | {} | leds={}", song_digest(), launch_log(), view_digest(), legacy_leds());
	}
	return std::format("{} | {} | {}", song_digest(), launch_log(), view_digest());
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

/// @brief Legacy's lit LEDs: each button's LED by `ButtonId`, then the mod LEDs, a blinking one marked `*`.
inline std::string legacy_leds() {
	std::string out;
	auto add = [&](indicator_leds::LED led, std::string_view name, std::optional<ButtonId> button = std::nullopt) {
		// A blink is legacy's blinker, or on the shared shell the root view's blink, which the shell drives by turning
		// the indicator on and off.
		const bool blinking = indicator_leds::getLedBlinkerIndex(led) != 255
		                      || (g_digest_shell_blinks && button
		                          && deluge::gui::ui::shellRuntime().shell().led_blinking(
		                              static_cast<deluge::ui::widgets::core::LedId>(*button)));
		if (indicator_leds::ledStates[static_cast<int32_t>(led)] || blinking) {
			out += std::format("{}{} ", name, blinking ? "*" : "");
		}
	};
	for (uint8_t b = 1; b < static_cast<uint8_t>(ButtonId::Mod0); ++b) {
		const auto [x, y] = matrix_xy(static_cast<ButtonId>(b));
		if (x != 255) {
			const auto xy = deluge::hid::button::toXY(legacy_button(static_cast<ButtonId>(b)));
			add(static_cast<indicator_leds::LED>(indicator_leds::fromXY(xy.x, xy.y)), std::format("b{}", b),
			    static_cast<ButtonId>(b));
		}
	}
	for (int32_t m = 0; m < 8; ++m) {
		add(indicator_leds::modLed[m], std::format("m{}", m));
	}
	return out;
}

/// @brief Every LED off and not blinking, a button's or a mod LED's, as a fresh case starts.
inline void reset_legacy_leds() {
	std::fill_n(indicator_leds::ledStates, NUM_LED_COLS * NUM_LED_ROWS, false);
	for (uint8_t b = 1; b < static_cast<uint8_t>(ButtonId::Mod0); ++b) {
		const auto [x, y] = matrix_xy(static_cast<ButtonId>(b));
		if (x != 255) {
			const auto xy = deluge::hid::button::toXY(legacy_button(static_cast<ButtonId>(b)));
			indicator_leds::stopLedBlinking(static_cast<indicator_leds::LED>(indicator_leds::fromXY(xy.x, xy.y)));
		}
	}
	for (indicator_leds::LED led : indicator_leds::modLed) {
		indicator_leds::stopLedBlinking(led);
	}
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

/// @brief A song of the case's kind, current, its first clip current, the session view its root in the rows layout.
///        `reseed()` puts a fresh song in its place, so every case starts from the same model.
struct Rig {
	deluge::ui::scenes::spec::SongFixture f{};
	Song* const saved_song = currentSong;
	explicit Rig(SongKind kind = SongKind::Boot) { reseed(kind); }
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
	~Rig() {
		if (playbackHandler.playbackState != 0) {
			playbackHandler.endPlayback();
		}
		view.releaseActiveModControllable();
		nullifyUIs();
		actionLogger.deleteAllLogs();
		deluge::ui::scenes::spec::make_current(saved_song);
		retire(f.song);
	}
	/// @brief A fresh song of @p kind, current, the rows layout scrolled to show its first clip on the top row (the
	///        boot song) or all eight (the eight-clip song), an empty undo log and the transport stopped.
	void reseed(SongKind kind) {
		namespace spec = deluge::ui::scenes::spec;
		if (playbackHandler.playbackState != 0) {
			playbackHandler.endPlayback();
		}
		actionLogger.deleteAllLogs();
		deluge::gui::session_model::restart_track_hues(); // a new track's hue the same on either side
		Song* const previous = f.song;
		build_song(f, kind);
		::session.cancelAllArming();
		::session.cancelAllLaunchScheduling();
		::session.lastSectionArmed = 255;
		::session.numRepeatsTilLaunch = 0; // which the last case's playback may have left
		// Any UI the last case opened, the guest's (a song browser, a menu) too: a browser left up reads as a load.
		nullifyUIs();
		setRootUILowLevel(&sessionView);
		view.setActiveModControllableTimelineCounter(f.song, false);
		retire(previous);
	}
	/// @brief @p old, a song this rig made and has replaced, freed as the app frees a replaced song: hundreds of cases
	///        would otherwise fill the allocation guard's table.
	void retire(Song* old) const {
		if (old != nullptr && old != saved_song && old != currentSong) {
			AudioEngine::retire(old);
			AudioEngine::awaitRetired();
		}
	}
	/// @brief Start the song on the internal clock, as PLAY does, with no count-in.
	static void play() { playbackHandler.setupPlaybackUsingInternalClock(0, false); }
};

/// @brief A frame's screen while a UI is open over the view: the menus' and browsers' own specs compare those.
inline constexpr const char* kUiOverView = "(a UI over the view)";

/// @brief A preset read off the card (a new track's synth or kit) run to its end, as the app loop runs it on the
///        device: nothing here runs that loop.
inline void settle_loads() {
	// At least one run: a request queued behind a load that has finished waits, idle, for the loop's next run.
	int32_t runs = 0;
	do {
		deluge::gui::instrumentLoad.routine();
	} while (++runs < 20000 && deluge::gui::instrumentLoad.inFlight());
}

/// @brief Whether the case running lets its loads finish across its waits: a case that reads a preset off the card
///        sets it; every other case leaves a load as the rig always has, in flight until the next case drops it.
inline bool g_settle_loads = false;

/// @brief When a side's frame lets its loads finish: across a wait of at least `kWaitMs` (a case that gives the card
///        time), the same on either side. As a case begins, on its fresh song, a load the last case left is dropped
///        (`InstrumentLoad` drops one asked under another song), so none lands in the next.
class LoadSettler {
public:
	static constexpr uint32_t kWaitMs = 200;
	void begin() {
		settle_loads();
		last_ms_ = diff::kFirstFrameMs; // the case's first frame is no wait
	}
	/// @return Whether the loads were let finish.
	bool at(uint32_t ms) {
		const bool settle = g_settle_loads && ms - last_ms_ >= kWaitMs;
		if (settle) {
			settle_loads();
		}
		last_ms_ = ms;
		return settle;
	}

private:
	uint32_t last_ms_ = 0;
};

/// @brief A frame's surfaces once the root is another view: the device shows that view and sends it the input, so
///        neither side's session is drawn or fed after a transition has changed the root; the model and popups go on
///        being compared.
inline constexpr const char* kOtherRoot = "(another root view)";

/// @brief Whether the session is still the root view (a transition has not opened another).
[[nodiscard]] inline bool session_is_root() {
	return getRootUI() == &sessionView || getRootUI() == &sessionRootForTest();
}

/// @brief Seconds pass between visits on the device, so whatever an earlier case armed has expired by the next.
inline constexpr uint32_t kGapBetweenCasesMs = 10'000;

/// @brief Legacy's `SessionView`, driven through its own hooks with legacy's held-button state set first, read back
///        through its render hooks; its UI timer runs when a step's wait passes its time.
class LegacySide final : public diff::Side {
public:
	/// @param enter_view Runs the view's entry for a case: a fresh song of the case's kind, the view opened on it.
	explicit LegacySide(void (*enter_view)()) : enter_view_(enter_view) {}
	/// @brief The popups this side records, which the scene side shares (one capture is the display at a time).
	[[nodiscard]] deluge::ui::scenes::spec::PopupCapture& popups() { return popups_; }

	void enter() override {
		for (uint8_t b = 1; b < static_cast<uint8_t>(ButtonId::Count); ++b) {
			legacy_hold(static_cast<ButtonId>(b), false);
		}
		for (auto& column : matrixDriver.padStates) {
			std::ranges::fill(column, false);
		}
		reset_legacy_leds();
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		currentUIMode = UI_MODE_NONE;
		::PadLEDs::greyoutCols = 0;
		::PadLEDs::greyoutRows = 0;
		std::ranges::fill(::PadLEDs::slowFlashSquares, 255);
		// The view's own latches (held clip, section and pad-release markers, grid mode and presses): a fresh view.
		std::destroy_at(&sessionView);
		std::construct_at(&sessionView);
		base_samples_ = AudioEngine::audioSampleTimer + kGapBetweenCasesMs * kSamplesPerMs;
		AudioEngine::audioSampleTimer = base_samples_;
		// The view's MIDI learn state, which outlives a view: none held, the flash off.
		uiTimerManager.unsetTimer(TimerName::MIDI_LEARN_FLASH);
		view.thingPressedForMidiLearn = MidiLearn::NONE;
		view.learnedThing = nullptr;
		view.midiLearnFlashOn = false;
		enter_view_();
		loads_.begin();
		(void)static_cast<UI&>(sessionView).opened();
		if (after_enter != nullptr) {
			after_enter();
		}
		popups_.clear();
	}

	/// @brief Run after each entry, when a case sets it: a mode the song menu enters (MIDI learn, the macros).
	void (*after_enter)() = nullptr;

	/// @brief One input to New Clip Type over the session, which hands its pads and buttons back to the view.
	static void feed_picker(const diff::Step& s) {
		UI* const ui = getCurrentUI();
		switch (s.kind) {
		case diff::Step::Kind::Button:
			legacy_hold(s.button, s.down);
			(void)ui->buttonAction(legacy_button(s.button), s.down);
			break;
		case diff::Step::Kind::Pad:
			matrixDriver.padStates[s.x][s.y] = s.down;
			(void)ui->padAction(s.x, s.y, s.down ? 64 : 0);
			break;
		case diff::Step::Kind::Encoder:
			if (s.encoder == widgets::core::EncoderRole::Select) {
				ui->selectEncoderAction(s.detents);
			}
			else if (s.encoder == widgets::core::EncoderRole::Horizontal) {
				(void)ui->horizontalEncoderAction(s.detents);
			}
			else if (s.encoder == widgets::core::EncoderRole::Vertical) {
				(void)ui->verticalEncoderAction(s.detents);
			}
			break;
		default:
			break;
		}
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		advance(at_ms);
		// Once the root is another view, or a UI is open over the session, the input is theirs. New Clip Type, the
		// grid's new-track picker, takes it as the device hands it on: the scene's own picker answers it.
		if (session_is_root() && getCurrentUI() == &deluge::gui::context_menu::clip_settings::newClipType) {
			feed_picker(s);
			return;
		}
		if (!session_is_root() || getCurrentUI() != &sessionView) {
			return;
		}
		switch (s.kind) {
		case diff::Step::Kind::Button:
			legacy_hold(s.button, s.down);
			if (s.button == ButtonId::Play) {
				if (s.down) {
					if (playbackHandler.playbackState != 0) {
						playbackHandler.endPlayback();
					}
					else {
						Rig::play();
					}
				}
				break;
			}
			(void)sessionView.buttonAction(legacy_button(s.button), s.down);
			break;
		case diff::Step::Kind::Pad:
			matrixDriver.padStates[s.x][s.y] = s.down;
			(void)sessionView.padAction(s.x, s.y, s.down ? 64 : 0);
			break;
		case diff::Step::Kind::Encoder:
			if (s.encoder == widgets::core::EncoderRole::Select) {
				sessionView.selectEncoderAction(s.detents);
			}
			else if (s.encoder == widgets::core::EncoderRole::Horizontal) {
				(void)sessionView.horizontalEncoderAction(s.detents);
			}
			else if (s.encoder == widgets::core::EncoderRole::Vertical) {
				(void)sessionView.verticalEncoderAction(s.detents);
			}
			break;
		}
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		advance(at_ms);
		(void)loads_.at(at_ms);
		Timer& timer = uiTimerManager.getTimer(TimerName::UI_SPECIFIC);
		if (timer.active && static_cast<int32_t>(timer.triggerTime - AudioEngine::audioSampleTimer) < 0) {
			timer.active = false;
			(void)sessionView.timerCallback();
		}
		// The horizontal zoom and scroll slides, which `PadLEDs` ends within a frame or two on the device and nothing
		// runs here: their modes would refuse every later input. The scene draws the end state at once.
		for (const uint32_t slide : {UI_MODE_HORIZONTAL_ZOOM, UI_MODE_HORIZONTAL_SCROLL}) {
			if (isUIModeActive(slide)) {
				exitUIMode(slide);
			}
		}
		// The view's graphics routine, as the device runs it each frame: its tick squares (painted from `PadLEDs`'
		// slow-flash squares below) and its follow of a linear recording.
		if (session_is_root() && getCurrentUI() == &sessionView) {
			sessionView.graphicsRoutine();
		}
		// MIDI learn's flash, stepped once a frame and re-armed from it, as the scene's learn service steps it.
		if (Timer& flash = uiTimerManager.getTimer(TimerName::MIDI_LEARN_FLASH);
		    flash.active && static_cast<int32_t>(flash.triggerTime - AudioEngine::audioSampleTimer) <= 0) {
			flash.active = false;
			view.midiLearnFlash();
		}
		diff::Frame out;
		deluge::hid::display::OLED::clearMainImage();
		static_cast<UI&>(sessionView).renderOLED(deluge::hid::display::OLED::main);
		// New Clip Type over the view: its window on the view's screen, the view's pads beneath (no greyout), as the
		// scene draws its picker.
		const bool picker_over = getCurrentUI() == &deluge::gui::context_menu::clip_settings::newClipType;
		if (picker_over) {
			getCurrentUI()->renderOLED(deluge::hid::display::OLED::main);
		}
		out.oled = page_major_to_pbm(deluge::hid::display::OLED::main.bytes().data(), 128, 48);
		std::memset(PadLEDs::image, 0, sizeof(PadLEDs::image));
		uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		(void)sessionView.renderMainPads(0xFFFFFFFFu, PadLEDs::image, occupancy, true);
		(void)sessionView.renderSidebar(0xFFFFFFFFu, PadLEDs::image, occupancy);
		// The greyout as it stands at the end of its fade, in or out: nothing here runs `PadLEDs`' ramp, and the
		// scene's shell greys at full strength at once; on the device both fade through that ramp.
		PadLEDs::skipGreyoutFade();
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
				const RGB c =
				    PadLEDs::prepareColour(static_cast<int32_t>(x), static_cast<int32_t>(y), PadLEDs::image[y][x]);
				out.pads[y][x] = {c.r, c.g, c.b};
			}
		}
		if (getCurrentUI() != &sessionView && !picker_over) {
			out.oled = kUiOverView;
			out.pads = {};
		}
		if (!session_is_root()) {
			out.oled = kOtherRoot;
			out.pads = {};
		}
		out.model = model_digest();
		out.popups = diff::popups_text(popups_.events());
		popups_.clear();
		return out;
	}

	/// @brief Back from the clip a case entered, as the clip view's way out runs (`ClipMinder::transitionToSession`):
	///        the collapse or implode set up, then its end, the session the root again.
	void come_back() {
		if (session_is_root() && currentUIMode == UI_MODE_NONE) {
			return; // nothing was entered
		}
		// Time passes in the clip view: the grid's pulse timer fires under the explode (or the other view) and stops
		// the pulse, as it does on the device within a pulse's 50 ms.
		if (Timer& pulse = uiTimerManager.getTimer(TimerName::SELECTED_CLIP_PULSE); pulse.active) {
			pulse.active = false;
			sessionView.gridPulseSelectedClip();
		}
		currentUIMode = UI_MODE_NONE;
		sessionView.transitionToSessionView();
		sessionView.finishedTransitioningHere();
		currentUIMode = UI_MODE_NONE;
	}

private:
	LoadSettler loads_;
	static constexpr uint32_t kSamplesPerMs = 44;
	void advance(uint32_t at_ms) { AudioEngine::audioSampleTimer = base_samples_ + at_ms * kSamplesPerMs; }
	void (*enter_view_)();
	deluge::ui::scenes::spec::PopupCapture popups_;
	uint32_t base_samples_ = 0;
};

/// @brief `SessionScene` on a shell of its own over the fake board, read back from the fake's panel and grid. Pads take
///        the live path (they reach the scene at the press); the knob, control and learn services sit behind it in
///        the router's order.
class SceneSide final : public diff::Side {
public:
	SceneSide(void (*enter_view)(), deluge::ui::scenes::spec::PopupCapture& popups)
	    : enter_view_(enter_view), popups_(popups),
	      fake_(deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()),
	      shell_(fake_, deluge::ui::scenes::deluge_profile(), reg_, deluge::ui::shell::Services{},
	             deluge::ui::shell::ShellConfig{.frame_ms = deluge::ui::shell::kGraphicsRoutineMs}) {
		ports_ = deluge::gui::shell_host::host_ports();
		deluge::ui::scenes::session::session_scene().set_ports(&ports_);
	}
	~SceneSide() override {
		deluge::ui::scenes::session::session_scene().set_learn(nullptr);
		deluge::ui::scenes::session::session_scene().set_controls(nullptr);
		shell_.set_services({});
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
		deluge::gui::ui::wireShellGuestServices();
		deluge::ui::scenes::session::session_scene().reset();
	}
	SceneSide(const SceneSide&) = delete;
	SceneSide& operator=(const SceneSide&) = delete;

	void enter() override {
		display->cancelPopup();
		for (uint8_t b = 1; b < static_cast<uint8_t>(ButtonId::Count); ++b) {
			legacy_hold(static_cast<ButtonId>(b), false);
		}
		for (auto& column : matrixDriver.padStates) {
			std::ranges::fill(column, false);
		}
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
		lowering_ = std::make_unique<deluge::ui::shell::InputLowering>(deluge::ui::scenes::deluge_profile(),
		                                                               deluge::ui::shell::LoweringConfig{});
		base_samples_ = AudioEngine::audioSampleTimer + kGapBetweenCasesMs * kSamplesPerMs;
		AudioEngine::audioSampleTimer = base_samples_;
		currentUIMode = UI_MODE_NONE;
		enter_view_();
		loads_.begin();
		services_.emplace();
		services_->song = currentSong;
		services_->installer()(shell_);
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
		epoch_ms_ += kGapBetweenCasesMs;
		// A fresh scene, as legacy's side constructs a fresh `SessionView`: what outlives a gesture but not the view
		// (the kind last made, which New Clip Type starts on) starts over with each case.
		auto& scene = deluge::ui::scenes::session::session_scene();
		std::destroy_at(&scene);
		std::construct_at(&scene);
		scene.set_ports(&ports_);
		scene.reset();
		scene.open(&currentSong->project);
		scene.set_learn(&*services_->learn);
		scene.set_controls(&*services_->controls);
		shell_.init(deluge::ui::shell::SceneId{deluge::ui::scenes::session::kSessionSceneKind, 0});
		shell_.tick(epoch_ms_);
		if (after_enter != nullptr) {
			after_enter();
		}
		popups_.clear();
	}

	/// @brief Run after each entry, when a case sets it: the scene's own entry to the mode legacy's hook enters.
	void (*after_enter)() = nullptr;

	void feed(const diff::Step& s, uint32_t case_ms) override {
		const uint32_t at_ms = epoch_ms_ + case_ms;
		AudioEngine::audioSampleTimer = base_samples_ + case_ms * kSamplesPerMs;
		if (!session_is_root() || shell_.stack().depth() > 1 || getCurrentUI() != &sessionView) {
			return;
		}
		lowering_->begin_tick(at_ms);
		using deluge::ui::shell::UiEvent;
		switch (s.kind) {
		case diff::Step::Kind::Button: {
			legacy_hold(s.button, s.down);
			if (s.button == ButtonId::Play) {
				// The transport's own button, as the rig's legacy side runs it.
				if (s.down) {
					if (playbackHandler.playbackState != 0) {
						playbackHandler.endPlayback();
					}
					else {
						Rig::play();
					}
				}
				break;
			}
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
			matrixDriver.padStates[s.x][s.y] = s.down;
			lowering_->note_live_pad(s.x, s.y, s.down ? 64 : 0);
			route(UiEvent{.kind = UiEvent::Kind::Pad,
			              .x = s.x,
			              .y = s.y,
			              .velocity = static_cast<uint8_t>(s.down ? 64 : 0),
			              .on = s.down},
			      at_ms);
			break;
		case diff::Step::Kind::Encoder:
			route(UiEvent{.kind = UiEvent::Kind::Encoder, .encoder = s.encoder, .delta = s.detents}, at_ms);
			break;
		}
		lowering_->end_tick(at_ms);
		// The root view or UI a press asked for opens after the tick, as the guest's host opens it.
		deluge::gui::shell_host::dispatchRootViewOpens();
	}

	[[nodiscard]] diff::Frame frame(uint32_t case_ms) override {
		const uint32_t at_ms = epoch_ms_ + case_ms;
		AudioEngine::audioSampleTimer = base_samples_ + case_ms * kSamplesPerMs;
		(void)loads_.at(case_ms);
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
		shell_.boot();
		shell_.tick(at_ms);
		deluge::gui::shell_host::dispatchRootViewOpens();
		diff::Frame out;
		out.oled = fake_.pbm(0);
		const deluge::ui::gfx::grid::PadGrid& g = fake_.grid().grid();
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
				const auto c = g.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
				out.pads[y][x] = {c.r, c.g, c.b};
			}
		}
		// A UI the scene opened over itself, on its own shell or through the host (the song's menu).
		if (shell_.stack().depth() > 1 || getCurrentUI() != &sessionView) {
			out.oled = kUiOverView;
			out.pads = {};
		}
		if (!session_is_root()) {
			out.oled = kOtherRoot;
			out.pads = {};
		}
		out.model = model_digest();
		out.popups = diff::popups_text(popups_.events());
		popups_.clear();
		return out;
	}

	/// @brief Back from the clip a case entered: the clip view's way out (the host's collapse or implode, shared with
	///        legacy), then the session the root again, the scene entered afresh on its shell as a root returns.
	void come_back() {
		if (session_is_root() && currentUIMode == UI_MODE_NONE) {
			return;
		}
		currentUIMode = UI_MODE_NONE;
		sessionView.transitionToSessionView();
		currentUIMode = UI_MODE_NONE;
		setRootUILowLevel(&sessionView);
		// As `ShellRootView::opened` re-roots its scene: the stack's root replaced, every surface repainted.
		deluge::ui::scenes::session::session_scene().open(&currentSong->project);
		(void)shell_.stack().replace_root(
		    deluge::ui::shell::SceneId{deluge::ui::scenes::session::kSessionSceneKind, 0});
		shell_.boot();
	}

private:
	LoadSettler loads_;
	static constexpr uint32_t kSamplesPerMs = 44;
	[[nodiscard]] deluge::ui::shell::UiContext ui_context(uint32_t at_ms) const {
		return deluge::ui::shell::UiContext{
		    lowering_->held(),    lowering_->held_pads(), lowering_->shift(), lowering_->sticky(), at_ms,
		    lowering_->profile(), lowering_.get()};
	}
	/// @brief The scene, then each service in the router's order until one handles @p e.
	void route(const deluge::ui::shell::UiEvent& e, uint32_t at_ms) {
		const deluge::ui::shell::UiContext ctx = ui_context(at_ms);
		const deluge::ui::shell::Result r = deluge::ui::scenes::session::session_scene().handle(e, ctx);
		popups_.take(r);
		// A UI the scene opens over itself (a context menu) goes on the stack, as the shell's router puts it.
		for (const deluge::ui::shell::Action& a : r.actions) {
			if (a.kind == deluge::ui::shell::Action::Kind::Push) {
				(void)shell_.stack().push(a.id);
			}
		}
		if (r.handled) {
			return;
		}
		for (deluge::ui::shell::Service* service : {static_cast<deluge::ui::shell::Service*>(&*services_->knobs),
		                                            static_cast<deluge::ui::shell::Service*>(&*services_->controls),
		                                            static_cast<deluge::ui::shell::Service*>(&*services_->learn)}) {
			const deluge::ui::shell::Result sr = service->handle(e, ctx);
			popups_.take(sr);
			if (sr.handled) {
				return;
			}
		}
	}

	void (*enter_view_)();
	deluge::ui::scenes::spec::PopupCapture& popups_;
	deluge::ui::scenes::bind::Ports ports_{};
	deluge::ui::shell::SceneRegistry reg_ = deluge::ui::scenes::scene_registry();
	::uitest::FakeSurfaceSet fake_;
	deluge::ui::shell::Shell shell_;
	std::unique_ptr<deluge::ui::shell::InputLowering> lowering_;
	std::optional<deluge::ui::scenes::spec::RealServices> services_;
	uint32_t epoch_ms_ = 0;
	uint32_t base_samples_ = 0;
};

/// @brief `SessionScene` hosted as a legacy root view (`sessionRootForTest`, `gui/views/session_root.h`) on the
///        firmware's one shell: fed through the root view's own hooks, as legacy's `Buttons` and `MatrixDriver` call
///        them, ticked through its `timerCallback`, and read back as legacy's frame is (the shell's screen, the pads
///        through the pad driver, greyout included), with the LEDs legacy's indicators hold.
class ShimSide final : public diff::Side {
public:
	/// @param enter_view Runs the view's entry for a case, as legacy's side does: a fresh song of the case's kind.
	ShimSide(void (*enter_view)(), deluge::ui::scenes::spec::PopupCapture& popups)
	    : enter_view_(enter_view), popups_(popups),
	      idle_ms_(deluge::gui::ui::shellRuntime().shell().screensaver_idle_ms()) {
		// The gap between cases is idle time on the shell's clock: the screensaver stays off, as on legacy's side.
		deluge::gui::ui::shellRuntime().shell().set_screensaver_idle_ms(0);
	}
	~ShimSide() override {
		deluge::gui::ui::shellRuntime().shell().set_screensaver_idle_ms(idle_ms_);
		nullifyUIs();
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		deluge::gui::ui::shellRuntime().setRootHost(nullptr);
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		deluge::gui::ui::wireShellGuestServices();
		deluge::ui::scenes::session::session_scene().reset();
		AudioEngine::audioSampleTimer = saved_samples_;
	}
	ShimSide(const ShimSide&) = delete;
	ShimSide& operator=(const ShimSide&) = delete;

	/// @brief Run after each entry, when a case sets it: the scene's entry to the mode legacy's hook enters.
	void (*after_enter)() = nullptr;

	void enter() override {
		// Input the last case fed after its last tick waits in the shell's window: dropped, or this case's first tick
		// would hand it to the fresh scene (a tap into a clip, from a pad the last case let go).
		deluge::gui::ui::shellRuntime().shell().discard_pending_input();
		for (uint8_t b = 1; b < static_cast<uint8_t>(ButtonId::Count); ++b) {
			legacy_hold(static_cast<ButtonId>(b), false);
		}
		for (auto& column : matrixDriver.padStates) {
			std::ranges::fill(column, false);
		}
		reset_legacy_leds();
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		uiTimerManager.unsetTimer(TimerName::MIDI_LEARN_FLASH);
		currentUIMode = UI_MODE_NONE;
		::PadLEDs::greyoutCols = 0;
		::PadLEDs::greyoutRows = 0;
		std::ranges::fill(::PadLEDs::slowFlashSquares, 255);
		nullifyUIs();
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		base_samples_ = AudioEngine::audioSampleTimer + kGapBetweenCasesMs * kSamplesPerMs;
		AudioEngine::audioSampleTimer = base_samples_;
		enter_view_();
		loads_.begin();
		deluge::gui::ui::wireShellGuestServices();
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
		auto& scene = deluge::ui::scenes::session::session_scene();
		// The guest's MIDI learn is one across cases: a song-menu learn the last case left on ends.
		scene.exit_midi_learn();
		// A fresh scene, as legacy's side constructs a fresh `SessionView`, wired again as the firmware wires it.
		std::destroy_at(&scene);
		std::construct_at(&scene);
		deluge::gui::ui::wireShellGuestServices();
		scene.reset();
		setRootUILowLevel(&sessionRootForTest());
		(void)sessionRootForTest().opened();
		(void)sessionRootForTest().timerCallback();
		if (after_enter != nullptr) {
			after_enter();
		}
		popups_.clear();
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		AudioEngine::audioSampleTimer = base_samples_ + at_ms * kSamplesPerMs;
		if (!session_is_root() || getCurrentUI() != &sessionRootForTest()) {
			return;
		}
		auto& root = sessionRootForTest();
		switch (s.kind) {
		case diff::Step::Kind::Button:
			legacy_hold(s.button, s.down);
			if (s.button == ButtonId::Play) {
				// The transport's own button, as the rig's legacy side runs it.
				if (s.down) {
					if (playbackHandler.playbackState != 0) {
						playbackHandler.endPlayback();
					}
					else {
						Rig::play();
					}
				}
				break;
			}
			(void)root.buttonAction(legacy_button(s.button), s.down);
			break;
		case diff::Step::Kind::Pad:
			matrixDriver.padStates[s.x][s.y] = s.down;
			(void)root.padAction(s.x, s.y, s.down ? 64 : 0);
			break;
		case diff::Step::Kind::Encoder:
			if (s.encoder == widgets::core::EncoderRole::Select) {
				root.selectEncoderAction(s.detents);
			}
			else if (s.encoder == widgets::core::EncoderRole::Horizontal) {
				(void)root.horizontalEncoderAction(s.detents);
			}
			else if (s.encoder == widgets::core::EncoderRole::Vertical) {
				(void)root.verticalEncoderAction(s.detents);
			}
			break;
		}
		(void)root.timerCallback();
		deluge::gui::shell_host::dispatchRootViewOpens();
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		AudioEngine::audioSampleTimer = base_samples_ + at_ms * kSamplesPerMs;
		auto& root = sessionRootForTest();
		if (session_is_root()) {
			(void)root.timerCallback();
		}
		// The loads the tick's input asked for run after it, as the app loop runs them; a tick then takes what landed.
		if (loads_.at(at_ms) && session_is_root()) {
			(void)root.timerCallback();
		}
		// A popup the shell put up is recorded, as legacy's side records its popups, and taken down before the frame is
		// read: legacy's side draws none.
		bool took = false;
		deluge::ui::shell::SceneStack& stack = deluge::gui::ui::shellRuntime().shell().stack();
		while (stack.depth() > 1 && stack.top().kind() == deluge::ui::shell::SceneKind::Popup) {
			popups_.shown(static_cast<const deluge::ui::shell::PopupScene&>(stack.top()).text());
			stack.pop(deluge::ui::shell::SceneKind::Popup);
			took = true;
		}
		if (took && session_is_root()) {
			(void)root.timerCallback();
		}
		diff::Frame out;
		deluge::hid::display::OLED::clearMainImage();
		deluge::gui::ui::shellRuntime().copyOled(deluge::hid::display::OLED::main); // the shell's frame
		out.oled = page_major_to_pbm(deluge::hid::display::OLED::main.bytes().data(), 128, 48);
		std::memset(PadLEDs::image, 0, sizeof(PadLEDs::image));
		uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		(void)root.renderMainPads(0xFFFFFFFFu, PadLEDs::image, occupancy, true);
		(void)root.renderSidebar(0xFFFFFFFFu, PadLEDs::image, occupancy);
		PadLEDs::skipGreyoutFade();
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
				const RGB c =
				    PadLEDs::prepareColour(static_cast<int32_t>(x), static_cast<int32_t>(y), PadLEDs::image[y][x]);
				out.pads[y][x] = {c.r, c.g, c.b};
			}
		}
		if (stack.depth() > 1 || getCurrentUI() != &root) {
			out.oled = kUiOverView;
			out.pads = {};
		}
		if (!session_is_root()) {
			out.oled = kOtherRoot;
			out.pads = {};
		}
		g_digest_shell_blinks = true;
		out.model = model_digest();
		g_digest_shell_blinks = false;
		out.popups = diff::popups_text(popups_.events());
		popups_.clear();
		return out;
	}

private:
	LoadSettler loads_;
	static constexpr uint32_t kSamplesPerMs = 44;
	void (*enter_view_)();
	deluge::ui::scenes::spec::PopupCapture& popups_;
	uint32_t idle_ms_;
	uint32_t saved_samples_ = AudioEngine::audioSampleTimer;
	uint32_t base_samples_ = 0;
};

} // namespace deluge::ui::test::session
