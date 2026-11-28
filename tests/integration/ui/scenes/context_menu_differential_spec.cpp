/// @file
/// @brief The song context menus against legacy's own: clear song, the stem export's two, MIDI learn mode and song
///        macros.
///
/// Legacy's side is frozen (`tests/golden/ui/context_menu_oracle/`): each case opened the legacy menu over the session
/// view, played its steps, and recorded the OLED page, the popups, and the menu's digest (what it called, whether it is
/// still up, its LEDs and its greyout; `support/context_menu_answers.h`) after each. The scene's side plays the same
/// steps and is compared with the frozen frames. While a legacy menu still exists, the freezer records it again and
/// checks it still matches its files, its outside calls running through recording seams
/// (`gui/context_menu/song_menu_seams.h`) so that no case drives the session view; it writes the files only when
/// `CONTEXT_MENU_ORACLE_OUT` names a directory.

#include "support/context_menu_answers.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/mocks/fake_surfaces.h"
#include "support/popup_capture.h"
#include "support/song_fixture.h"

#include "gui/context_menu/configure_song_macros.h"
#include "gui/context_menu/context_menu.h"
#include "gui/context_menu/midi_learn_mode.h"
#include "gui/context_menu/song_menu_seams.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/ui.h"
#include "gui/views/session_view.h"
#include "hid/button.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "model/song/song.h"
#include "ui/scenes/bind/ports/song_actions.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/led_frame.h"
#include "unit/ui/gfx/support/pbm.h"

#include "cppspec.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "support/spec_main.h"

namespace {

namespace diff = deluge::ui::test::differential;
namespace seams = deluge::gui::context_menu::seams;
using deluge::ui::scenes::spec::PopupCapture;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief Which legacy menu a case opens.
enum class Menu : uint8_t { ClearSong, CancelStemExport, DoneStemExport, MidiLearnMode, SongMacros };

/// @brief One case: its steps, the menu, and what the recording seams answer.
struct CaseSpec {
	diff::Case c;
	Menu menu;
	bool learn_takes = true;          ///< what entering MIDI learn mode answers
	const char* macro_kind = nullptr; ///< the selected macro's kind, while `kind_steps` steps have not run
	size_t kind_steps = 0;            ///< after this many steps the macro kind answers none
};

// --- the recording seams --------------------------------------------------------------------------

/// The calls since the last frame, space-separated.
std::string g_calls;
/// What the seams answer for the case running.
bool g_learn_takes = true;
const char* g_macro_kind = nullptr;

void log_call(std::string_view call) {
	if (!g_calls.empty()) {
		g_calls += ' ';
	}
	g_calls += call;
}

constexpr seams::SongMenuCalls kRecording{
    .enter_midi_learn =
        [] {
	        log_call("enter_midi_learn()");
	        return g_learn_takes;
        },
    .exit_midi_learn = [] { log_call("exit_midi_learn()"); },
    .enter_macros = [] { log_call("enter_macros()"); },
    .exit_macros = [] { log_call("exit_macros()"); },
    .session_pad = [](int32_t x, int32_t y, int32_t v) { log_call(std::format("session_pad({},{},{})", x, y, v)); },
    .macros_pad = [](int32_t x, int32_t y, int32_t v) { log_call(std::format("macros_pad({},{},{})", x, y, v)); },
    .session_encoder =
        [](bool horizontal, int32_t offset) {
	        log_call(std::format("session_encoder({},{})", horizontal ? "h" : "v", offset));
        },
    .macros_scroll = [](int32_t x, int32_t y) { log_call(std::format("macros_scroll({},{})", x, y)); },
    .macro_kind = [] { return g_macro_kind; },
};

// --- legacy's side --------------------------------------------------------------------------------

/// @brief The LEDs a song menu sets, in the order the digest lists them.
struct LedName {
	IndicatorLED led;
	std::string_view name;
};
constexpr std::array kLeds{
    LedName{IndicatorLED::BACK, "BACK"},
    LedName{IndicatorLED::LOAD, "LOAD"},
    LedName{IndicatorLED::SAVE, "SAVE"},
    LedName{IndicatorLED::SYNTH, "SYNTH"},
    LedName{IndicatorLED::KIT, "KIT"},
    LedName{IndicatorLED::CROSS_SCREEN_EDIT, "CROSS_SCREEN_EDIT"},
    LedName{IndicatorLED::CLIP_VIEW, "CLIP_VIEW"},
    LedName{IndicatorLED::SESSION_VIEW, "SESSION_VIEW"},
    LedName{IndicatorLED::SCALE_MODE, "SCALE_MODE"},
};

/// @return Legacy's LEDs as the digest writes them.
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

/// @return The legacy menu object @p m.
deluge::gui::ContextMenu& legacy_menu(Menu m) {
	if (m == Menu::SongMacros) {
		return deluge::gui::context_menu::configureSongMacros;
	}
	return deluge::gui::context_menu::midiLearnMode;
}

/// @return Whether legacy's menu @p m still exists to be recorded live; the others are frozen only.
constexpr bool legacy_exists(Menu m) {
	return m == Menu::MidiLearnMode || m == Menu::SongMacros;
}

/// @brief Legacy's `Button` for a step's button.
deluge::hid::Button legacy_button(ButtonId b) {
	using namespace deluge::hid::button;
	switch (b) {
	case ButtonId::Back:
		return BACK;
	case ButtonId::SelectEnc:
		return SELECT_ENC;
	default:
		return BACK;
	}
}

/// @brief The legacy menu, opened over the session view as each of its openers opens it.
class LegacySide final : public diff::Side {
public:
	explicit LegacySide(const CaseSpec& spec) : spec_(spec), menu_(legacy_menu(spec.menu)) {}
	~LegacySide() override {
		if (isUIOpen(&menu_)) {
			closeUI(&menu_);
		}
		seams::set_song_menu_calls({});
		nullifyUIs();
	}
	LegacySide(const LegacySide&) = delete;
	LegacySide& operator=(const LegacySide&) = delete;

