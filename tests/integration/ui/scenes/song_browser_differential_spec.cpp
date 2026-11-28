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

#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/popup_capture.h"
#include "support/song_browser_answers.h"
#include "support/song_fixture.h"

#include "definitions_cxx.hpp"
#include "gui/context_menu/delete_file.h"
#include "gui/context_menu/overwrite_file.h"
#include "gui/context_menu/save_song_or_instrument.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/browser/browser.h"
#include "gui/ui/load/load_song_ui.h"
#include "gui/ui/load/song_browser_seams.h"
#include "gui/ui/save/save_song_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/session_view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/song/song.h"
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
			getCurrentUI()->renderOLED(deluge::hid::display::OLED::main);
			const auto& canvas = deluge::hid::display::OLED::main;
			f.oled = page_major_to_pbm(canvas.bytes().data(), OLED_MAIN_WIDTH_PIXELS, OLED_MAIN_HEIGHT_PIXELS);
			for (size_t y = 0; y < f.pads.size(); ++y) {
				for (size_t x = 0; x < f.pads[y].size(); ++x) {
					const RGB c = PadLEDs::image[y][x];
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
