/// @file
/// @brief The song context menus against legacy's own: clear song, the stem export's two, MIDI learn mode and song
///        macros.
///
/// Legacy's side is frozen (`tests/golden/ui/context_menu_oracle/`): each case opened the legacy menu over the session
/// view, played its steps, and recorded the OLED page, the popups, and the menu's digest (what it called, whether it is
/// still up, its LEDs and its greyout; `support/context_menu_answers.h`) after each. The scene's side plays the same
/// steps through a shell and is compared with the frozen frames; its song actions are recorded under the names the
/// frozen calls use. The pads and the scroll the two session modes hand to the song view are recorded as the guest
/// hands them (`ShellHostUI`'s `GridPadClaim::AuditionOnly` and `forwardRootScroll`), since a bare shell has no song
/// view beneath; `context_menu_bridge_spec.cpp` runs the guest's own.

#include "gui/l10n/language.h"
#include "libdeluge/control_surface.h"
#include "music/scales.h"
#include "support/context_menu_answers.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/mocks/fake_surfaces.h"
#include "support/popup_capture.h"

#include "gui/l10n/l10n.h"
#include "model/song/song.h"
#include "ui/gfx/grid/pad_grid.h"
#include "ui/scenes/bind/ports/song_actions.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace diff = deluge::ui::test::differential;
using deluge::ui::scenes::spec::PopupCapture;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief Which menu a case opens.
enum class Menu : uint8_t { ClearSong, CancelStemExport, DoneStemExport, MidiLearnMode, SongMacros };

/// @brief One case: its steps, the menu, and what the recorded song actions answer.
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
/// What the recorded song actions answer for the case running.
bool g_learn_takes = true;
const char* g_macro_kind = nullptr;

void log_call(std::string_view call) {
	if (!g_calls.empty()) {
		g_calls += ' ';
	}
	g_calls += call;
}

// --- the digest's LEDs ---------------------------------------------------------------------------

/// @brief The LEDs a song menu sets, by the names the digest gives them, in the order it lists them.
constexpr std::array<std::string_view, 9> kLeds{
    "BACK", "LOAD", "SAVE", "SYNTH", "KIT", "CROSS_SCREEN_EDIT", "CLIP_VIEW", "SESSION_VIEW", "SCALE_MODE"};

// --- the scene's side -----------------------------------------------------------------------------

namespace cm = deluge::ui::scenes::context_menu;

/// @brief The song actions the scene's descriptors call, logged under the names the frozen calls use.
class RecordingSongActions final : public deluge::ui::scenes::bind::SongActions {
public:
	void clear_song() override { log_call("clear_song()"); }
	void cancel_stem_export() override { log_call("stop_stem_export()"); }
	void start_stem_export() override { log_call("start_stem_export()"); }
	void start_drum_stem_export() override { log_call("start_drum_stem_export()"); }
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
	void select_scale(deluge::music::ScaleChoice scale) override {
		// Logged as legacy's index: a preset's place in menu order, the user scale's after them.
		const deluge::music::ScaleRegistry& scales = deluge::music::built_in_scales();
		const auto* preset = std::get_if<deluge::music::ScaleId>(&scale);
		log_call(std::format("select_scale({})", preset != nullptr ? scales.index_of(*preset) : scales.size()));
	}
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
		return cm::DescriptorId::MidiLearnMode;
	case Menu::SongMacros:
		return cm::DescriptorId::SongMacros;
	}
	return cm::DescriptorId::Count;
}

/// @brief Each digest LED as the scene's LED frame names it.
constexpr std::array kSceneLeds{
    ButtonId::Back,        ButtonId::Load, ButtonId::Save,    ButtonId::Synth, ButtonId::Kit,
    ButtonId::CrossScreen, ButtonId::Clip, ButtonId::Session, ButtonId::Scale,
};
static_assert(kSceneLeds.size() == kLeds.size(), "each digest LED has its button");

/// @return The scene's LEDs as the digest writes them: a blink of either kind is `blink`, an LED it does not set is
///         off (legacy's side started every listed LED off).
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
		out += std::format("{}={}", kLeds[i], state);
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
		// The song menu's openers enter the mode first, and open the MIDI LEARN window only when it took.
		if (spec_.menu == Menu::MidiLearnMode && !actions_.enter_midi_learn().has_value()) {
			return;
		}
		if (spec_.menu == Menu::SongMacros) {
			actions_.enter_macros_config();
		}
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
			if (handed_to_song_view(s)) {
				break;
			}
			shell_.on_board_event(DelugeInputEvent{DELUGE_EVENT_PAD, s.x, s.y, static_cast<int16_t>(s.down ? 64 : 0)},
			                      at_ms);
			break;
		case diff::Step::Kind::Encoder: {
			if (handed_to_song_view(s)) {
				break;
			}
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
	/// @brief A pad or a scroll the guest gives the song view under a session mode, recorded as the song view's call
	///        legacy's menu made; nothing for the rest.
	/// @return Whether the step was the song view's.
	bool handed_to_song_view(const diff::Step& s) {
		const bool open = shell_.stack().depth() > 0 && shell_.stack().input_top().kind() == cm::kContextMenuSceneKind;
		if (!open) {
			return false;
		}
		const cm::ContextMenuScene& scene = cm::context_menu_scene();
		const bool macros = spec_.menu == Menu::SongMacros;
		// The scene's own answers decide what the guest hands on: the pads it does not claim, the scroll it passes.
		const bool audition_only = scene.grid_pad_claim() == deluge::ui::shell::GridPadClaim::AuditionOnly;
		if (s.kind == diff::Step::Kind::Pad && audition_only
		    && s.x != deluge::ui::gfx::grid::kDelugeGrid.main_cols + 1) {
			log_call(std::format("{}({},{},{})", macros ? "macros_pad" : "session_pad", s.x, s.y, s.down ? 64 : 0));
			return true;
		}
		if (s.kind == diff::Step::Kind::Encoder && s.encoder != EncoderRole::Select && scene.passes_scroll_to_root()) {
			const bool horizontal = s.encoder == EncoderRole::Horizontal;
			if (macros) {
				log_call(std::format("macros_scroll({},{})", horizontal ? s.detents : 0, horizontal ? 0 : s.detents));
			}
			else {
				log_call(std::format("session_encoder({},{})", horizontal ? "h" : "v", s.detents));
			}
			return true;
		}
		return false;
	}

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
		// The kind is drawn as option_window's footer, an L arrow and the text at x 35; main's is the text alone
		// at x 22.
		footer.c.mask.oled_d_row = 215;
		return v;
	}();
	return all;
}

void select_language() {
	deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
}

} // namespace

// clang-format off
describe context_menu_differential_body("song context menus against legacy's", $ {
	it("draws and does what legacy's menus did, for every menu the scene has", _ {
		select_language();
		for (const CaseSpec& spec : cases()) {
			if (spec.c.name == "midi_learn_refused") {
				continue; // the window does not open; its own example below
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

	it("opens no MIDI LEARN window when the mode does not take, where legacy opened one", _ {
		select_language();
		for (const CaseSpec& spec : cases()) {
			if (spec.c.name != "midi_learn_refused") {
				continue;
			}
			SceneSide scene{spec};
			const std::vector<diff::Frame> frames = diff::record(spec.c, scene);
			expect(frames.front().model)
			    .to_equal(deluge::ui::scenes::spec::menu_digest("enter_midi_learn()", false, "", ""));
			expect(frames.front().oled.empty()).to_be_true();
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
