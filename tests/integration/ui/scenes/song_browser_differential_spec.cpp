/// @file
/// @brief The song load and save browsers against legacy's own.
///
/// Legacy's side is frozen (`tests/golden/ui/song_browser_oracle/`): each case opens the legacy browser over the
/// session view on `tests/fixtures/card-song-browsers.card`, plays its steps, and records the OLED page, the pads, the
/// popups and the browser's digest (`support/song_browser_answers.h`) after each. The browsers' hand-offs run through
/// recording seams (`gui/ui/load/song_browser_seams.h`), so a case loads no song, writes no file and reads no preview.
/// The freezer writes the files only when `SONG_BROWSER_ORACLE_OUT` names a directory.
///
/// UI timers never fire in this harness, so the side drives what they would: the scroll animations run to their end
/// after every step, and a case that holds a button calls the browser's timer once, as the long-press timer would.

#include "support/board_buttons.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/fake_song_ports.h"
#include "support/mocks/fake_surfaces.h"
#include "support/popup_capture.h"
#include "support/song_browser_answers.h"
#include "support/song_fixture.h"

#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "fakes.h"
#include "gui/context_menu/delete_file.h"
#include "gui/context_menu/overwrite_file.h"
#include "gui/context_menu/save_song_or_instrument.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/browser/browser.h"
#include "gui/ui/load/load_song_ui.h"
#include "gui/ui/load/song_browser_seams.h"
#include "gui/ui/save/save_song_ui.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/ui.h"
#include "gui/views/session_view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/song/song.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/save/save_scene.h"
#include "ui/scenes/song_load/song_load_scene.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/led_frame.h"
#include "unit/ui/gfx/support/pbm.h"

#include "cppspec.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "support/spec_main.h"

namespace {

namespace diff = deluge::ui::test::differential;
namespace seams = deluge::gui::load::seams;
using deluge::ui::scenes::spec::PopupCapture;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief Which browser a case opens.
enum class Opens : uint8_t { Load, Save };

/// @brief One case: its steps, the browser, and what the recording seams answer.
struct CaseSpec {
	diff::Case c;
	Opens opens;
	std::optional<Error> stage_failure;   ///< what beginning a load answers
	std::optional<Error> preview_failure; ///< what a preview read answers
	std::vector<seams::SongSaveAnswer> saves{
	    seams::SongSaveAnswer::Saved}; ///< each save's answer, in order; the last repeats
	size_t hold_after = 0;             ///< after this many steps the long-press timer fires once; 0 for never
};

// --- the recording seams --------------------------------------------------------------------------

std::string g_calls;
const CaseSpec* g_case = nullptr;
size_t g_saves = 0;

void log_call(std::string_view call) {
	if (!g_calls.empty()) {
		g_calls += ' ';
	}
	g_calls += call;
}

constexpr seams::SongBrowserCalls kRecording{
    .begin_load =
        [](std::string_view path) {
	        log_call(std::format("begin_load({})", path));
	        return g_case->stage_failure;
        },
    .save_song =
        [](std::string_view path, bool may_overwrite, bool collect) {
	        log_call(
	            std::format("save({},{},{})", path, may_overwrite ? "overwrite" : "new", collect ? "collect" : "-"));
	        const auto& answers = g_case->saves;
	        const seams::SongSaveAnswer answer = answers[std::min(g_saves, answers.size() - 1)];
	        ++g_saves;
	        return answer;
        },
    .preview =
        [](std::string_view path) {
	        log_call(std::format("preview({})", path));
	        return g_case->preview_failure;
        },
};

// --- legacy's side --------------------------------------------------------------------------------

struct LedName {
	IndicatorLED led;
	std::string_view name;
};
constexpr std::array kLeds{
    LedName{IndicatorLED::LOAD, "LOAD"},
    LedName{IndicatorLED::SAVE, "SAVE"},
    LedName{IndicatorLED::BACK, "BACK"},
    LedName{IndicatorLED::KEYBOARD, "KEYBOARD"},
    LedName{IndicatorLED::SYNTH, "SYNTH"},
    LedName{IndicatorLED::KIT, "KIT"},
    LedName{IndicatorLED::MIDI, "MIDI"},
    LedName{IndicatorLED::CV, "CV"},
    LedName{IndicatorLED::CROSS_SCREEN_EDIT, "CROSS_SCREEN_EDIT"},
};

std::string legacy_leds() {
	std::string out;
	for (const LedName& l : kLeds) {
		const bool blinking = indicator_leds::getLedBlinkerIndex(l.led) != 255;
		const bool on = indicator_leds::ledStates[static_cast<uint8_t>(l.led)];
		if (!out.empty()) {
			out += ' ';
		}
		out += std::format("{}={}", l.name, blinking ? "blink" : (on ? "on" : "off"));
	}
	return out;
}

/// @brief Legacy's full greyout (`PadLEDs::doGreyoutInstantly`'s 1 x 6500000), the shell's `kGreyoutAmountFull`.
constexpr int32_t kGreyoutFull = 6500000;

/// @brief The browser state a digest reads that `Browser` keeps to itself.
struct Peek : Browser {
	[[nodiscard]] static int32_t selected() { return fileIndexSelected; }
};

/// @return Which screen is up, as the digest names it.
std::string_view top_name() {
	UI* const ui = getCurrentUI();
	if (ui == &loadSongUI) {
		return "load";
	}
	if (ui == &saveSongUI) {
		return "save";
	}
	if (ui == &deluge::gui::context_menu::overwriteFile) {
		return "overwrite";
	}
	if (ui == &deluge::gui::context_menu::saveSongOrInstrument) {
		return "options";
	}
	if (ui == &deluge::gui::context_menu::deleteFile) {
		return "delete";
	}
	return "none";
}

deluge::hid::Button legacy_button(ButtonId b) {
	using namespace deluge::hid::button;
	switch (b) {
	case ButtonId::Back:
		return BACK;
	case ButtonId::SelectEnc:
		return SELECT_ENC;
	case ButtonId::Load:
		return LOAD;
	case ButtonId::Save:
		return SAVE;
	case ButtonId::Shift:
		return SHIFT;
	case ButtonId::Keyboard:
		return KEYBOARD;
	default:
		return BACK;
	}
}

/// @brief The legacy browser, opened over the session view as `View::buttonAction`'s LOAD and SAVE open it.
class LegacySide final : public diff::Side {
public:
	explicit LegacySide(const CaseSpec& spec) : spec_(spec) {}
	~LegacySide() override {
		seams::set_song_browser_calls({});
		nullifyUIs();
		currentUIMode = UI_MODE_NONE;
	}
	LegacySide(const LegacySide&) = delete;
	LegacySide& operator=(const LegacySide&) = delete;

