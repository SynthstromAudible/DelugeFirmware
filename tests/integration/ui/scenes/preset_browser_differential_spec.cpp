/// @file
/// @brief The preset and kit-row save browsers against legacy's own.
///
/// The scene's side is the save browser on a shell over the fake surfaces, saving through the host's own preset saver
/// with the same seam answering: so SAME NAME, the popups and the recorded saves come from the same code legacy's side
/// ran, and only the write is left out.
///
/// Legacy's side is frozen (`tests/golden/ui/preset_browser_oracle/`): each case makes a song whose current clip
/// plays the instrument the case saves, opens the legacy save browser as its opener does, plays the case's steps, and
/// records the OLED page, the pads as they are sent, the popups and the browser's digest
/// (`support/song_browser_answers.h`) after each. The save's write runs through the document save's seam
/// (`gui/ui/save/document_save_seam.h`), after its real pre-write check, so a case writes no file. The freezer writes
/// the files only when `PRESET_BROWSER_ORACLE_OUT` names a directory.
///
/// UI timers never fire in this harness, so the side drives what they would: the listing's ticks after every step,
/// and the long-press timer once where a case holds a button.

#include "support/board_buttons.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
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
#include "gui/ui/save/document_save_seam.h"
#include "gui/ui/save/save_instrument_preset_ui.h"
#include "gui/ui/save/save_kit_row_ui.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/ui.h"
#include "gui/views/session_view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/setting_edit.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/save/save_scene.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/input.h"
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
namespace sv = deluge::ui::scenes::save;
namespace cm = deluge::ui::scenes::context_menu;

namespace seams = deluge::gui::save::seams;
using deluge::ui::scenes::spec::PopupCapture;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief What a case saves.
enum class Saves : uint8_t { Synth, Kit, Midi, KitRow };

/// @brief One case: its steps, what it saves, and what the seam answers.
struct CaseSpec {
	diff::Case c;
	Saves saves = Saves::Synth;
	std::string name = "BASS";  ///< the instrument's (or drum's) name
	std::string dir = "SYNTHS"; ///< the instrument's folder (the drum's path)
	std::string holder;         ///< a second synth in the song holding this slot, or empty for none
	std::vector<seams::DocumentSaveAnswer> answers{seams::DocumentSaveAnswer::Saved}; ///< in order; the last repeats
	size_t hold_after = 0; ///< after this many steps the long-press timer fires once; 0 for never
};

// --- the recording seam ---------------------------------------------------------------------------

std::string g_calls;
const CaseSpec* g_case = nullptr;
size_t g_saves = 0;

constexpr seams::DocumentSaveCalls kRecording{
    .save =
        [](std::string_view path, bool may_overwrite) {
	        if (!g_calls.empty()) {
		        g_calls += ' ';
	        }
	        g_calls += std::format("save({},{})", path, may_overwrite ? "overwrite" : "new");
	        const auto& answers = g_case->answers;
	        const seams::DocumentSaveAnswer answer = answers[std::min(g_saves, answers.size() - 1)];
	        ++g_saves;
	        return answer;
        },
};

// --- the song ---------------------------------------------------------------------------------------

/// @brief The song a case runs over: its current clip plays what the case saves. Current for the case, put back
///        after.
struct SongScope {
	deluge::ui::scenes::spec::SongFixture song;
	Song* const saved = currentSong;
	SoundDrum* drum = nullptr;
	ParamManagerForTimeline* drum_params = nullptr;

