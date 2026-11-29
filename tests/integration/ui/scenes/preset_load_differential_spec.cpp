/// @file
/// @brief The preset load browser against legacy's own.
///
/// Legacy's side is frozen (`tests/golden/ui/preset_load_oracle/`): each case makes a song whose browsed clip plays
/// what the case needs, opens the legacy load browser as its opener does, plays the case's steps, and records the OLED
/// page, the pads as they are sent, the popups, the browser's digest and the song's digest
/// (`support/preset_load_answers.h`) after each. Loads run for real, off `tests/fixtures/card-preset-load.card`, whose
/// presets the setup writes once through the document saver. The freezer writes the files only when
/// `PRESET_LOAD_ORACLE_OUT` names a directory.
///
/// UI timers never fire in this harness, so the side drives what they would: the listing's ticks and the instrument
/// load's job after every step, and the long-press timer once where a case holds a button.

#include "support/board_buttons.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/mocks/fake_surfaces.h"
#include "support/popup_capture.h"
#include "support/preset_card.h"
#include "support/preset_load_answers.h"
#include "support/song_browser_answers.h"
#include "support/song_fixture.h"

#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "fakes.h"
#include "gui/context_menu/load_instrument_preset.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/browser/browser.h"
#include "gui/ui/load/instrument_load.h"
#include "gui/ui/load/load_instrument_preset_ui.h"
#include "gui/ui/save/document_saver.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/session_view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "storage/storage_manager.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/preset_load/preset_load_scene.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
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
namespace fx = deluge::ui::scenes::spec;
namespace pl = deluge::ui::scenes::preset_load;
namespace cm = deluge::ui::scenes::context_menu;
using deluge::ui::scenes::spec::PopupCapture;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief What the browsed clip plays.
enum class Plays : uint8_t { Synth, Kit, Midi };
/// @brief Which browser the case opens.
enum class Opens : uint8_t { Synth, Kit, Midi, SynthToRow };
/// @brief The view the browser opens over: a clip view hands it the clip; session and arranger hand it none.
enum class Root : uint8_t { Clip, Session, Arranger };

/// @brief One case: its steps, the song it runs over and how the browser is opened.
struct CaseSpec {
	diff::Case c;
	Plays plays = Plays::Synth;
	Opens opens = Opens::Synth;
	Root root = Root::Clip;
	std::string name = "SYNT000"; ///< the browsed instrument's name (the drum's, for a kit row)
	std::string dir = "SYNTHS";   ///< the browsed instrument's folder (the drum's path)
	std::string holder;           ///< a synth on another track holding this preset, or empty
	std::string hibernating;      ///< a hibernating synth of this preset, or empty
	std::string unsaved;          ///< a synth the song has under this name with no file, or empty
	std::string backed_up_synth;  ///< the clip's backed-up synth name (in SYNTHS), or empty
	bool shared = false;          ///< a second clip plays the browsed instrument
	bool has_note = false;        ///< the browsed clip holds a note
	size_t hold_after = 0;        ///< after this many steps the long-press timer fires once; 0 for never
	size_t unsettled = 0;         ///< the first this many steps leave the instrument load to run later
};

// --- the song ---------------------------------------------------------------------------------------

/// @brief A synth in the song on a session clip of its own, not the browsed one.
SoundInstrument* add_synth_track(fx::SongFixture& f, const std::string& name) {
	return fx::add_session_synth(f, name);
}

/// @brief The song a case runs over. Current for the case, put back after.
struct SongScope {
	fx::SongFixture song;
	Song* const saved = currentSong;
	SoundDrum* drum = nullptr;
	NoteRow* row = nullptr;
	int32_t row_index = 0;