	void enter() override {
		g_calls.clear();
		g_case = &spec_;
		g_saves = 0;
		steps_ = 0;
		seams::set_song_browser_calls(kRecording);
		nullifyUIs();
		currentUIMode = UI_MODE_NONE;
		setRootUILowLevel(&sessionView);
		for (const LedName& l : kLeds) {
			indicator_leds::stopLedBlinking(l.led);
			indicator_leds::setLedState(l.led, false);
		}
		currentSong->setSongFullPath("SONGS/SONG001.XML");
		(void)openUI(spec_.opens == Opens::Load ? static_cast<UI*>(&loadSongUI) : static_cast<UI*>(&saveSongUI));
		settle();
	}

	void feed(const diff::Step& s, uint32_t /*at_ms*/) override {
		++steps_;
		switch (s.kind) {
		case diff::Step::Kind::Button:
			(void)Buttons::buttonAction(legacy_button(s.button), s.down);
			break;
		case diff::Step::Kind::Pad:
			(void)getCurrentUI()->padAction(s.x, s.y, s.down ? 64 : 0);
			break;
		case diff::Step::Kind::Encoder:
			if (s.encoder == EncoderRole::Select) {
				getCurrentUI()->selectEncoderAction(static_cast<int8_t>(s.detents));
			}
			else if (s.encoder == EncoderRole::Horizontal) {
				(void)getCurrentUI()->horizontalEncoderAction(s.detents);
			}
			else if (s.encoder == EncoderRole::Vertical) {
				(void)getCurrentUI()->verticalEncoderAction(s.detents);
			}
			break;
		}
		if (spec_.hold_after != 0 && steps_ == spec_.hold_after) {
			(void)getCurrentUI()->timerCallback();
		}
		settle();
	}