	void enter() override {
		g_calls.clear();
		g_learn_takes = spec_.learn_takes;
		g_macro_kind = spec_.macro_kind;
		steps_ = 0;
		seams::set_song_menu_calls(kRecording);
		nullifyUIs();
		currentUIMode = UI_MODE_NONE;
		setRootUILowLevel(&sessionView);
		// Every LED the digest lists starts off, so it records what the menu sets and nothing an earlier case left.
		for (const LedName& l : kLeds) {
			indicator_leds::stopLedBlinking(l.led);
			indicator_leds::setLedState(l.led, false);
		}
		// Each opener's own shape: the song menu's two discard the availability answer (`shell_action_dispatch.cpp`),
		// the others open only when it is true.
		bool available = false;
		switch (spec_.menu) {
		case Menu::MidiLearnMode:
			(void)deluge::gui::context_menu::midiLearnMode.setupAndCheckAvailability();
			available = true;
			break;
		case Menu::SongMacros:
			(void)deluge::gui::context_menu::configureSongMacros.setupAndCheckAvailability();
			available = true;
			break;
		default:
			available = menu_.setupAndCheckAvailability();
			break;
		}
		if (available) {
			(void)openUI(&menu_);
		}
	}

	void feed(const diff::Step& s, uint32_t /*at_ms*/) override {
		++steps_;
		if (steps_ >= spec_.kind_steps) {
			g_macro_kind = nullptr;
		}
		if (!isUIOpen(&menu_)) {
			return;
		}
		switch (s.kind) {
		case diff::Step::Kind::Button:
			(void)menu_.buttonAction(legacy_button(s.button), s.down);
			break;
		case diff::Step::Kind::Pad:
			(void)menu_.padAction(s.x, s.y, s.down ? 64 : 0);
			break;
		case diff::Step::Kind::Encoder:
			if (s.encoder == EncoderRole::Select) {
				menu_.selectEncoderAction(s.detents);
			}
			else if (s.encoder == EncoderRole::Horizontal) {
				(void)menu_.horizontalEncoderAction(s.detents);
			}
			else if (s.encoder == EncoderRole::Vertical) {
				(void)menu_.verticalEncoderAction(s.detents);
			}
			break;
		}
	}