	explicit SongScope(const CaseSpec& spec) {
		switch (spec.plays) {
		case Plays::Synth:
			song = fx::make_synth_song();
			break;
		case Plays::Kit:
			// A kit clip always has a row per drum: a kit with none is a state the app never makes.
			song = fx::make_kit_song();
			drum = fx::add_drum<SoundDrum>(song);
			break;
		case Plays::Midi:
			song = fx::make_midi_song();
			break;
		}
		if (spec.opens == Opens::SynthToRow) {
			deluge::edits::laneSettingFor(*drum, "name", deluge::serialization::Value::makeScalar(spec.name));
			drum->path = spec.dir;
			row = song.clip->getNoteRowForDrum(drum, &row_index);
			song.instrument->name = "KIT000";
			song.instrument->dirPath = "KITS";
		}
		else {
			song.instrument->name = spec.name;
			song.instrument->dirPath = spec.dir;
		}
		fx::activate(song);
		if (!spec.backed_up_synth.empty()) {
			song.clip->backedUpInstrumentName[static_cast<size_t>(OutputType::SYNTH)] = spec.backed_up_synth;
			song.clip->backedUpInstrumentDirPath[static_cast<size_t>(OutputType::SYNTH)] = "SYNTHS";
		}
		if (!spec.holder.empty()) {
			(void)add_synth_track(song, spec.holder);
		}
		if (!spec.unsaved.empty()) {
			add_synth_track(song, spec.unsaved)->mightExistOnCard = false;
		}
		if (!spec.hibernating.empty()) {
			ParamManagerForTimeline params;
			auto* sleeper =
			    static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
			sleeper->dirPath = "SYNTHS";
			sleeper->name = spec.hibernating;
			sleeper->setupAsDefaultSynth(&params);
			// A hibernating synth keeps its params backed up with the song, as one that lost its last clip does.
			song.song->live.param_backup.backUp(sleeper, nullptr, &params, true);
			song.song->addOutput(sleeper);
			song.song->moveInstrumentToHibernationList(sleeper);
		}
		if (spec.shared) {
			// A second clip on the browsed instrument, so a load changes the browsed clip's instrument alone.
			InstrumentClip* const other = fx::detail::make_session_clip(song.song);
			ParamManagerForTimeline params;
			(void)params.cloneParamCollectionsFrom(&song.clip->paramManager, false, true);
			other->setAudioInstrument(song.instrument, song.song, true, &params);
			song.song->setCurrentClip(song.clip);
		}
		if (spec.has_note) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, song.song, song.clip);
			ModelStackWithNoteRow* with_row = song.clip->getOrCreateNoteRowForYNote(60, stack);
			NoteRow* const note_row = with_row->getNoteRow();
			(void)note_row->notes.insertAt(0);
			note_row->notes[0].pos = 0;
			note_row->notes[0].setLength(24);
			note_row->notes[0].setVelocity(64);
		}
		fx::make_current(song.song);
	}
	~SongScope() { fx::make_current(saved); }
	SongScope(const SongScope&) = delete;
	SongScope& operator=(const SongScope&) = delete;
};

/// @return @p type's name in a digest.
std::string_view type_name(OutputType type) {
	switch (type) {
	case OutputType::SYNTH:
		return "synth";
	case OutputType::KIT:
		return "kit";
	case OutputType::MIDI_OUT:
		return "midi";
	case OutputType::CV:
		return "cv";
	case OutputType::AUDIO:
		return "audio";
	case OutputType::NONE:
		break;
	}
	return "none";
}

/// @return @p output as a digest names it: its type, folder and name.
std::string output_name(const Output* output) {
	if (output == nullptr) {
		return "none";
	}
	if (output->type == OutputType::AUDIO) {
		return "audio";
	}
	const auto* instrument = static_cast<const Instrument*>(output);
	return std::format("{} {}/{}", type_name(instrument->type), instrument->dirPath, instrument->name);
}

/// @return What the song holds after a step: the browsed clip's output, the song's outputs and hibernating
///         instruments, and the kit row's drum.
std::string song_digest(const SongScope& s) {
	std::string outputs;
	for (const Output* o = currentSong->live.media.first_output; o != nullptr; o = o->next) {
		outputs += (outputs.empty() ? "" : ", ") + output_name(o);
	}
	std::string hibernating;
	for (const Output* o = currentSong->live.media.first_hibernating_instrument; o != nullptr; o = o->next) {
		hibernating += (hibernating.empty() ? "" : ", ") + output_name(o);
	}
	std::string row;
	if (s.row != nullptr) {
		if (s.row->drum != nullptr && s.row->drum->type == DrumType::SOUND) {
			const auto* d = static_cast<const SoundDrum*>(s.row->drum);
			row = std::format("{}@{}", d->name(), d->path);
		}
		else {
			row = "none";
		}
	}
	return std::format("clip={} outputs=[{}] hibernating=[{}] row={}", output_name(s.song.clip->output), outputs,
	                   hibernating, row);
}