	[[nodiscard]] diff::Frame frame(uint32_t /*at_ms*/) override {
		diff::Frame f;
		const std::string_view top = top_name();
		if (top != "none") {
			deluge::hid::display::OLED::main.clear();
			// As the device composes the panel: a UI that shows the one beneath (a context menu) draws over it.
			if (getCurrentUI()->oledShowsUIUnderneath && getUIUpOneLevel() != nullptr) {
				getUIUpOneLevel()->renderOLED(deluge::hid::display::OLED::main);
			}
			getCurrentUI()->renderOLED(deluge::hid::display::OLED::main);
			const auto& canvas = deluge::hid::display::OLED::main;
			f.oled = page_major_to_pbm(canvas.bytes().data(), OLED_MAIN_WIDTH_PIXELS, OLED_MAIN_HEIGHT_PIXELS);
			// The pads as they are sent (`PadLEDs::prepareColour`): the greyout the UIs ask for, at its full amount,
			// over the image. Legacy fades it in on a timer, and no UI timer fires here.
			const auto [cols, rows] = getUIGreyoutColsAndRows();
			for (size_t y = 0; y < f.pads.size(); ++y) {
				for (size_t x = 0; x < f.pads[y].size(); ++x) {
					RGB c = PadLEDs::image[y][x];
					const bool greyed = ((rows >> y) & 1U) != 0 || ((cols >> (f.pads[y].size() - 1 - x)) & 1U) != 0;
					if (greyed) {
						c = c.greyOut(kGreyoutFull);
					}
					f.pads[y][x] = {.r = c.r, .g = c.g, .b = c.b};
				}
			}
		}
		f.model = deluge::ui::scenes::spec::browser_digest(top, g_calls, legacy_leds(), Browser::currentDir,
		                                                   QwertyUI::enteredText, Peek::selected());
		g_calls.clear();
		f.popups = diff::popups_text(popups_.events());
		popups_.clear();
		return f;
	}

private:
	/// @brief Run what the timers and the graphics routine would, until the browser is idle: the listing's ticks, the
	///        preview the move waits for, and the scroll animations, to their end.
	static void settle() {
		for (int32_t i = 0; i < 20000; ++i) {
			const bool scrolling =
			    currentUIMode == UI_MODE_VERTICAL_SCROLL || currentUIMode == UI_MODE_HORIZONTAL_SCROLL;
			const bool waiting = currentUIMode == UI_MODE_WAITING_FOR_NEXT_FILE_TO_LOAD;
			if (!Browser::isListingInProgress() && !scrolling && !waiting) {
				break;
			}
			getCurrentUI()->graphicsRoutine();
			if (currentUIMode == UI_MODE_HORIZONTAL_SCROLL) {
				PadLEDs::horizontal::renderScroll(); // the step the pads' own timer makes
			}
			else if (scrolling) {
				(void)getCurrentUI()->timerCallback();
			}
		}
	}

	const CaseSpec& spec_;
	PopupCapture popups_;
	size_t steps_ = 0;
};

// --- the scene's side ---------------------------------------------------------------------------

namespace bind = deluge::ui::scenes::bind;
namespace cm = deluge::ui::scenes::context_menu;
namespace sv = deluge::ui::scenes::save;
namespace sl = deluge::ui::scenes::song_load;

/// @brief The LEDs the digest lists, as the scenes set them: each up scene's own over the one beneath.
std::string scene_leds(bool menu_up) {
	deluge::ui::widgets::core::LedFrame frame;
	sv::save_scene().leds(frame);
	if (menu_up) {
		cm::context_menu_scene().leds(frame);
	}
	static constexpr std::array kIds{ButtonId::Load,     ButtonId::Save,  ButtonId::Back,
	                                 ButtonId::Keyboard, ButtonId::Synth, ButtonId::Kit,
	                                 ButtonId::Midi,     ButtonId::Cv,    ButtonId::CrossScreen};
	std::string out;
	for (size_t i = 0; i < kLeds.size(); i++) {
		std::string_view state = "off";
		for (const auto& [id, led] : frame.entries()) {
			if (id != static_cast<deluge::ui::widgets::core::LedId>(kIds[i])) {
				continue;
			}
			using Kind = deluge::ui::widgets::core::LedState::Kind;
			state = led.kind == Kind::On ? "on" : (led.kind == Kind::Off ? "off" : "blink");
		}
		if (!out.empty()) {
			out += ' ';
		}
		out += std::format("{}={}", kLeds[i].name, state);
	}
	return out;
}

constexpr std::string_view kAllOff =
    "LOAD=off SAVE=off BACK=off KEYBOARD=off SYNTH=off KIT=off MIDI=off CV=off CROSS_SCREEN_EDIT=off";

/// @brief The save scene on a shell over the fake surfaces, over the card's real catalogue, with a saver that answers
///        what the case's seam answered.
class SaveSceneSide final : public diff::Side {
public:
	explicit SaveSceneSide(const CaseSpec& spec) : spec_(spec) {}
	~SaveSceneSide() override {
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
	}
	SaveSceneSide(const SaveSceneSide&) = delete;
	SaveSceneSide& operator=(const SaveSceneSide&) = delete;