	[[nodiscard]] diff::Frame frame(uint32_t /*at_ms*/) override {
		diff::Frame f;
		const bool open = isUIOpen(&menu_);
		std::string greyout;
		if (open) {
			deluge::hid::display::OLED::main.clear();
			menu_.renderOLED(deluge::hid::display::OLED::main);
			const auto& canvas = deluge::hid::display::OLED::main;
			f.oled = page_major_to_pbm(canvas.bytes().data(), OLED_MAIN_WIDTH_PIXELS, OLED_MAIN_HEIGHT_PIXELS);
			uint32_t cols = 0;
			uint32_t rows = 0;
			if (menu_.getGreyoutColsAndRows(&cols, &rows)) {
				greyout = std::format("cols=0x{:08x} rows=0x{:02x}", cols, rows);
			}
		}
		// The LEDs while the menu is up: once it closes, the view beneath it sets its own.
		f.model = deluge::ui::scenes::spec::menu_digest(g_calls, open, open ? legacy_leds() : std::string{}, greyout);
		g_calls.clear();
		f.popups = diff::popups_text(popups_.events());
		popups_.clear();
		return f;
	}

private:
	const CaseSpec& spec_;
	deluge::gui::ContextMenu& menu_;
	PopupCapture popups_;
	size_t steps_ = 0;
};

// --- the scene's side -----------------------------------------------------------------------------

namespace cm = deluge::ui::scenes::context_menu;

/// @brief The song actions the scene's descriptors call, logged under the names legacy's seams use.
class RecordingSongActions final : public deluge::ui::scenes::bind::SongActions {
public:
	void clear_song() override { log_call("clear_song()"); }
	void cancel_stem_export() override { log_call("stop_stem_export()"); }
	std::expected<void, deluge::ui::scenes::bind::Refusal> enter_midi_learn() override {
		log_call("enter_midi_learn()");
		if (!g_learn_takes) {
			return std::unexpected(deluge::ui::scenes::bind::Refusal::ModeNotAvailable);
		}
		return {};
	}
	void exit_midi_learn() override { log_call("exit_midi_learn()"); }
	void enter_macros_config() override { log_call("enter_macros()"); }
	void exit_macros_config() override { log_call("exit_macros()"); }
	[[nodiscard]] std::optional<std::string_view> selected_macro_kind() const override {
		return g_macro_kind != nullptr ? std::optional<std::string_view>{g_macro_kind} : std::nullopt;
	}
};

/// @return The descriptor the scene opens for legacy's @p m.
cm::DescriptorId descriptor_for(Menu m) {
	switch (m) {
	case Menu::ClearSong:
		return cm::DescriptorId::ClearSong;
	case Menu::CancelStemExport:
		return cm::DescriptorId::CancelStemExport;
	case Menu::DoneStemExport:
		return cm::DescriptorId::DoneStemExport;
	case Menu::MidiLearnMode:
	case Menu::SongMacros:
		break;
	}
	return cm::DescriptorId::Count;
}

/// @brief Each digest LED as the scene's LED frame names it.
constexpr std::array kSceneLeds{
    ButtonId::Back,        ButtonId::Load, ButtonId::Save,    ButtonId::Synth, ButtonId::Kit,
    ButtonId::CrossScreen, ButtonId::Clip, ButtonId::Session, ButtonId::Scale,
};
static_assert(kSceneLeds.size() == kLeds.size(), "the two LED lists name the same LEDs, in the same order");

/// @return The scene's LEDs as the digest writes them: a blink of either kind is `blink`, an LED it does not set is
///         off (legacy's side starts every listed LED off).
std::string scene_leds() {
	deluge::ui::widgets::core::LedFrame frame;
	cm::context_menu_scene().leds(frame);
	std::string out;
	for (size_t i = 0; i < kLeds.size(); i++) {
		std::string_view state = "off";
		for (const auto& [id, led] : frame.entries()) {
			if (id != static_cast<deluge::ui::widgets::core::LedId>(kSceneLeds[i])) {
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

/// @brief The scene, on a shell over the fake surfaces, opened on the case's descriptor.
class SceneSide final : public diff::Side {
public:
	explicit SceneSide(const CaseSpec& spec) : spec_(spec) {}
	~SceneSide() override {
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
	}
	SceneSide(const SceneSide&) = delete;
	SceneSide& operator=(const SceneSide&) = delete;

	void enter() override {
		g_calls.clear();
		g_learn_takes = spec_.learn_takes;
		g_macro_kind = spec_.macro_kind;
		steps_ = 0;
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.song_actions = &actions_;
		cm::context_menu_scene().open(ctx);
		shell_.init(
		    deluge::ui::shell::SceneId{cm::kContextMenuSceneKind, std::to_underlying(descriptor_for(spec_.menu))});
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		++steps_;
		if (steps_ >= spec_.kind_steps) {
			g_macro_kind = nullptr;
		}
		switch (s.kind) {
		case diff::Step::Kind::Button: {
			const auto [x, y] =
			    s.button == ButtonId::Back ? std::pair<uint8_t, uint8_t>{7, 1} : std::pair<uint8_t, uint8_t>{4, 3};
			shell_.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(s.down ? 255 : 0)},
			                      at_ms);
			break;
		}
		case diff::Step::Kind::Pad:
			shell_.on_board_event(DelugeInputEvent{DELUGE_EVENT_PAD, s.x, s.y, static_cast<int16_t>(s.down ? 64 : 0)},
			                      at_ms);
			break;
		case diff::Step::Kind::Encoder: {
			const uint8_t index = s.encoder == EncoderRole::Select ? 3 : (s.encoder == EncoderRole::Horizontal ? 1 : 0);
			shell_.on_board_event(DelugeInputEvent{DELUGE_EVENT_ENCODER, index, 0, static_cast<int16_t>(s.detents * 2)},
			                      at_ms);
			break;
		}
		}
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		shell_.tick(at_ms);
		diff::Frame f;
		const bool open = shell_.stack().depth() > 0 && shell_.stack().input_top().kind() == cm::kContextMenuSceneKind;
		std::string greyout;
		if (open) {
			f.oled = fake_.pbm(0);
			const auto mask = cm::context_menu_scene().greyout_mask();
			greyout = std::format("cols=0x{:08x} rows=0x{:02x}", mask.cols, mask.rows);
		}
		f.model = deluge::ui::scenes::spec::menu_digest(g_calls, open, open ? scene_leds() : std::string{}, greyout);
		g_calls.clear();
		f.popups = diff::popups_text(popups_.events());
		popups_.clear();
		return f;
	}

private:
	const CaseSpec& spec_;
	RecordingSongActions actions_;
	deluge::ui::shell::SceneRegistry reg_ = deluge::ui::scenes::scene_registry();
	uitest::FakeSurfaceSet fake_{deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()};
	deluge::ui::shell::Shell shell_{fake_, deluge::ui::scenes::deluge_profile(), reg_, deluge::ui::shell::Services{},
	                                deluge::ui::shell::ShellConfig{}};
	PopupCapture popups_;
	size_t steps_ = 0;
};

/// @brief Another side's frames with the five rows above the 48-row panel's visible top dropped: the scene's root
///        frame cannot ink them.
class BelowBezel final : public diff::Side {
public:
	explicit BelowBezel(diff::Side& inner) : inner_(inner) {}
	void enter() override { inner_.enter(); }
	void feed(const diff::Step& s, uint32_t at_ms) override { inner_.feed(s, at_ms); }
	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		diff::Frame f = inner_.frame(at_ms);
		if (!f.oled.empty()) {
			f.oled = below_bezel(diff::frozen_oled_parse(f.oled));
		}
		return f;
	}

private:
	/// @return @p pbm without its five top rows.
	static std::string below_bezel(const std::string& pbm) {
		size_t pos = 0;
		for (int newlines = 0; pos < pbm.size() && newlines < 2; pos++) {
			newlines += pbm[pos] == '\n' ? 1 : 0;
		}
		std::string out = pbm.substr(0, pos);
		for (int i = 0; i < 5 && pos < pbm.size(); i++) {
			const size_t next = pbm.find('\n', pos);
			pos = next == std::string::npos ? pbm.size() : next + 1;
		}
		return out + pbm.substr(pos);
	}

	diff::Side& inner_;
};

// --- the cases ------------------------------------------------------------------------------------

diff::Step press(ButtonId b) {
	return diff::Step::press(b, true);
}
diff::Step release(ButtonId b) {
	return diff::Step::press(b, false);
}

/// @brief A button pressed and let go, as two steps.
void click(std::vector<diff::Step>& steps, ButtonId b) {
	steps.push_back(press(b));
	steps.push_back(release(b));
}

/// @brief A pad pressed and let go, as two steps.
void tap(std::vector<diff::Step>& steps, uint8_t x, uint8_t y) {
	steps.push_back(diff::Step::pad(x, y, true));
	steps.push_back(diff::Step::pad(x, y, false));
}

/// @return Every case, in the order the files are written.
const std::vector<CaseSpec>& cases() {
	static const std::vector<CaseSpec> all = [] {
		std::vector<CaseSpec> v;
		const auto add = [&](std::string name, Menu menu, std::vector<diff::Step> steps) -> CaseSpec& {
			return v.emplace_back(
			    CaseSpec{.c = diff::Case{.name = std::move(name), .steps = std::move(steps)}, .menu = menu});
		};
		std::vector<diff::Step> s;

		s.clear();
		click(s, ButtonId::SelectEnc);
		add("clear_song_ok", Menu::ClearSong, s);
		s.clear();
		click(s, ButtonId::Back);
		add("clear_song_back", Menu::ClearSong, s);
		s.clear();
		tap(s, 3, 4);
		add("clear_song_pad_main", Menu::ClearSong, s);
		s.clear();
		tap(s, 16, 2);
		add("clear_song_pad_sidebar", Menu::ClearSong, s);

		s.clear();
		click(s, ButtonId::SelectEnc);
		add("cancel_stem_ok", Menu::CancelStemExport, s);
		s.clear();
		click(s, ButtonId::Back);
		add("cancel_stem_back", Menu::CancelStemExport, s);
		s.clear();
		click(s, ButtonId::SelectEnc);
		add("done_stem_ok", Menu::DoneStemExport, s);

		s.clear();
		click(s, ButtonId::SelectEnc);
		add("midi_learn_exit", Menu::MidiLearnMode, s);
		s.clear();
		click(s, ButtonId::Back);
		add("midi_learn_back", Menu::MidiLearnMode, s);
		s.clear();
		tap(s, 0, 0);
		tap(s, 15, 7);
		tap(s, 16, 3);
		tap(s, 17, 3);
		add("midi_learn_pads", Menu::MidiLearnMode, s);
		s.clear();
		s.push_back(diff::Step::turn(EncoderRole::Horizontal, 1));
		s.push_back(diff::Step::turn(EncoderRole::Horizontal, -1));
		s.push_back(diff::Step::turn(EncoderRole::Vertical, 1));
		s.push_back(diff::Step::turn(EncoderRole::Vertical, -1));
		s.push_back(diff::Step::turn(EncoderRole::Select, 1));
		add("midi_learn_encoders", Menu::MidiLearnMode, s);
		s.clear();
		click(s, ButtonId::Back);
		add("midi_learn_refused", Menu::MidiLearnMode, s).learn_takes = false;

		s.clear();
		click(s, ButtonId::SelectEnc);
		add("macros_exit", Menu::SongMacros, s);
		s.clear();
		click(s, ButtonId::Back);
		add("macros_back", Menu::SongMacros, s);
		s.clear();
		tap(s, 0, 0);
		tap(s, 15, 7);
		tap(s, 16, 3);
		tap(s, 17, 3);
		add("macros_pads", Menu::SongMacros, s);
		s.clear();
		s.push_back(diff::Step::turn(EncoderRole::Horizontal, 1));
		s.push_back(diff::Step::turn(EncoderRole::Horizontal, -2));
		s.push_back(diff::Step::turn(EncoderRole::Vertical, 1));
		s.push_back(diff::Step::turn(EncoderRole::Vertical, -2));
		add("macros_scroll", Menu::SongMacros, s);
		s.clear();
		s.push_back(diff::Step::turn(EncoderRole::Horizontal, 1));
		s.push_back(diff::Step::turn(EncoderRole::Horizontal, -1));
		CaseSpec& footer = add("macros_footer", Menu::SongMacros, s);
		footer.macro_kind = "FILL";
		footer.kind_steps = 1;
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

void select_language() {
	deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
}

} // namespace

// clang-format off
describe context_menu_differential_body("song context menus against legacy's", $ {
	it("records legacy's frames for every case: written when CONTEXT_MENU_ORACLE_OUT names a directory, else matching the files", _ {
		select_language();
		const char* const out_dir = std::getenv("CONTEXT_MENU_ORACLE_OUT");
		for (const CaseSpec& spec : cases()) {
			if (!legacy_exists(spec.menu)) {
				continue;
			}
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
				// While legacy's menus exist, what they draw and do stays what was frozen.
				const std::optional<std::string> frozen = diff::read_file(
				    deluge::ui::scenes::spec::context_menu_oracle_dir() / diff::frozen_file_name(spec.c.name));
				expect(frozen.value_or(std::string{"<no file>"})).to_equal(text, spec.c.name + " matches its frozen file");
			}
		}
	});

	it("draws and does what legacy's menus did, for every menu the scene has", _ {
		select_language();
		for (const CaseSpec& spec : cases()) {
			if (descriptor_for(spec.menu) == cm::DescriptorId::Count) {
				continue;
			}
			const std::optional<std::string> text = diff::read_file(
			    deluge::ui::scenes::spec::context_menu_oracle_dir() / diff::frozen_file_name(spec.c.name));
			const std::optional<std::vector<diff::Frame>> frames =
			    text.has_value() ? diff::frozen_decode(*text) : std::nullopt;
			expect(frames.has_value()).to_be_true(spec.c.name + " is frozen");
			if (!frames.has_value()) {
				continue;
			}
			diff::FrozenSide frozen{*frames};
			SceneSide scene{spec};
			BelowBezel legacy_panel{frozen};
			BelowBezel scene_panel{scene};
			const std::optional<diff::Divergence> d = diff::run(spec.c, legacy_panel, scene_panel);
			expect(diff::report(spec.c, d)).to_equal(std::string{});
		}
	});

	it("holds a frozen file for every case, one frame before the steps and one after each", _ {
		for (const CaseSpec& spec : cases()) {
			const std::optional<std::string> text = diff::read_file(
			    deluge::ui::scenes::spec::context_menu_oracle_dir() / diff::frozen_file_name(spec.c.name));
			expect(text.has_value()).to_be_true(spec.c.name + " is frozen");
			if (!text.has_value()) {
				continue;
			}
			const std::optional<std::vector<diff::Frame>> frames = diff::frozen_decode(*text);
			expect(frames.has_value()).to_be_true(spec.c.name + " decodes");
			if (frames.has_value()) {
				expect(frames->size()).to_equal(spec.c.steps.size() + 1);
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(context_menu_differential_spec, context_menu_differential_body)