/// @return A step's popups as `diff::popups_text` gives them, then each error the step showed as `error <text>`: a load
///         browser's errors (USED, a file that will not load, FILE NOT SAVED) are what its loads answer.
std::string popups_and_errors(const std::vector<deluge::ui::scenes::spec::PopupEvent>& events) {
	std::string out = diff::popups_text(events);
	for (const deluge::ui::scenes::spec::PopupEvent& e : events) {
		if (e.kind == deluge::ui::scenes::spec::PopupEvent::Kind::ERROR_CODE) {
			out += "error " + e.text + '\n';
		}
	}
	return out;
}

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

/// @brief Legacy's full greyout (`PadLEDs::doGreyoutInstantly`'s 1 x 6500000), the shell's `kGreyoutAmountFull`.
constexpr int32_t kGreyoutFull = 6500000;

/// @brief The browser state a digest reads that `Browser` keeps to itself.
struct Peek : Browser {
	[[nodiscard]] static int32_t selected() { return fileIndexSelected; }
};

/// @return Which screen is up, as the digest names it.
std::string_view top_name() {
	UI* const ui = getCurrentUI();
	if (ui == &loadInstrumentPresetUI) {
		return "load";
	}
	if (ui == &deluge::gui::context_menu::loadInstrumentPreset) {
		return "clone_menu";
	}
	return "none";
}

deluge::hid::Button legacy_button(ButtonId b) {
	using namespace deluge::hid::button;
	switch (b) {
	case ButtonId::SelectEnc:
		return SELECT_ENC;
	case ButtonId::Load:
		return LOAD;
	case ButtonId::Shift:
		return SHIFT;
	case ButtonId::Synth:
		return SYNTH;
	case ButtonId::Kit:
		return KIT;
	case ButtonId::Midi:
		return MIDI;
	case ButtonId::Cv:
		return CV;
	case ButtonId::XEnc:
		return X_ENC;
	case ButtonId::Back:
	default:
		return BACK;
	}
}

/// @return @p opens's output type.
OutputType opened_type(Opens opens) {
	switch (opens) {
	case Opens::Kit:
		return OutputType::KIT;
	case Opens::Midi:
		return OutputType::MIDI_OUT;
	case Opens::Synth:
	case Opens::SynthToRow:
		break;
	}
	return OutputType::SYNTH;
}

/// @brief The legacy load browser, opened over the case's root view as its opener opens it.
class LegacySide final : public diff::Side {
public:
	LegacySide(const CaseSpec& spec, SongScope& song) : spec_(spec), song_(song) {}
	~LegacySide() override {
		deluge::gui::instrumentLoad.cancelBrowserLoads();
		settle(true);
		nullifyUIs();
		currentUIMode = UI_MODE_NONE;
	}
	LegacySide(const LegacySide&) = delete;
	LegacySide& operator=(const LegacySide&) = delete;

	void enter() override {
		steps_ = 0;
		nullifyUIs();
		currentUIMode = UI_MODE_NONE;
		switch (spec_.root) {
		case Root::Clip:
			setRootUILowLevel(&instrumentClipView);
			break;
		case Root::Session:
			setRootUILowLevel(&sessionView);
			break;
		case Root::Arranger:
			setRootUILowLevel(&arrangerView);
			break;
		}
		for (const LedName& l : kLeds) {
			indicator_leds::stopLedBlinking(l.led);
			indicator_leds::setLedState(l.led, false);
		}
		if (spec_.opens == Opens::SynthToRow) {
			loadInstrumentPresetUI.setupLoadSynthToKit(song_.song.instrument, song_.song.clip, song_.drum, song_.row,
			                                           song_.row_index);
		}
		else {
			loadInstrumentPresetUI.setupLoadInstrument(opened_type(spec_.opens), song_.song.instrument,
			                                           spec_.root == Root::Clip ? song_.song.clip : nullptr);
		}
		(void)openUI(&loadInstrumentPresetUI);
		settle(true);
	}