	void enter() override {
		steps_ = 0;
		saves_ = 0;
		offset_ms_ = 0;
		for (const seams::SongSaveAnswer a : spec_.saves) {
			save_.answers.push_back(a == seams::SongSaveAnswer::Saved
			                            ? bind::SaveOutcome{.result = bind::SaveResult::Saved}
			                        : a == seams::SongSaveAnswer::Exists
			                            ? bind::SaveOutcome{.result = bind::SaveResult::Exists}
			                            : bind::SaveOutcome{.result = bind::SaveResult::Failed,
			                                                .error = static_cast<int16_t>(Error::WRITE_FAIL)});
		}
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.catalogue = &deluge::gui::shell_host::catalogue();
		ctx.ports.song_save = &save_;
		ctx.ports.card_actions = &cards_;
		sv::save_scene().open(ctx);
		shell_.init(deluge::ui::shell::SceneId{sv::kSaveSceneKind, std::to_underlying(sv::SaveTarget::Song)});
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		++steps_;
		const uint32_t now = at_ms + offset_ms_;
		switch (s.kind) {
		case diff::Step::Kind::Button: {
			const auto [x, y] = deluge::ui::scenes::spec::board_xy(s.button);
			shell_.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(s.down ? 255 : 0)},
			                      now);
			break;
		}
		case diff::Step::Kind::Pad:
			shell_.on_board_event(DelugeInputEvent{DELUGE_EVENT_PAD, s.x, s.y, static_cast<int16_t>(s.down ? 64 : 0)},
			                      now);
			break;
		case diff::Step::Kind::Encoder: {
			const uint8_t index = s.encoder == EncoderRole::Select ? 3 : (s.encoder == EncoderRole::Horizontal ? 1 : 0);
			shell_.on_board_event(DelugeInputEvent{DELUGE_EVENT_ENCODER, index, 0, static_cast<int16_t>(s.detents * 2)},
			                      now);
			break;
		}
		}
		shell_.tick(now);
		land_save();
		drain_notices();
		if (spec_.hold_after != 0 && steps_ == spec_.hold_after) {
			// The case holds the button past the long press, as the freezer fired legacy's timer.
			offset_ms_ += sv::SaveScene::kLongPressMs + 1;
			shell_.tick(at_ms + offset_ms_);
		}
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		shell_.tick(at_ms + offset_ms_);
		land_save();
		drain_notices();
		shell_.tick(at_ms + offset_ms_);
		diff::Frame f;
		const std::string_view top = top_name();
		if (top != "none") {
			f.oled = fake_.pbm(0);
			const deluge::ui::gfx::grid::PadGrid& g = fake_.grid().grid();
			for (size_t y = 0; y < diff::Mask::kRows; ++y) {
				for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
					const auto c = g.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
					f.pads[y][x] = {c.r, c.g, c.b};
				}
			}
		}
		const sv::SaveScene& scene = sv::save_scene();
		// Closed, the view beneath sets its own LEDs, which the frozen legacy frames read as all off.
		const std::string leds = top == "none" ? std::string{kAllOff} : scene_leds(top != "save");
		f.model = deluge::ui::scenes::spec::browser_digest(top, calls_, leds, scene.current_dir(), scene.entered_text(),
		                                                   scene.file_index());
		calls_.clear();
		f.popups = diff::popups_text(popups_.events());
		popups_.clear();
		return f;
	}