	explicit SongScope(const CaseSpec& spec) {
		namespace fx = deluge::ui::scenes::spec;
		switch (spec.saves) {
		case Saves::Synth:
			song = fx::make_synth_song();
			break;
		case Saves::Kit:
		case Saves::KitRow:
			song = fx::make_kit_song();
			break;
		case Saves::Midi:
			song = fx::make_midi_song();
			break;
		}
		if (spec.saves == Saves::KitRow) {
			drum = fx::add_drum<SoundDrum>(song);
			deluge::edits::laneSettingFor(*drum, "name", deluge::serialization::Value::makeScalar(spec.name));
			drum->path = spec.dir;
			NoteRow* const row = song.clip->getNoteRowForDrum(drum);
			drum_params = row != nullptr ? &row->paramManager : nullptr;
		}
		else {
			song.instrument->name = spec.name;
			song.instrument->dirPath = spec.dir;
		}
		if (!spec.holder.empty()) {
			// A second synth on a clip of its own, holding the slot the case saves into; the case's clip stays current.
			ParamManagerForTimeline params;
			InstrumentClip* const clip = fx::detail::make_session_clip(song.song);
			auto* synth =
			    static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
			synth->dirPath = "SYNTHS";
			synth->name = spec.holder;
			synth->setupAsDefaultSynth(&params);
			fx::detail::attach(song.song, clip, synth, params);
			song.song->setCurrentClip(song.clip);
		}
		fx::make_current(song.song);
	}
	~SongScope() { deluge::ui::scenes::spec::make_current(saved); }
	SongScope(const SongScope&) = delete;
	SongScope& operator=(const SongScope&) = delete;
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
    LedName{IndicatorLED::SESSION_VIEW, "SESSION_VIEW"},
    LedName{IndicatorLED::CLIP_VIEW, "CLIP_VIEW"},
    LedName{IndicatorLED::SCALE_MODE, "SCALE_MODE"},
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

/// @return The digest of a frame with the browser closed: only the saves the step made.
std::string closed_digest() {
	std::string leds;
	for (const LedName& l : kLeds) {
		if (!leds.empty()) {
			leds += ' ';
		}
		leds += std::format("{}=off", l.name);
	}
	return deluge::ui::scenes::spec::browser_digest("none", g_calls, leds, "", "", -1);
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
	if (ui == &saveInstrumentPresetUI) {
		return "preset";
	}
	if (ui == &saveKitRowUI) {
		return "kitrow";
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
	case ButtonId::SelectEnc:
		return SELECT_ENC;
	case ButtonId::Save:
		return SAVE;
	case ButtonId::Shift:
		return SHIFT;
	case ButtonId::Keyboard:
		return KEYBOARD;
	case ButtonId::Back:
	default:
		return BACK;
	}
}

/// @brief The legacy save browser, opened over the session view as its opener opens it.
class LegacySide final : public diff::Side {
public:
	LegacySide(const CaseSpec& spec, SongScope& song) : spec_(spec), song_(song) {}
	~LegacySide() override {
		seams::set_document_save_calls({});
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
		seams::set_document_save_calls(kRecording);
		nullifyUIs();
		currentUIMode = UI_MODE_NONE;
		setRootUILowLevel(&sessionView);
		for (const LedName& l : kLeds) {
			indicator_leds::stopLedBlinking(l.led);
			indicator_leds::setLedState(l.led, false);
		}
		if (spec_.saves == Saves::KitRow) {
			saveKitRowUI.setup(song_.drum, song_.drum_params);
			(void)openUI(&saveKitRowUI);
		}
		else {
			(void)openUI(&saveInstrumentPresetUI);
		}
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
			// The pads as they are sent (`PadLEDs::prepareColour`): the greyout the UIs ask for, at its full amount.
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
		// Closed, the view beneath sets its own LEDs, and what the browser last held is no longer shown.
		f.model = top == "none"
		              ? closed_digest()
		              : deluge::ui::scenes::spec::browser_digest(top, g_calls, legacy_leds(), Browser::currentDir,
		                                                         QwertyUI::enteredText, Peek::selected());
		g_calls.clear();
		f.popups = diff::popups_text(popups_.events());
		popups_.clear();
		return f;
	}

private:
	/// @brief Run the listing's ticks until the browser is idle.
	static void settle() {
		for (int32_t i = 0; i < 20000 && Browser::isListingInProgress(); ++i) {
			getCurrentUI()->graphicsRoutine();
		}
	}

