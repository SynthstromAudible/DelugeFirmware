#pragma once
/// @file
/// @brief The performance view's differential rig: a song with the view over it, legacy's side of the differential
///        driver, and the model digest both sides are compared on.
///
/// The digest reads the song's sixteen FX params through the song itself (their knob positions at the play position)
/// and the undo log's depth, never through either side, so it stays valid when the legacy view is gone.

#include "support/differential/differential.h"
#include "support/mocks/fake_surfaces.h"
#include "support/popup_capture.h"
#include "support/real_services.h"
#include "support/song_fixture.h"

#include "base/notify/notice_queue.h"
#include "gui/ui/shell_host/host_ports.h"
#include "ui/scenes/performance/performance_scene.h"
#include "ui/scenes/registry.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/notices.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/metrics.h"

#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/performance_root.h"
#include "gui/views/performance_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "host/chains/params.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/consequence/consequence_performance_view_press.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "modulation/params/param_collection.h"
#include "processing/engines/audio_engine.h"
#include "project/owner_plugin.h"
#include "ui/scenes/profile.h"
#include "ui/shell/profile.h"
#include "unit/ui/gfx/support/pbm.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <format>
#include <memory>
#include <string>
#include <utility>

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
extern int32_t numUIsOpen;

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
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* stack = currentSong->setupModelStackWithSongAsTimelineCounter(memory);
	ModelStackWithAutoParam* param = currentSong->getModelStackWithParam(
	    stack, project::ParamTarget{.space = project::ParamSpace::ENGINE, .id = id});
	if (param == nullptr || param->autoParam == nullptr) {
		return std::nullopt;
	}
	const int32_t value = param->autoParam->getValuePossiblyAtPos(view.modPos(), param);
	return param->paramCollection->paramValueToKnobPos(value, param);
}

/// @brief Whether @p a holds only legacy's column-press records: a step the scene never makes, since it files no press
///        record; legacy makes one for a press that leaves its param's value where it was. Told by
///        the record's size, the only thing the type exposes without RTTI.
inline bool press_records_only(const Action& a) {
	if (a.firstConsequence == nullptr) {
		return false;
	}
	for (const Consequence* c = a.firstConsequence; c != nullptr; c = c->next) {
		if (c->memory_bytes() != sizeof(ConsequencePerformanceViewPress)) {
			return false;
		}
	}
	return true;
}

/// @brief How many steps the undo log holds, leaving out those holding only legacy's column-press records.
inline int32_t undo_steps() {
	int32_t n = 0;
	for (const Action* a = actionLogger.firstAction[BEFORE]; a != nullptr; a = a->nextAction) {
		n += press_records_only(*a) ? 0 : 1;
	}
	return n;
}

/// @brief The digest both sides are compared on: each FX param's knob position, then the undo depth.
inline std::string model_digest() {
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
		view.releaseActiveModControllable();
		nullifyUIs();
		actionLogger.deleteAllLogs();
		deluge::ui::scenes::spec::make_current(saved_song);
	}
	/// @brief A fresh synth song, current, with the view as its root and an empty undo log.
	void reseed() {
		actionLogger.deleteAllLogs();
		f = deluge::ui::scenes::spec::make_synth_song();
		deluge::ui::scenes::spec::make_current(f.song);
		f.song->persistentView.affectEntire = true;
		setRootUILowLevel(&performanceView);
		view.setActiveModControllableTimelineCounter(f.song, false);
	}
};

/// @brief Seconds pass between visits on the device, so whatever an earlier case armed has expired by the next.
inline constexpr uint32_t kGapBetweenCasesMs = 10'000;

/// @brief Legacy's `PerformanceView`, driven through its own hooks with legacy's held-button state set first.
class LegacySide final : public diff::Side {
public:
	/// @param enter_view Runs the view's entry for a case: its default layout, its modes off, its pads released.
	LegacySide(void (*enter_view)(), deluge::ui::scenes::spec::PopupCapture& popups)
	    : enter_view_(enter_view), popups_(popups) {}

	void enter() override {
		for (uint8_t b = 1; b < static_cast<uint8_t>(ButtonId::Count); ++b) {
			legacy_hold(static_cast<ButtonId>(b), false);
		}
		for (auto& column : matrixDriver.padStates) {
			std::ranges::fill(column, false);
		}
		currentUIMode = UI_MODE_NONE;
		enter_view_();
		// The view draws its OLED on events (a press draws the FX display there directly), and its whole screen when
		// it opens: the entry draws it once, as `opened` does, and each frame reads what the last event left.
		deluge::hid::display::OLED::clearMainImage();
		performanceView.renderOLED(deluge::hid::display::OLED::main);
		popups_.clear();
		base_samples_ = AudioEngine::audioSampleTimer + kGapBetweenCasesMs * kSamplesPerMs;
		AudioEngine::audioSampleTimer = base_samples_;
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		AudioEngine::audioSampleTimer = base_samples_ + at_ms * kSamplesPerMs;
		const int32_t before = numUIsOpen;
		feed_hooks(s);
		// A step that opens or closes a UI (the editing modes open the view over itself) is followed on the device by
		// the render loop's redraw of the screen (`renderUIsForOled`), which nothing runs here: it runs now.
		if (numUIsOpen != before && getCurrentUI() == &performanceView) {
			deluge::hid::display::OLED::clearMainImage();
			performanceView.renderOLED(deluge::hid::display::OLED::main);
		}
	}