private:
	/// @brief Take the notices before the shell shows them: popups are compared on their own (`PopupCapture`), and a
	///        frame's panel leaves them out.
	static void drain_notices() {
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
	}

	/// @brief Record a save the scene started, and answer it as the case's seam did.
	void land_save() {
		if (!save_.pending.has_value()) {
			return;
		}
		const bind::SaveRequest& r = save_.requests.back();
		if (!calls_.empty()) {
			calls_ += ' ';
		}
		calls_ += std::format("save({}/{}.json,{},{})", r.dir, r.name, r.may_overwrite ? "overwrite" : "new",
		                      r.collect_media ? "collect" : "-");
		if (save_.pending->result == bind::SaveResult::Failed) {
			deluge::base::notify::notice_error_code(static_cast<int16_t>(Error::WRITE_FAIL));
		}
		save_.land();
		++saves_;
	}

	[[nodiscard]] std::string_view top_name() {
		if (shell_.stack().depth() == 0) {
			return "none";
		}
		const deluge::ui::shell::Scene& top = shell_.stack().input_top();
		if (top.kind() == sv::kSaveSceneKind) {
			return "save";
		}
		if (top.kind() == cm::kContextMenuSceneKind) {
			switch (cm::context_menu_scene().descriptor_id()) {
			case cm::DescriptorId::OverwriteFile:
				return "overwrite";
			case cm::DescriptorId::SaveOptions:
				return "options";
			case cm::DescriptorId::DeleteFile:
				return "delete";
			default:
				return "menu";
			}
		}
		return "other";
	}

	const CaseSpec& spec_;
	deluge::ui::scenes::spec::FakeSongSave save_;
	deluge::ui::scenes::bind::test::RecordingCardActions cards_;
	deluge::ui::shell::SceneRegistry reg_ = deluge::ui::scenes::scene_registry();
	uitest::FakeSurfaceSet fake_{deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()};
	deluge::ui::shell::Shell shell_{fake_, deluge::ui::scenes::deluge_profile(), reg_, deluge::ui::shell::Services{},
	                                deluge::ui::shell::ShellConfig{}};
	PopupCapture popups_;
	std::string calls_;
	size_t steps_ = 0;
	size_t saves_ = 0;
	uint32_t offset_ms_ = 0;
};

/// @brief The song browser on a shell over the fake surfaces, over the card's real catalogue, with a loader and a
///        preview reader that answer what the case's seams answered. Each step is followed by the slides' time, as the
///        freezer ran legacy's scrolls to their end.
class LoadSceneSide final : public diff::Side {
public:
	explicit LoadSceneSide(const CaseSpec& spec) : spec_(spec) {}
	~LoadSceneSide() override {
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
	}
	LoadSceneSide(const LoadSceneSide&) = delete;
	LoadSceneSide& operator=(const LoadSceneSide&) = delete;

	void enter() override {
		offset_ms_ = 0;
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.catalogue = &deluge::gui::shell_host::catalogue();
		ctx.ports.song_load = &load_;
		ctx.ports.song_preview = &preview_;
		ctx.ports.song_save = &song_;
		sl::song_load_scene().open(ctx);
		shell_.init(deluge::ui::shell::SceneId{sl::kSongLoadSceneKind, 0});
		settle(diff::kFirstFrameMs);
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		const uint32_t now = at_ms + offset_ms_;
		switch (s.kind) {
		case diff::Step::Kind::Button: {
			const auto [x, y] = deluge::ui::scenes::spec::board_xy(s.button);
			shell_.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(s.down ? 255 : 0)},
			                      now);
			break;
		}
		case diff::Step::Kind::Pad:
			shell_.on_board_event(DelugeInputEvent{DELUGE_EVENT_PAD, s.x, s.y, static_cast<int16_t>(s.down ? 64 : 0)},
			                      now);
			break;
		case diff::Step::Kind::Encoder: {
			const uint8_t index = s.encoder == EncoderRole::Select ? 3 : (s.encoder == EncoderRole::Horizontal ? 1 : 0);
			shell_.on_board_event(DelugeInputEvent{DELUGE_EVENT_ENCODER, index, 0, static_cast<int16_t>(s.detents * 2)},
			                      now);
			break;
		}
		}
		settle(at_ms);
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		answer();
		drain_notices();
		shell_.tick(at_ms + offset_ms_);
		diff::Frame f;
		const bool open = shell_.stack().depth() > 0 && shell_.stack().input_top().kind() == sl::kSongLoadSceneKind
		                  && sl::song_load_scene().is_open();
		if (open) {
			f.oled = fake_.pbm(0);
			const deluge::ui::gfx::grid::PadGrid& g = fake_.grid().grid();
			for (size_t y = 0; y < diff::Mask::kRows; ++y) {
				for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
					const auto c = g.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
					f.pads[y][x] = {c.r, c.g, c.b};
				}
			}
		}
		const sl::SongLoadScene& scene = sl::song_load_scene();
		f.model = deluge::ui::scenes::spec::browser_digest(
		    open ? "load" : "none", calls_, open ? load_leds() : std::string{kAllOff}, scene.current_dir(),
		    scene.entered_text(), scene.file_index());
		calls_.clear();
		f.popups = diff::popups_text(popups_.events());
		popups_.clear();
		return f;
	}