	const CaseSpec& spec_;
	SongScope& song_;
	PopupCapture popups_;
	size_t steps_ = 0;
};

// --- the scene's side -----------------------------------------------------------------------------

/// @return The LEDs as the digest lists them, from the save scene's frame and, when a menu is up, the menu's over it.
std::string scene_leds(bool menu_up) {
	deluge::ui::widgets::core::LedFrame frame;
	sv::save_scene().leds(frame);
	if (menu_up) {
		cm::context_menu_scene().leds(frame);
	}
	static constexpr std::array kIds{ButtonId::Load,    ButtonId::Save, ButtonId::Back,  ButtonId::Keyboard,
	                                 ButtonId::Synth,   ButtonId::Kit,  ButtonId::Midi,  ButtonId::Cv,
	                                 ButtonId::Session, ButtonId::Clip, ButtonId::Scale, ButtonId::CrossScreen};
	static_assert(kIds.size() == kLeds.size(), "one button per digest LED");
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

/// @return The row a case opens.
sv::SaveTarget target_of(Saves saves) {
	switch (saves) {
	case Saves::Synth:
		return sv::SaveTarget::Synth;
	case Saves::Kit:
		return sv::SaveTarget::Kit;
	case Saves::Midi:
		return sv::SaveTarget::MidiPreset;
	case Saves::KitRow:
		return sv::SaveTarget::KitRow;
	}
	return sv::SaveTarget::Synth;
}

/// @brief The save browser on a shell over the fake surfaces, saving through the host's preset saver bound to the
///        case's instrument or drum, with the recording seam answering.
class SceneSide final : public diff::Side {
public:
	SceneSide(const CaseSpec& spec, SongScope& song) : spec_(spec), song_(song) {}
	~SceneSide() override {
		seams::set_document_save_calls({});
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
	}
	SceneSide(const SceneSide&) = delete;
	SceneSide& operator=(const SceneSide&) = delete;

	void enter() override {
		g_calls.clear();
		g_case = &spec_;
		g_saves = 0;
		steps_ = 0;
		offset_ms_ = 0;
		seams::set_document_save_calls(kRecording);
		if (spec_.saves == Saves::KitRow) {
			deluge::gui::shell_host::bind_preset_save({.kind = deluge::gui::save::DocumentKind::KitRow,
			                                           .output_type = OutputType::SYNTH,
			                                           .drum = song_.drum,
			                                           .params = song_.drum_params});
		}
		else {
			const OutputType type = spec_.saves == Saves::Kit    ? OutputType::KIT
			                        : spec_.saves == Saves::Midi ? OutputType::MIDI_OUT
			                                                     : OutputType::SYNTH;
			deluge::gui::shell_host::bind_preset_save({.kind = deluge::gui::save::DocumentKind::InstrumentPreset,
			                                           .output_type = type,
			                                           .instrument = song_.song.instrument,
			                                           .clip = song_.song.clip});
		}
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.catalogue = &deluge::gui::shell_host::catalogue();
		ctx.ports.preset_save = &deluge::gui::shell_host::preset_save();
		ctx.ports.card_actions = &cards_;
		sv::save_scene().open(ctx);
		shell_.init(deluge::ui::shell::SceneId{sv::kSaveSceneKind, std::to_underlying(target_of(spec_.saves))});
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
		drain_notices();
		lift_popup();
		if (spec_.hold_after != 0 && steps_ == spec_.hold_after) {
			// The case holds the button past the long press, as the freezer fired legacy's timer.
			offset_ms_ += sv::SaveScene::kLongPressMs + 1;
			shell_.tick(at_ms + offset_ms_);
			lift_popup();
		}
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		shell_.tick(at_ms + offset_ms_);
		drain_notices();
		lift_popup();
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
		f.model = top == "none" ? closed_digest()
		                        : deluge::ui::scenes::spec::browser_digest(
		                              top, g_calls, scene_leds(top != "preset" && top != "kitrow"), scene.current_dir(),
		                              scene.entered_text(), scene.file_index());
		g_calls.clear();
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

	/// @brief A popup a scene's action put up: record it as legacy's display recorded its own, and take it down, so the
	///        frame's panel is the browser's page as legacy's is.
	void lift_popup() {
		const std::string lines = shell_.state_lines();
		const size_t at = lines.find("notice ");
		if (at == std::string::npos) {
			return;
		}
		const size_t end = lines.find('\n', at);
		const std::string line = lines.substr(at + 7, end == std::string::npos ? std::string::npos : end - at - 7);
		const size_t space = line.find(' ');
		popups_.shown(space == std::string::npos ? line : line.substr(space + 1));
		(void)shell_.stack().remove(deluge::ui::shell::SceneKind::Popup);
	}

	[[nodiscard]] std::string_view top_name() {
		if (shell_.stack().depth() == 0) {
			return "none";
		}
		const deluge::ui::shell::Scene& top = shell_.stack().input_top();
		if (top.kind() == sv::kSaveSceneKind) {
			return spec_.saves == Saves::KitRow ? "kitrow" : "preset";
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
	SongScope& song_;
	deluge::ui::scenes::bind::test::RecordingCardActions cards_;
	deluge::ui::shell::SceneRegistry reg_ = deluge::ui::scenes::scene_registry();
	uitest::FakeSurfaceSet fake_{deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()};
	deluge::ui::shell::Shell shell_{fake_, deluge::ui::scenes::deluge_profile(), reg_, deluge::ui::shell::Services{},
	                                deluge::ui::shell::ShellConfig{}};
	PopupCapture popups_;
	size_t steps_ = 0;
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

void shift_save(std::vector<diff::Step>& s) {
	s.push_back(diff::Step::press(ButtonId::Shift, true));
	click(s, ButtonId::Save);
	s.push_back(diff::Step::press(ButtonId::Shift, false));
}

using Answer = seams::DocumentSaveAnswer;

/// @return Every case, in the order the files are written.
const std::vector<CaseSpec>& cases() {
	static const std::vector<CaseSpec> all = [] {
		std::vector<CaseSpec> v;
		const auto add = [&](std::string name, std::vector<diff::Step> steps) -> CaseSpec& {
			CaseSpec& spec = v.emplace_back();
			spec.c = diff::Case{.name = std::move(name), .steps = std::move(steps)};
			return spec;
		};
		std::vector<diff::Step> s;

		// Opening: the instrument's file is in its folder, its name has no file there, it has no name, its folder is
		// gone; a kit and a MIDI preset.
		click(s, ButtonId::Back);
		add("synth_open_present", s);
		add("synth_open_absent", s).name = "NEWSYNTH";
		add("synth_open_empty", s).name = "";
		add("synth_open_folder_missing", s).dir = "SYNTHS/GONE";
		{
			CaseSpec& k = add("kit_open", s);
			k.saves = Saves::Kit;
			k.name = "KIT002";
			k.dir = "KITS";
		}
		{
			CaseSpec& m = add("midi_open", s);
			m.saves = Saves::Midi;
			m.name = "MIDI001";
			m.dir = "MIDI";
		}
		s.clear();

		// Saving: onto the slot another synth in the song holds (a turn down from the offered name wraps to SYNT005);
		// onto a taken name, then OK and BACK; a failed and a landed write.
		turn(s, EncoderRole::Select, -1);
		click(s, ButtonId::SelectEnc);
		add("synth_same_name", s).holder = "SYNT005";
		click(s, ButtonId::SelectEnc);
		add("synth_exists", s).answers = {Answer::Exists, Answer::Saved};
		s.pop_back();
		s.pop_back();
		click(s, ButtonId::Back);
		add("synth_exists_back", s).answers = {Answer::Exists};
		s.clear();
		click(s, ButtonId::SelectEnc);
		add("synth_failed", s).answers = {Answer::Failed};
		add("synth_saved", s);
		s.clear();

		// Typing, the slot step, deleting the typed text.
		tap(s, 3, 3);
		tap(s, 4, 3);
		tap(s, 14, 5);
		add("synth_typing", s);
		s.clear();
		s.push_back(diff::Step::press(ButtonId::Shift, true));
		turn(s, EncoderRole::Select, 1);
		turn(s, EncoderRole::Select, -1);
		s.push_back(diff::Step::press(ButtonId::Shift, false));
		add("synth_slot_turn", s).name = "SYNT004";
		s.clear();
		// The first letter replaces the offered name; deleting it brings the name back, which SELECT saves.
		tap(s, 3, 3);
		tap(s, 14, 5);
		click(s, ButtonId::SelectEnc);
		add("synth_backspace", s);
		s.clear();

		// Folders: into LEADS and back out; BACK at the top. The folder lists BASS, BASS_2, LEADS, SYNT004, SYNT005.
		for (int i = 0; i < 3; ++i) {
			turn(s, EncoderRole::Select, -1); // BASS, then SYNT005, SYNT004, LEADS
		}
		click(s, ButtonId::SelectEnc);
		click(s, ButtonId::Back);
		add("synth_folder", s);
		s.clear();
		click(s, ButtonId::Back);
		add("synth_root_back", s);
		s.clear();

		// The options, and deleting.
		s.push_back(diff::Step::press(ButtonId::SelectEnc, true));
		s.push_back(diff::Step::press(ButtonId::SelectEnc, false));
		turn(s, EncoderRole::Select, 1);
		click(s, ButtonId::Back);
		add("synth_long_press", s).hold_after = 1;
		s.clear();
		turn(s, EncoderRole::Select, -1);
		shift_save(s);
		click(s, ButtonId::Back);
		add("synth_delete", s);
		s.clear();
		for (int i = 0; i < 3; ++i) {
			turn(s, EncoderRole::Select, -1); // BASS, then SYNT005, SYNT004, LEADS
		}
		shift_save(s);
		add("synth_delete_folder", s);
		s.clear();

		// The kit row.
		click(s, ButtonId::Back);
		{
			CaseSpec& r = add("kit_row_open", s);
			r.saves = Saves::KitRow;
			r.name = "KICK";
		}
		s.clear();
		click(s, ButtonId::SelectEnc);
		{
			CaseSpec& r = add("kit_row_saved", s);
			r.saves = Saves::KitRow;
			r.name = "KICK";
		}
		return v;
	}();
	return all;
}

} // namespace

// clang-format off
describe preset_browser_differential_body("preset and kit-row save browsers against legacy's", $ {
	it("records legacy's frames for every case: written when PRESET_BROWSER_ORACLE_OUT names a directory, else matching the files", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		const char* const out_dir = std::getenv("PRESET_BROWSER_ORACLE_OUT");
		for (const CaseSpec& spec : cases()) {
			SongScope song{spec};
			std::vector<diff::Frame> frames;
			{
				LegacySide legacy{spec, song};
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
				    deluge::ui::scenes::spec::preset_browser_oracle_dir() / diff::frozen_file_name(spec.c.name);
				std::ifstream file{path, std::ios::binary};
				const std::string frozen{std::istreambuf_iterator<char>{file}, {}};
				expect(frozen).to_equal(text, spec.c.name + " is what legacy recorded");
			}
		}
	});

	it("draws and does what legacy's save browsers did, for every case", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		for (const CaseSpec& spec : cases()) {
			const std::optional<std::string> text = diff::read_file(
			    deluge::ui::scenes::spec::preset_browser_oracle_dir() / diff::frozen_file_name(spec.c.name));
			const std::optional<std::vector<diff::Frame>> frames =
			    text.has_value() ? diff::frozen_decode(*text) : std::nullopt;
			expect(frames.has_value()).to_be_true(spec.c.name + " is frozen");
			if (!frames.has_value()) {
				continue;
			}
			SongScope song{spec};
			diff::FrozenSide frozen{*frames};
			SceneSide scene{spec, song};
			const std::optional<diff::Divergence> d = diff::run(spec.c, frozen, scene);
			expect(diff::report(spec.c, d)).to_equal(std::string{});
		}
	});

	it("reads every frozen case: it decodes, with one frame more than its case has steps", _ {
		for (const CaseSpec& spec : cases()) {
			const std::filesystem::path path =
			    deluge::ui::scenes::spec::preset_browser_oracle_dir() / diff::frozen_file_name(spec.c.name);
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

DELUGE_SPEC(preset_browser_differential_spec, preset_browser_differential_body)