	void feed(const diff::Step& s, uint32_t /*at_ms*/) override {
		++steps_;
		UI* const ui = getCurrentUI();
		switch (s.kind) {
		case diff::Step::Kind::Button:
			(void)Buttons::buttonAction(legacy_button(s.button), s.down);
			break;
		case diff::Step::Kind::Pad:
			(void)ui->padAction(s.x, s.y, s.down ? 64 : 0);
			break;
		case diff::Step::Kind::Encoder:
			if (s.encoder == EncoderRole::Select) {
				ui->selectEncoderAction(static_cast<int8_t>(s.detents));
			}
			else if (s.encoder == EncoderRole::Horizontal) {
				(void)ui->horizontalEncoderAction(s.detents);
			}
			else if (s.encoder == EncoderRole::Vertical) {
				(void)ui->verticalEncoderAction(s.detents);
			}
			break;
		}
		if (spec_.hold_after != 0 && steps_ == spec_.hold_after) {
			(void)getCurrentUI()->timerCallback();
		}
		settle(steps_ > spec_.unsettled);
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
		// A closed browser has no folder, text or selection: the frame carries what the step left in the song.
		f.model = top == "none" ? fx::browser_digest(top, song_digest(song_), legacy_leds(), "", "", -1)
		                        : fx::browser_digest(top, song_digest(song_), legacy_leds(), Browser::currentDir,
		                                             QwertyUI::enteredText, Peek::selected());
		f.popups = popups_and_errors(popups_.events());
		popups_.clear();
		return f;
	}

private:
	/// @brief Run the listing's ticks, and with @p loads the instrument load's job, until both are idle.
	static void settle(bool loads) {
		for (int32_t i = 0; i < 20000; ++i) {
			bool busy = false;
			if (Browser::isListingInProgress()) {
				getCurrentUI()->graphicsRoutine();
				busy = true;
			}
			if (loads && deluge::gui::instrumentLoad.inFlight()) {
				deluge::gui::instrumentLoad.routine();
				busy = true;
			}
			if (!busy) {
				return;
			}
		}
	}

	const CaseSpec& spec_;
	SongScope& song_;
	PopupCapture popups_;
	size_t steps_ = 0;
};

// --- the scene's side -----------------------------------------------------------------------------

constexpr std::array<std::string_view, 12> kLedNames{
    "LOAD", "SAVE", "BACK",         "KEYBOARD",  "SYNTH",      "KIT",
    "MIDI", "CV",   "SESSION_VIEW", "CLIP_VIEW", "SCALE_MODE", "CROSS_SCREEN_EDIT",
};

/// @return The LEDs as the digest lists them, from the browser's frame and, when a menu is up, the menu's over it.
std::string scene_leds(bool menu_up) {
	deluge::ui::widgets::core::LedFrame frame;
	pl::preset_load_scene().leds(frame);
	if (menu_up) {
		cm::context_menu_scene().leds(frame);
	}
	static constexpr std::array kIds{ButtonId::Load,    ButtonId::Save, ButtonId::Back,  ButtonId::Keyboard,
	                                 ButtonId::Synth,   ButtonId::Kit,  ButtonId::Midi,  ButtonId::Cv,
	                                 ButtonId::Session, ButtonId::Clip, ButtonId::Scale, ButtonId::CrossScreen};
	static_assert(kIds.size() == kLedNames.size(), "one button per digest LED");
	std::string out;
	for (size_t i = 0; i < kLedNames.size(); i++) {
		// An LED the browser leaves alone is the view's beneath, as legacy lit it.
		const LedName& l = kLeds[i];
		const bool blinking = indicator_leds::getLedBlinkerIndex(l.led) != 255;
		std::string_view state =
		    blinking ? "blink" : (indicator_leds::ledStates[static_cast<uint8_t>(l.led)] ? "on" : "off");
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
		out += std::format("{}={}", kLedNames[i], state);
	}
	return out;
}

/// @brief What stands for the guest on legacy's UI stack while the scene is up, as `ShellHostUI` does on the device:
///        the view beneath is no longer the top UI, and gets its focus back when the guest goes.
class GuestStandIn final : public UI {
public:
	UIType getUIType() override { return UIType::SHELL_HOST; }
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& /*canvas*/) override {}
};
GuestStandIn g_guest;