private:
	/// @brief Run the slides' time after a step, a tick at a time, answering what the scene asks on the way.
	void settle(uint32_t at_ms) {
		for (uint32_t t = 0; t <= kSettleMs; t += 10) {
			answer();
			drain_notices();
			shell_.tick(at_ms + offset_ms_ + t);
		}
		offset_ms_ += kSettleMs;
	}

	/// @brief Record what the scene asked of the loader and the preview reader, and answer as the case's seams did.
	void answer() {
		for (; begun_ < load_.begun.size(); ++begun_) {
			log(std::format("begin_load({})", load_.begun[begun_]));
			if (spec_.stage_failure.has_value()) {
				deluge::base::notify::notice_error_code(static_cast<int16_t>(*spec_.stage_failure));
				load_.now = bind::LoadState::Idle;
			}
		}
		for (; previewed_ < preview_.requested.size(); ++previewed_) {
			const std::string& path = preview_.requested[previewed_];
			if (path.empty() || previewed_ + 1 < preview_.requested.size()) {
				continue; // a cancel, or a request the next one replaced before it was read
			}
			log(std::format("preview({})", path));
			if (spec_.preview_failure.has_value()) {
				deluge::base::notify::notice_error_code(static_cast<int16_t>(*spec_.preview_failure));
				preview_.answer = std::unexpected(static_cast<int16_t>(*spec_.preview_failure));
			}
			else {
				preview_.answer = bind::PreviewPads{};
			}
		}
	}

	void log(const std::string& call) {
		if (!calls_.empty()) {
			calls_ += ' ';
		}
		calls_ += call;
	}

	static void drain_notices() {
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
	}

	std::string load_leds() {
		deluge::ui::widgets::core::LedFrame frame;
		sl::song_load_scene().leds(frame);
		static constexpr std::array kIds{ButtonId::Load,     ButtonId::Save,  ButtonId::Back,
		                                 ButtonId::Keyboard, ButtonId::Synth, ButtonId::Kit,
		                                 ButtonId::Midi,     ButtonId::Cv,    ButtonId::CrossScreen};
		std::string out;
		for (size_t i = 0; i < kLeds.size(); i++) {
			std::string_view state = "off";
			for (const auto& [id, led] : frame.entries()) {
				if (id != static_cast<deluge::ui::widgets::core::LedId>(kIds[i])) {
					continue;
				}
				using Kind = deluge::ui::widgets::core::LedState::Kind;
				state = led.kind == Kind::On ? "on" : (led.kind == Kind::Off ? "off" : "blink");
			}
			if (!out.empty()) {
				out += ' ';
			}
			out += std::format("{}={}", kLeds[i].name, state);
		}
		return out;
	}

	static constexpr uint32_t kSettleMs = 400;

	const CaseSpec& spec_;
	deluge::ui::scenes::spec::FakeSongLoad load_;
	deluge::ui::scenes::spec::FakeSongPreview preview_;
	deluge::ui::scenes::spec::FakeSongSave song_;
	deluge::ui::shell::SceneRegistry reg_ = deluge::ui::scenes::scene_registry();
	uitest::FakeSurfaceSet fake_{deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()};
	deluge::ui::shell::Shell shell_{fake_, deluge::ui::scenes::deluge_profile(), reg_, deluge::ui::shell::Services{},
	                                deluge::ui::shell::ShellConfig{}};
	PopupCapture popups_;
	std::string calls_;
	size_t begun_ = 0;
	size_t previewed_ = 0;
	uint32_t offset_ms_ = 0;
};

// --- the cases ------------------------------------------------------------------------------------

void click(std::vector<diff::Step>& steps, ButtonId b) {
	steps.push_back(diff::Step::press(b, true));
	steps.push_back(diff::Step::press(b, false));
}

void tap(std::vector<diff::Step>& steps, uint8_t x, uint8_t y) {
	steps.push_back(diff::Step::pad(x, y, true));
	steps.push_back(diff::Step::pad(x, y, false));
}

void turn(std::vector<diff::Step>& steps, EncoderRole role, int32_t detents) {
	steps.push_back(diff::Step::turn(role, detents));
}

/// @brief SHIFT held through a select turn each way: the slot-number edit.
void steps_shift_turn(std::vector<diff::Step>& s) {
	s.push_back(diff::Step::press(ButtonId::Shift, true));
	turn(s, EncoderRole::Select, 1);
	turn(s, EncoderRole::Select, -1);
	s.push_back(diff::Step::press(ButtonId::Shift, false));
}