	void feed_hooks(const diff::Step& s) {
		switch (s.kind) {
		case diff::Step::Kind::Button:
			legacy_hold(s.button, s.down);
			(void)performanceView.buttonAction(legacy_button(s.button), s.down);
			break;
		case diff::Step::Kind::Pad:
			matrixDriver.padStates[s.x][s.y] = s.down;
			(void)performanceView.padAction(s.x, s.y, s.down ? 64 : 0);
			break;
		case diff::Step::Kind::Encoder:
			if (s.encoder == widgets::core::EncoderRole::Select) {
				performanceView.selectEncoderAction(s.detents);
			}
			else if (s.encoder == widgets::core::EncoderRole::Horizontal) {
				(void)performanceView.horizontalEncoderAction(s.detents);
			}
			else if (s.encoder == widgets::core::EncoderRole::Vertical) {
				(void)performanceView.verticalEncoderAction(s.detents);
			}
			break;
		}
	}

	[[nodiscard]] diff::Frame frame(uint32_t /*at_ms*/) override {
		diff::Frame out;
		out.oled = page_major_to_pbm(deluge::hid::display::OLED::main.bytes().data(), 128, 48);
		std::memset(PadLEDs::image, 0, sizeof(PadLEDs::image));
		// The view draws nothing without an occupancy mask to fill.
		uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		(void)performanceView.renderMainPads(0xFFFFFFFFu, PadLEDs::image, occupancy, true);
		(void)performanceView.renderSidebar(0xFFFFFFFFu, PadLEDs::image, occupancy);
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
				const RGB c =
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
	void (*enter_view_)();
	deluge::ui::scenes::spec::PopupCapture& popups_;
	uint32_t base_samples_ = 0;
};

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

/// @brief `PerformanceScene` hosted as legacy's root view (`performanceSceneView`, `gui/views/performance_root.h`) on
/// the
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
		deluge::gui::ui::shellRuntime().setRootHost(nullptr);
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		deluge::ui::scenes::performance::performance_scene().set_ports(&deluge::gui::shell_host::host_ports());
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
		currentUIMode = UI_MODE_NONE;
		nullifyUIs();
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		reseed_();
		deluge::gui::ui::wireShellGuestServices();
		ports_ = deluge::gui::shell_host::host_ports();
		ports_.performance_layouts = &layouts_;
		auto& scene = deluge::ui::scenes::performance::performance_scene();
		scene.set_ports(&ports_);
		scene.reset();
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
		base_samples_ = AudioEngine::audioSampleTimer + kGapBetweenCasesMs * kSamplesPerMs;
		AudioEngine::audioSampleTimer = base_samples_;
		setRootUILowLevel(&performanceSceneView);
		(void)performanceSceneView.opened();
		(void)performanceSceneView.timerCallback();
		popups_.clear();
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		AudioEngine::audioSampleTimer = base_samples_ + at_ms * kSamplesPerMs;
		switch (s.kind) {
		case diff::Step::Kind::Button:
			legacy_hold(s.button, s.down);
			(void)performanceSceneView.buttonAction(legacy_button(s.button), s.down);
			break;
		case diff::Step::Kind::Pad:
			matrixDriver.padStates[s.x][s.y] = s.down;
			(void)performanceSceneView.padAction(s.x, s.y, s.down ? 64 : 0);
			break;
		case diff::Step::Kind::Encoder:
			if (s.encoder == widgets::core::EncoderRole::Select) {
				performanceSceneView.selectEncoderAction(s.detents);
			}
			else if (s.encoder == widgets::core::EncoderRole::Horizontal) {
				(void)performanceSceneView.horizontalEncoderAction(s.detents);
			}
			else if (s.encoder == widgets::core::EncoderRole::Vertical) {
				(void)performanceSceneView.verticalEncoderAction(s.detents);
			}
			break;
		}
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		AudioEngine::audioSampleTimer = base_samples_ + at_ms * kSamplesPerMs;
		// The guest's timer: the shell draws and sends its frame.
		(void)performanceSceneView.timerCallback();
		// A popup the shell put up is recorded, as legacy's side records its popups, and taken down before the frame is
		// read: legacy's side draws none.
		bool took = false;
		deluge::ui::shell::SceneStack& stack = deluge::gui::ui::shellRuntime().shell().stack();
		while (stack.depth() > 1 && stack.top().kind() == deluge::ui::shell::SceneKind::Popup) {
			popups_.shown(static_cast<const deluge::ui::shell::PopupScene&>(stack.top()).text());
			stack.pop(deluge::ui::shell::SceneKind::Popup);
			took = true;
		}
		if (took) {
			(void)performanceSceneView.timerCallback();
		}
		diff::Frame out;
		deluge::hid::display::OLED::clearMainImage();
		performanceSceneView.renderOLED(deluge::hid::display::OLED::main);
		out.oled = page_major_to_pbm(deluge::hid::display::OLED::main.bytes().data(), 128, 48);
		std::memset(PadLEDs::image, 0, sizeof(PadLEDs::image));
		uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		(void)performanceSceneView.renderMainPads(0xFFFFFFFFu, PadLEDs::image, occupancy, true);
		(void)performanceSceneView.renderSidebar(0xFFFFFFFFu, PadLEDs::image, occupancy);
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
				const RGB c =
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
		ports_ = deluge::gui::shell_host::host_ports();
		ports_.performance_layouts = &layouts_;
		deluge::ui::scenes::performance::performance_scene().set_ports(&ports_);
	}
	~SceneSide() override {
		shell_.set_services({});
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
		deluge::ui::scenes::performance::performance_scene().set_ports(nullptr);
		deluge::ui::scenes::performance::performance_scene().set_global_controls(nullptr);
	}
	SceneSide(const SceneSide&) = delete;
	SceneSide& operator=(const SceneSide&) = delete;

	void enter() override {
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
		services_->installer()(shell_);
		deluge::ui::scenes::performance::performance_scene().set_global_controls(&*services_->controls);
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
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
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