/// @brief The load browser on a shell over the fake surfaces, loading through the host's preset loader bound as the
///        case's opener binds it. The view beneath is legacy's, as on the device: it draws the sidebar.
class SceneSide final : public diff::Side {
public:
	SceneSide(const CaseSpec& spec, SongScope& song) : spec_(spec), song_(song) {}
	~SceneSide() override {
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
		deluge::gui::instrumentLoad.cancelBrowserLoads();
		settle_loads();
		nullifyUIs();
	}
	SceneSide(const SceneSide&) = delete;
	SceneSide& operator=(const SceneSide&) = delete;

	void enter() override {
		steps_ = 0;
		offset_ms_ = 0;
		drain_notices(); // what an earlier case left in the queue
		popups_.clear();
		nullifyUIs();
		switch (spec_.root) {
		case Root::Clip:
			setRootUILowLevel(&instrumentClipView);
			break;
		case Root::Session:
			setRootUILowLevel(&sessionView);
			break;
		case Root::Arranger:
			setRootUILowLevel(&arrangerView);
			break;
		}
		for (const LedName& l : kLeds) {
			indicator_leds::stopLedBlinking(l.led);
			indicator_leds::setLedState(l.led, false);
		}
		if (spec_.opens == Opens::SynthToRow) {
			deluge::gui::shell_host::bind_preset_load_kit_row(song_.song.instrument, song_.song.clip, song_.drum,
			                                                  song_.row, song_.row_index);
		}
		else {
			deluge::gui::shell_host::bind_preset_load_instrument(opened_type(spec_.opens), song_.song.instrument,
			                                                     spec_.root == Root::Clip ? song_.song.clip : nullptr);
		}
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.catalogue = &deluge::gui::shell_host::catalogue();
		ctx.ports.preset_load = &deluge::gui::shell_host::preset_load();
		ctx.ports.favourites = &deluge::gui::shell_host::favourites();
		ctx.ports.card_actions = &cards_;
		pl::preset_load_scene().open(ctx);
		(void)openUI(&g_guest);
		shell_.init(deluge::ui::shell::SceneId{pl::kPresetLoadSceneKind, 0});
		settle(0);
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
			offset_ms_ += deluge::ui::scenes::browser::kLongPressMs + 1;
			shell_.tick(at_ms + offset_ms_);
			drain_notices();
			lift_popup();
		}
		if (steps_ > spec_.unsettled) {
			settle(at_ms + offset_ms_);
		}
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		shell_.tick(at_ms + offset_ms_);
		drain_notices();
		lift_popup();
		shell_.tick(at_ms + offset_ms_);
		// The scene closed: the guest goes, and the view beneath has its focus back.
		if (shell_.stack().depth() == 0 && isUIOpen(&g_guest)) {
			g_guest.close();
		}
		diff::Frame f;
		const std::string_view top = top_name();
		if (top != "none") {
			f.oled = fake_.pbm(0);
			// The device's pads: the browser's main pads, and the sidebar as the view beneath draws it, under the
			// browser's greyout.
			const deluge::ui::gfx::grid::PadGrid& g = fake_.grid().grid();
			const deluge::ui::widgets::grid::GreyoutMask mask = pl::preset_load_scene().greyout_mask();
			for (size_t y = 0; y < diff::Mask::kRows; ++y) {
				for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
					if (x < kDisplayWidth) {
						const auto c = g.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
						f.pads[y][x] = {c.r, c.g, c.b};
						continue;
					}
					RGB c = PadLEDs::image[y][x];
					if (((mask.cols >> (diff::Mask::kColumns - 1 - x)) & 1U) != 0 || ((mask.rows >> y) & 1U) != 0) {
						c = c.greyOut(kGreyoutFull);
					}
					f.pads[y][x] = {.r = c.r, .g = c.g, .b = c.b};
				}
			}
		}
		const pl::PresetLoadScene& scene = pl::preset_load_scene();
		f.model = top == "none" ? fx::browser_digest(top, song_digest(song_), legacy_leds(), "", "", -1)
		                        : fx::browser_digest(top, song_digest(song_), scene_leds(top != "load"),
		                                             scene.current_dir(), scene.entered_text(), scene.file_index());
		f.popups = popups_and_errors(popups_.events());
		popups_.clear();
		return f;
	}