/// @return Every case, in the order the files are written.
const std::vector<CaseSpec>& cases() {
	static const std::vector<CaseSpec> all = [] {
		std::vector<CaseSpec> v;
		const auto add = [&](std::string name, Opens opens, std::vector<diff::Step> steps) -> CaseSpec& {
			return v.emplace_back(
			    CaseSpec{.c = diff::Case{.name = std::move(name), .steps = std::move(steps)}, .opens = opens});
		};
		std::vector<diff::Step> s;

		s.clear();
		add("load_open", Opens::Load, s);
		s.clear();
		turn(s, EncoderRole::Select, 1);
		turn(s, EncoderRole::Select, 1);
		turn(s, EncoderRole::Select, -2);
		add("load_moves", Opens::Load, s);
		s.clear();
		turn(s, EncoderRole::Select, 1);
		turn(s, EncoderRole::Select, 1);
		click(s, ButtonId::SelectEnc);
		click(s, ButtonId::Back);
		add("load_folder", Opens::Load, s);
		s.clear();
		click(s, ButtonId::Back);
		add("load_root_back", Opens::Load, s);
		s.clear();
		click(s, ButtonId::Keyboard);
		click(s, ButtonId::Keyboard);
		tap(s, 4, 3);
		add("load_keyboard", Opens::Load, s);
		s.clear();
		tap(s, 3, 3); // shows the keys
		tap(s, 3, 3); // A: no entry starts with it, so it is undone
		tap(s, 9, 2); // M: predicts MY_SONG
		add("load_typing", Opens::Load, s);
		s.clear();
		click(s, ButtonId::SelectEnc);
		click(s, ButtonId::Back);
		add("load_enter_file", Opens::Load, s);
		s.clear();
		click(s, ButtonId::SelectEnc);
		add("load_stage_fail", Opens::Load, s).stage_failure = Error::FILE_CORRUPTED;
		s.clear();
		turn(s, EncoderRole::Select, 1);
		add("load_preview_error", Opens::Load, s).preview_failure = Error::FILE_CORRUPTED;
		s.clear();
		turn(s, EncoderRole::Vertical, -1);
		add("load_vertical_exit", Opens::Load, s);

		s.clear();
		add("save_open", Opens::Save, s);
		s.clear();
		tap(s, 3, 3);
		tap(s, 4, 3);
		tap(s, 14, 5);
		add("save_typing", Opens::Save, s);
		s.clear();
		steps_shift_turn(s);
		add("save_slot_turn", Opens::Save, s);
		s.clear();
		click(s, ButtonId::SelectEnc);
		add("save_saved", Opens::Save, s);
		s.clear();
		turn(s, EncoderRole::Select, -1);
		click(s, ButtonId::SelectEnc);
		click(s, ButtonId::Back);
		click(s, ButtonId::SelectEnc);
		click(s, ButtonId::SelectEnc);
		add("save_exists", Opens::Save, s).saves = {seams::SongSaveAnswer::Exists, seams::SongSaveAnswer::Exists,
		                                            seams::SongSaveAnswer::Saved};
		s.clear();
		click(s, ButtonId::SelectEnc);
		add("save_failed", Opens::Save, s).saves = {seams::SongSaveAnswer::Failed};
		s.clear();
		for (int i = 0; i < 9; ++i) {
			tap(s, 14, 5);
		}
		click(s, ButtonId::SelectEnc);
		add("save_empty", Opens::Save, s);
		s.clear();
		turn(s, EncoderRole::Select, 1);
		turn(s, EncoderRole::Select, 1);
		click(s, ButtonId::SelectEnc);
		click(s, ButtonId::Back);
		add("save_folder", Opens::Save, s);
		s.clear();
		s.push_back(diff::Step::press(ButtonId::SelectEnc, true));
		s.push_back(diff::Step::press(ButtonId::SelectEnc, false));
		turn(s, EncoderRole::Select, 1);
		click(s, ButtonId::Back);
		add("save_long_press", Opens::Save, s).hold_after = 1;
		s.clear();
		turn(s, EncoderRole::Select, -1);
		s.push_back(diff::Step::press(ButtonId::Shift, true));
		click(s, ButtonId::Save);
		s.push_back(diff::Step::press(ButtonId::Shift, false));
		click(s, ButtonId::Back);
		add("save_delete", Opens::Save, s);
		s.clear();
		click(s, ButtonId::Back);
		add("save_root_back", Opens::Save, s);
		return v;
	}();
	return all;
}