private:
	/// @brief Run the instrument load's job, ticking the shell between passes, until nothing is out.
	void settle(uint32_t now) {
		for (int32_t i = 0; i < 2000; ++i) {
			const bool loading = deluge::gui::instrumentLoad.inFlight();
			if (loading) {
				deluge::gui::instrumentLoad.routine();
			}
			shell_.tick(now);
			drain_notices();
			lift_popup();
			if (!loading && !deluge::gui::instrumentLoad.inFlight()) {
				return;
			}
		}
	}
	static void settle_loads() {
		for (int32_t i = 0; i < 20000 && deluge::gui::instrumentLoad.inFlight(); ++i) {
			deluge::gui::instrumentLoad.routine();
		}
	}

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
		if (top.kind() == pl::kPresetLoadSceneKind) {
			return "load";
		}
		if (top.kind() == cm::kContextMenuSceneKind) {
			return cm::context_menu_scene().descriptor_id() == cm::DescriptorId::LoadPreset ? "clone_menu" : "menu";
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

/// The synths' folder lists BASS, BASS_2, BROKEN, LEADS, SYNT000, SYNT001, SYNT002 (and the song's unsaved ZED last);
/// a synth case starts on SYNT000.
constexpr uint8_t kMuteColumn = 16;
constexpr uint8_t kAuditionColumn = 17;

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

		// Opening, then BACK at the top: on the clip's own preset; on the clip's backed-up synth; a kit over an empty
		// synth clip (the default folder); a MIDI preset; from the arranger and from session (no clip).
		click(s, ButtonId::Back);
		add("synth_open_same", s);
		{
			CaseSpec& k = add("synth_open_backed_up", s);
			k.plays = Plays::Kit;
			k.name = "KIT000";
			k.dir = "KITS";
			k.backed_up_synth = "BASS";
		}
		add("kit_open_default", s).opens = Opens::Kit;
		{
			CaseSpec& m = add("midi_open", s);
			m.plays = Plays::Midi;
			m.opens = Opens::Midi;
			m.name = "MIDI000";
			m.dir = "MIDI";
		}
		s.clear();

		// Scrolling: each turn loads where it lands; one turn on a fast scroll; onto the song's own unsaved synth; onto
		// a preset another track plays; onto a hibernating one; onto a broken file, past the folder.
		turn(s, EncoderRole::Select, 1);
		turn(s, EncoderRole::Select, 1);
		add("synth_scroll", s);
		turn(s, EncoderRole::Select, 1);
		add("synth_scroll_fast", s).unsettled = 2;
		add("synth_scroll_song", s).unsaved = "ZED";
		s.clear();
		turn(s, EncoderRole::Select, 1);
		add("synth_scroll_used", s).holder = "SYNT001";
		add("synth_scroll_hibernating", s).hibernating = "SYNT001";
		s.clear();
		turn(s, EncoderRole::Select, -1);
		turn(s, EncoderRole::Select, -1);
		add("synth_scroll_broken", s);
		s.clear();

		// BACK: dropping a load still out; up a folder; out, putting the clip's preset back (over a clip view, from
		// session, from the arranger); the mute column's revert.
		turn(s, EncoderRole::Select, 1);
		click(s, ButtonId::Back);
		add("synth_back_cancel", s).unsettled = 1;
		add("synth_back_out_revert", s);
		add("session_back_out_revert", s).root = Root::Session;
		add("arranger_back_out_revert", s).root = Root::Arranger;
		s.clear();
		turn(s, EncoderRole::Select, -1);
		click(s, ButtonId::SelectEnc);
		click(s, ButtonId::Back);
		add("synth_back_up", s);
		s.clear();
		turn(s, EncoderRole::Select, 1);
		tap(s, kMuteColumn, 0);
		add("synth_mute_revert", s);
		s.clear();

		// Select: commit and close; into a folder.
		turn(s, EncoderRole::Select, 1);
		click(s, ButtonId::SelectEnc);
		add("synth_commit", s);
		s.clear();
		turn(s, EncoderRole::Select, -1);
		click(s, ButtonId::SelectEnc);
		add("synth_commit_folder", s);
		s.clear();

		// The type keys: to a kit over an empty clip, refused over a clip with a note; to MIDI; to CV.
		click(s, ButtonId::Kit);
		add("synth_to_kit", s);
		add("synth_to_kit_refused", s).has_note = true;
		s.clear();
		click(s, ButtonId::Midi);
		// D223: legacy loads a switched type's first preset twice, the first copy left hibernating; the scene once.
		add("synth_to_midi", s).c.mask.model_d_row = 223;
		s.clear();
		click(s, ButtonId::Cv);
		add("synth_to_cv", s);
		add("session_to_cv", s).root = Root::Session;
		s.clear();

		// The long press: the LOAD PRESET menu and CLONE; on the song's unsaved synth; on a folder.
		turn(s, EncoderRole::Select, 1);
		s.push_back(diff::Step::press(ButtonId::SelectEnc, true));
		s.push_back(diff::Step::press(ButtonId::SelectEnc, false));
		click(s, ButtonId::SelectEnc);
		add("synth_long_press_clone", s).hold_after = 2;
		s.clear();
		for (int i = 0; i < 3; ++i) {
			turn(s, EncoderRole::Select, 1);
		}
		s.push_back(diff::Step::press(ButtonId::SelectEnc, true));
		s.push_back(diff::Step::press(ButtonId::SelectEnc, false));
		{
			CaseSpec& u = add("synth_long_press_unsaved", s);
			u.unsaved = "ZED";
			u.hold_after = 4;
		}
		s.clear();
		turn(s, EncoderRole::Select, -1);
		s.push_back(diff::Step::press(ButtonId::SelectEnc, true));
		s.push_back(diff::Step::press(ButtonId::SelectEnc, false));
		add("synth_long_press_folder", s).hold_after = 2;
		s.clear();

		// A synth into a kit row: a turn loads into the row; SELECT keeps it.
		turn(s, EncoderRole::Select, 1);
		{
			CaseSpec& r = add("kit_row_load", s);
			r.plays = Plays::Kit;
			r.opens = Opens::SynthToRow;
			r.name = "SYNT000";
		}
		click(s, ButtonId::SelectEnc);
		{
			CaseSpec& r = add("kit_row_commit", s);
			r.plays = Plays::Kit;
			r.opens = Opens::SynthToRow;
			r.name = "SYNT000";
		}
		s.clear();

		// Over a clip view: the audition column is the view's; the vertical encoder is the view's, the browser's with
		// SHIFT; an audition press after a failed load shows its error.
		tap(s, kAuditionColumn, 0);
		add("clip_audition", s);
		s.clear();
		turn(s, EncoderRole::Vertical, 1);
		add("clip_encoder", s);
		s.clear();
		s.push_back(diff::Step::press(ButtonId::Shift, true));
		turn(s, EncoderRole::Vertical, 1);
		s.push_back(diff::Step::press(ButtonId::Shift, false));
		add("clip_encoder_shift", s);
		s.clear();
		turn(s, EncoderRole::Select, -1);
		turn(s, EncoderRole::Select, -1);
		tap(s, kAuditionColumn, 0);
		add("clip_audition_error", s);
		s.clear();

		// Revert after a session both changed the clip's instrument (it shared it) and replaced the whole instrument.
		turn(s, EncoderRole::Select, 1);
		turn(s, EncoderRole::Select, 1);
		click(s, ButtonId::Back);
		add("synth_revert_both", s).shared = true;
		return v;
	}();
	return all;
}

} // namespace

// clang-format off
describe preset_load_differential_body("the preset load browser against legacy's", $ {
	it("records legacy's frames for every case: written when PRESET_LOAD_ORACLE_OUT names a directory, else matching the files", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		fx::write_load_presets();
		const char* const out_dir = std::getenv("PRESET_LOAD_ORACLE_OUT");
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
				const std::filesystem::path path = fx::preset_load_oracle_dir() / diff::frozen_file_name(spec.c.name);
				std::ifstream file{path, std::ios::binary};
				const std::string frozen{std::istreambuf_iterator<char>{file}, {}};
				expect(frozen).to_equal(text, spec.c.name + " is what legacy recorded");
			}
		}
	});

	it("draws and does what legacy's load browser did, for every case", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		fx::write_load_presets();
		for (const CaseSpec& spec : cases()) {
			const std::optional<std::string> text =
			    diff::read_file(fx::preset_load_oracle_dir() / diff::frozen_file_name(spec.c.name));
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
			const std::filesystem::path path = fx::preset_load_oracle_dir() / diff::frozen_file_name(spec.c.name);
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

DELUGE_SPEC(preset_load_differential_spec, preset_load_differential_body)