/// @brief The song every case runs over, current for the case and put back after.
struct SongScope {
	deluge::ui::scenes::spec::SongFixture song = deluge::ui::scenes::spec::make_synth_song();
	Song* const saved = currentSong;
	SongScope() { deluge::ui::scenes::spec::make_current(song.song); }
	~SongScope() { deluge::ui::scenes::spec::make_current(saved); }
	SongScope(const SongScope&) = delete;
	SongScope& operator=(const SongScope&) = delete;
};

} // namespace

// clang-format off
describe song_browser_differential_body("song load and save browsers against legacy's", $ {
	it("records legacy's frames for every case: written when SONG_BROWSER_ORACLE_OUT names a directory, else matching the files", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		const char* const out_dir = std::getenv("SONG_BROWSER_ORACLE_OUT");
		for (const CaseSpec& spec : cases()) {
			SongScope song;
			std::vector<diff::Frame> frames;
			{
				LegacySide legacy{spec};
				frames = diff::record(spec.c, legacy);
			}
			const std::string text = diff::frozen_encode(frames);
			const std::optional<std::vector<diff::Frame>> back = diff::frozen_decode(text);
			expect(back.has_value()).to_be_true(spec.c.name + " decodes");
			if (back.has_value()) {
				expect(diff::frozen_encode(*back)).to_equal(text, spec.c.name + " decodes to what it recorded");
			}
			if (out_dir != nullptr && *out_dir != '\0') {
				std::ofstream file{std::filesystem::path{out_dir} / diff::frozen_file_name(spec.c.name),
				                   std::ios::binary};
				file << text;
			}
			else {
				const std::filesystem::path path =
				    deluge::ui::scenes::spec::song_browser_oracle_dir() / diff::frozen_file_name(spec.c.name);
				std::ifstream file{path, std::ios::binary};
				const std::string frozen{std::istreambuf_iterator<char>{file}, {}};
				expect(frozen).to_equal(text, spec.c.name + " is what legacy recorded");
			}
		}
	});

	it("draws and does what legacy's save browser did, for every save case", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		for (const CaseSpec& spec : cases()) {
			if (spec.opens != Opens::Save) {
				continue;
			}
			const std::optional<std::string> text =
			    diff::read_file(deluge::ui::scenes::spec::song_browser_oracle_dir() / diff::frozen_file_name(spec.c.name));
			const std::optional<std::vector<diff::Frame>> frames =
			    text.has_value() ? diff::frozen_decode(*text) : std::nullopt;
			expect(frames.has_value()).to_be_true(spec.c.name + " is frozen");
			if (!frames.has_value()) {
				continue;
			}
			SongScope song;
			diff::FrozenSide frozen{*frames};
			SaveSceneSide scene{spec};
			const std::optional<diff::Divergence> d = diff::run(spec.c, frozen, scene);
			expect(diff::report(spec.c, d)).to_equal(std::string{});
		}
	});

	it("draws and does what legacy's song browser did, for every load case", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		for (const CaseSpec& spec : cases()) {
			if (spec.opens != Opens::Load) {
				continue;
			}
			const std::optional<std::string> text =
			    diff::read_file(deluge::ui::scenes::spec::song_browser_oracle_dir() / diff::frozen_file_name(spec.c.name));
			const std::optional<std::vector<diff::Frame>> frames =
			    text.has_value() ? diff::frozen_decode(*text) : std::nullopt;
			expect(frames.has_value()).to_be_true(spec.c.name + " is frozen");
			if (!frames.has_value()) {
				continue;
			}
			SongScope song;
			diff::FrozenSide frozen{*frames};
			LoadSceneSide scene{spec};
			const std::optional<diff::Divergence> d = diff::run(spec.c, frozen, scene);
			expect(diff::report(spec.c, d)).to_equal(std::string{});
		}
	});

	it("reads every frozen case: it decodes, with one frame more than its case has steps", _ {
		for (const CaseSpec& spec : cases()) {
			const std::filesystem::path path =
			    deluge::ui::scenes::spec::song_browser_oracle_dir() / diff::frozen_file_name(spec.c.name);
			std::ifstream file{path, std::ios::binary};
			const std::string frozen{std::istreambuf_iterator<char>{file}, {}};
			const std::optional<std::vector<diff::Frame>> frames = diff::frozen_decode(frozen);
			expect(frames.has_value()).to_be_true(spec.c.name + " decodes");
			if (frames.has_value()) {
				expect(frames->size()).to_equal(spec.c.steps.size() + 1, spec.c.name + " has a frame per step and one on entry");
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(song_browser_differential_spec, song_browser_differential_body)
