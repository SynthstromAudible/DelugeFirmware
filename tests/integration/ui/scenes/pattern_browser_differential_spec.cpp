/// @file
/// @brief The pattern and MIDI device browsers against legacy's own.
///
/// Legacy's side is frozen (`tests/golden/ui/pattern_browser_oracle/`): each case makes a song whose current clip
/// holds what the case needs, opens one of the four legacy browsers as the clip view's gesture does, plays the case's
/// steps, and records the OLED page, the pads as they are sent, the popups and errors, the browser's digest and the
/// model's (`support/pattern_browser_answers.h`) after each. Reads and saves run for real, off
/// `tests/fixtures/card-pattern.card`, whose patterns and definitions the setup writes once. The freezer writes the
/// files only when `PATTERN_BROWSER_ORACLE_OUT` names a directory.
///
/// UI timers never fire in this harness, so the side drives what they would: the listing's ticks, the pattern read's
/// and the instrument load's jobs and the save job after every step, and the long-press timer once where a case holds
/// a button.

#include "support/board_buttons.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/mocks/fake_surfaces.h"
#include "support/pattern_browser_answers.h"
#include "support/popup_capture.h"
#include "support/song_browser_answers.h"
#include "support/song_fixture.h"

#include "base/notify/notice_queue.h"
#include "definitions_cxx.hpp"
#include "fakes.h"
#include "gui/context_menu/delete_file.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/browser/browser.h"
#include "gui/ui/browser_host.h"
#include "gui/ui/load/instrument_load.h"
#include "gui/ui/load/load_pattern_ui.h"
#include "gui/ui/load/pattern_loader.h"
#include "gui/ui/load_browsers.h"
#include "gui/ui/save/document_jobs.h"
#include "gui/ui/save/save_job.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/led/indicator_leds.h"
#include "hid/led/pad_leds.h"
#include "io/file.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "storage/storage_manager.h"
#include "ui/scenes/browser/browser_scene.h"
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

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/spec_main.h"

namespace {

namespace diff = deluge::ui::test::differential;
namespace fx = deluge::ui::scenes::spec;
namespace sv = deluge::ui::scenes::save;
namespace cm = deluge::ui::scenes::context_menu;
namespace br = deluge::ui::scenes::browser;
using deluge::ui::scenes::spec::PopupCapture;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief What the current clip plays.
enum class Plays : uint8_t { Synth, Kit, Midi };
/// @brief Which browser the case opens.
enum class Opens : uint8_t { LoadPattern, SavePattern, LoadMidi, SaveMidi };
/// @brief How the pattern load pastes: as the clip view's LOAD + X picks it with nothing, CROSS SCREEN or SCALE held.
enum class Mode : uint8_t { Plain, NoOverwrite, NoScaling };

/// @brief One case: its steps, the song it runs over and how the browser is opened.
struct CaseSpec {
	diff::Case c;
	Plays plays = Plays::Synth;
	Opens opens = Opens::LoadPattern;
	Mode mode = Mode::Plain;
	bool affect_entire = true; ///< a kit clip: the whole kit's pattern, or only the selected drum's
	bool linked = true;        ///< a MIDI clip: its track is linked to `MIDI_DEVICES/DEFINITION/DEV001.XML`, not the
	                           ///< folder's first file, so where the browser lands shows which it searched for
	std::string folder;        ///< the folder whose files the model digest lists
	size_t hold_after = 0;     ///< after this many steps the long-press timer fires once; 0 for never
};

constexpr std::string_view kMelodic = "PATTERNS/MELODIC";
constexpr std::string_view kKitPatterns = "PATTERNS/RHYTHMIC/KIT";
constexpr std::string_view kDrumPatterns = "PATTERNS/RHYTHMIC/DRUM";
constexpr std::string_view kDefinitions = "MIDI_DEVICES/DEFINITION";
/// The note the browsed clip holds before any paste, distinct from every pattern's.
constexpr int32_t kOwnNotePos = 12;

// --- notes --------------------------------------------------------------------------------------------

/// @brief Put a note of @p length at @p pos on the clip's row for @p y_note (a melodic clip).
void add_note(InstrumentClip* clip, int32_t y_note, int32_t pos, int32_t length) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, clip);
	ModelStackWithNoteRow* with_row = clip->getOrCreateNoteRowForYNote(y_note, stack);
	NoteRow* const row = with_row->getNoteRow();
	const auto i = row->notes.insertSorted(pos);
	if (!i.has_value()) {
		return;
	}
	row->notes[*i].setLength(length);
	row->notes[*i].setVelocity(64);
}

/// @brief Put a note of @p length at @p pos on @p drum's row.
void add_drum_note(InstrumentClip* clip, Drum* drum, int32_t pos, int32_t length) {
	int32_t index = 0;
	NoteRow* const row = clip->getNoteRowForDrum(drum, &index);
	const auto i = row->notes.insertSorted(pos);
	if (!i.has_value()) {
		return;
	}
	row->notes[*i].setLength(length);
	row->notes[*i].setVelocity(64);
}

/// @brief Remove every note from @p clip, as the clip's CLEAR gesture does.
void clear_notes(InstrumentClip* clip) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, clip);
	clip->clear(nullptr, stack, /*clearAutomation=*/false, /*clearSequenceAndMPE=*/true);
}

/// @return Every note of @p clip, `y:pos+len@vel`, in row order.
std::string notes_of(InstrumentClip* clip) {
	std::string out;
	for (NoteRow& row : clip->noteRows) {
		for (Note& note : row.notes) {
			out += std::format("{}{}:{}+{}@{}", out.empty() ? "" : " ", row.y(), note.pos, note.getLength(),
			                   note.getVelocity());
		}
	}
	return out.empty() ? "-" : out;
}

// --- the card -------------------------------------------------------------------------------------------

/// @brief Write the document @p body serialises as @p path, replacing one there.
void write_document(const std::string& path, const std::function<void(Serializer&)>& body) {
	(void)deluge::io::unlink(path);
	if (StorageManager::createXMLFile(path.c_str(), smSerializer, /*mayOverwrite=*/true, /*displayErrors=*/false)
	    != Error::NONE) {
		return;
	}
	body(GetSerializer());
	(void)GetSerializer().closeFileAfterWriting(path.c_str(), nullptr, nullptr);
}

/// @brief Remove every file in @p folder but the fixture card's own `ZBROKEN.XML`: what an earlier case saved, and
///        what the setup writes again.
void empty_folder(std::string_view folder) {
	std::vector<std::string> files;
	{
		auto dir = deluge::io::Directory::open(folder);
		if (!dir.has_value()) {
			return;
		}
		for (;;) {
			const auto entry = dir->read();
			if (!entry.has_value() || !entry->has_value()) {
				break;
			}
			const DelugeDirEntry& e = **entry;
			if (!e.is_directory && std::string_view{e.name} != "ZBROKEN.XML") {
				files.push_back(std::format("{}/{}", folder, e.name));
			}
		}
	}
	for (const std::string& f : files) {
		(void)deluge::io::unlink(f);
	}
}

/// @brief Write the patterns and definitions every case browses: three melodic patterns (one in a folder), a kit's
///        and a drum's, and two device definitions. Anything else a case left in their folders is removed first.
void write_card() {
	for (const std::string& folder :
	     {std::string{kMelodic}, std::format("{}/ZGROOVES", kMelodic), std::string{kKitPatterns},
	      std::string{kDrumPatterns}, std::string{kDefinitions}}) {
		empty_folder(folder);
	}
	Song* const saved = currentSong;
	UI* const saved_root = getRootUI();
	{
		fx::SongFixture synth = fx::make_synth_song();
		fx::make_current(synth.song);
		setRootUILowLevel(&instrumentClipView);
		const auto pattern = [&](std::string_view dir, std::string_view name, int32_t pos) {
			clear_notes(synth.clip);
			add_note(synth.clip, 60, pos, 24);
			add_note(synth.clip, 64, pos + 48, 12);
			write_document(std::format("{}/{}.XML", dir, name),
			               [](Serializer& w) { instrumentClipView.copyNotesToFile(w, false); });
		};
		pattern(kMelodic, "PAT000", 0);
		pattern(kMelodic, "PAT001", 24);
		pattern(std::format("{}/ZGROOVES", kMelodic), "PAT002", 72);
	}
	{
		fx::SongFixture kit = fx::make_kit_song();
		SoundDrum* const drum = fx::add_drum<SoundDrum>(kit);
		fx::make_current(kit.song);
		setRootUILowLevel(&instrumentClipView);
		add_drum_note(kit.clip, drum, 0, 6);
		add_drum_note(kit.clip, drum, 48, 6);
		kit.clip->affectEntire = true;
		write_document(std::format("{}/KPAT000.XML", kKitPatterns),
		               [](Serializer& w) { instrumentClipView.copyNotesToFile(w, false); });
		kit.clip->affectEntire = false;
		write_document(std::format("{}/DPAT000.XML", kDrumPatterns),
		               [](Serializer& w) { instrumentClipView.copyNotesToFile(w, true); });
	}
	{
		fx::SongFixture midi = fx::make_midi_song();
		fx::make_current(midi.song);
		auto* const instrument = static_cast<MIDIInstrument*>(midi.instrument);
		for (std::string_view name : {"DEV000", "DEV001"}) {
			write_document(std::format("{}/{}.XML", kDefinitions, name),
			               [&](Serializer& w) { instrument->writeDeviceDefinitionFile(w, false); });
		}
	}
	fx::make_current(saved);
	if (saved_root != nullptr) {
		setRootUILowLevel(saved_root);
	}
}

/// @return The files and folders @p folder holds, `name:size` (a folder `name/`), sorted.
std::string folder_digest(const std::string& folder) {
	if (folder.empty()) {
		return "-";
	}
	std::vector<std::string> names;
	auto dir = deluge::io::Directory::open(folder);
	if (!dir.has_value()) {
		return "unreadable";
	}
	for (;;) {
		const auto entry = dir->read();
		if (!entry.has_value() || !entry->has_value()) {
			break;
		}
		const DelugeDirEntry& e = **entry;
		if (e.is_hidden || e.is_system) {
			continue;
		}
		names.push_back(e.is_directory ? std::format("{}/", e.name) : std::format("{}:{}", e.name, e.size));
	}
	std::ranges::sort(names);
	std::string out;
	for (const std::string& n : names) {
		out += (out.empty() ? "" : " ") + n;
	}
	return out.empty() ? "empty" : out;
}

// --- the song -------------------------------------------------------------------------------------------

/// @brief The song a case runs over, current for the case and put back after: the clip holds one note of its own.
struct SongScope {
	fx::SongFixture song;
	Song* const saved = currentSong;
	SoundDrum* drum = nullptr;

	explicit SongScope(const CaseSpec& spec) {
		switch (spec.plays) {
		case Plays::Synth:
			song = fx::make_synth_song();
			break;
		case Plays::Kit:
			song = fx::make_kit_song();
			drum = fx::add_drum<SoundDrum>(song);
			song.clip->affectEntire = spec.affect_entire;
			break;
		case Plays::Midi:
			song = fx::make_midi_song();
			if (spec.linked) {
				// Linked as the app links a track: through its setting, which the model's record and the instrument
				// both hold.
				deluge::edits::trackSettingFor(
				    *song.instrument, "deviceDefinitionFileName",
				    deluge::serialization::Value::makeScalar(std::format("{}/DEV001.XML", kDefinitions)));
			}
			break;
		}
		fx::make_current(song.song);
		if (drum != nullptr) {
			add_drum_note(song.clip, drum, kOwnNotePos, 6);
		}
		else if (spec.plays == Plays::Synth) {
			add_note(song.clip, 62, kOwnNotePos, 12);
		}
		actionLogger.deleteAllLogs();
	}
	~SongScope() {
		actionLogger.deleteAllLogs();
		fx::make_current(saved);
	}
	SongScope(const SongScope&) = delete;
	SongScope& operator=(const SongScope&) = delete;
};

/// @return What the model holds after a step: the clip's notes, the undo log's newest action, the MIDI track's linked
///         definition and the visit's folder.
std::string model_digest(const CaseSpec& spec, const SongScope& s) {
	const Action* const top = actionLogger.firstAction[BEFORE];
	const std::string undo = top != nullptr ? std::format("{}", std::to_underlying(top->type)) : std::string{"-"};
	std::string linked = "-";
	if (s.song.clip->output->type == OutputType::MIDI_OUT) {
		const std::string& file = static_cast<const MIDIInstrument*>(s.song.clip->output)->deviceDefinitionFileName;
		linked = file.empty() ? std::string{"none"} : file;
	}
	return std::format("notes=[{}] undo={} linked={} folder=[{}]", notes_of(s.song.clip), undo, linked,
	                   folder_digest(spec.folder));
}

/// @return The digest of a frame with the browser closed: the model alone.
std::string closed_digest(const CaseSpec& spec, const SongScope& s) {
	return fx::browser_digest("none", model_digest(spec, s), "", "", "", -1);
}

/// @return A step's popups as `diff::popups_text` gives them, then each error the step showed as `error <text>`.
std::string popups_and_errors(const std::vector<deluge::ui::scenes::spec::PopupEvent>& events) {
	std::string out = diff::popups_text(events);
	for (const deluge::ui::scenes::spec::PopupEvent& e : events) {
		if (e.kind == deluge::ui::scenes::spec::PopupEvent::Kind::ERROR_CODE) {
			out += "error " + e.text + '\n';
		}
	}
	return out;
}

// --- legacy's side --------------------------------------------------------------------------------------

struct LedName {
	IndicatorLED led;
	std::string_view name;
};
constexpr std::array kLeds{
    LedName{IndicatorLED::LOAD, "LOAD"},
    LedName{IndicatorLED::SAVE, "SAVE"},
    LedName{IndicatorLED::BACK, "BACK"},
    LedName{IndicatorLED::PLAY, "PLAY"},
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
	if (ui == &loadPatternUI) {
		return "load_pattern";
	}
	if (ui == &deluge::gui::context_menu::deleteFile) {
		return "delete_menu";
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
	case ButtonId::Save:
		return SAVE;
	case ButtonId::Shift:
		return SHIFT;
	case ButtonId::Play:
		return PLAY;
	case ButtonId::XEnc:
		return X_ENC;
	case ButtonId::Back:
	default:
		return BACK;
	}
}

/// @brief One of the legacy load browsers, opened over the clip view as the clip view's gesture opens it.
class LegacySide final : public diff::Side {
public:
	LegacySide(const CaseSpec& spec, SongScope& song) : spec_(spec), song_(song) {}
	~LegacySide() override {
		settle(true);
		// Whatever the case left up is closed as the user would close it, so no listing or typed name carries into the
		// next case: a menu first, then the browser beneath (`Browser::close` empties its listing).
		for (int32_t i = 0; i < 4 && top_name() != "none"; ++i) {
			UI* const ui = getCurrentUI();
			if (ui == &loadPatternUI) {
				loadPatternUI.close();
			}
			else {
				ui->close();
			}
			settle(true);
		}
		nullifyUIs();
		currentUIMode = UI_MODE_NONE;
	}
	LegacySide(const LegacySide&) = delete;
	LegacySide& operator=(const LegacySide&) = delete;

	void enter() override {
		steps_ = 0;
		nullifyUIs();
		currentUIMode = UI_MODE_NONE;
		setRootUILowLevel(&instrumentClipView);
		for (const LedName& l : kLeds) {
			indicator_leds::stopLedBlinking(l.led);
			indicator_leds::setLedState(l.led, false);
		}
		switch (spec_.opens) {
		case Opens::LoadPattern:
			// `InstrumentClipMinder::buttonAction`'s LOAD + X: the browser opens, then its paste mode is set up while
			// the opening listing is still out.
			if (openUI(&loadPatternUI)) {
				switch (spec_.mode) {
				case Mode::Plain:
					loadPatternUI.setupLoadPatternUI();
					break;
				case Mode::NoOverwrite:
					loadPatternUI.setupLoadPatternUI(false, false);
					break;
				case Mode::NoScaling:
					loadPatternUI.setupLoadPatternUI(true, true);
					break;
				}
			}
			break;
		case Opens::LoadMidi:
		case Opens::SavePattern:
		case Opens::SaveMidi:
			// The scenes' cases: `SaveSide` and `MidiLoadSide`.
			break;
		}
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
		settle(true);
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
		// A closed browser's frame is the model alone: what legacy leaves in its browser state and the view's LEDs
		// after it closes is no browser's.
		f.model = top == "none" ? closed_digest(spec_, song_)
		                        : fx::browser_digest(top, model_digest(spec_, song_), legacy_leds(),
		                                             Browser::currentDir, QwertyUI::enteredText, Peek::selected());
		f.popups = popups_and_errors(popups_.events());
		popups_.clear();
		return f;
	}

private:
	/// @brief Run the listing's ticks, and with @p jobs the pattern read's, the instrument load's and the save job,
	///        until all are idle.
	static void settle(bool jobs) {
		for (int32_t i = 0; i < 20000; ++i) {
			bool busy = false;
			if (Browser::isListingInProgress()) {
				getCurrentUI()->graphicsRoutine();
				busy = true;
			}
			if (jobs && deluge::gui::patternLoader.inFlight()) {
				deluge::gui::patternLoader.routine();
				busy = true;
			}
			if (jobs && deluge::gui::instrumentLoad.inFlight()) {
				deluge::gui::instrumentLoad.routine();
				busy = true;
			}
			if (jobs && deluge::gui::save::anySaveInFlight()) {
				deluge::gui::save::saveRoutine();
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

// --- the scenes' side ---------------------------------------------------------------------------------

/// @return Whether a case opens a scene (a save row, or the file browser's MIDI device definition row), compared
///         against the frozen files rather than recorded from legacy.
[[nodiscard]] bool on_scene(Opens opens) {
	return opens == Opens::SavePattern || opens == Opens::SaveMidi || opens == Opens::LoadMidi;
}

/// @return The save row a case opens, from the clip it runs over.
sv::SaveTarget save_row(const CaseSpec& spec) {
	if (spec.opens == Opens::SaveMidi) {
		return sv::SaveTarget::MidiDevice;
	}
	if (spec.plays == Plays::Kit) {
		return spec.affect_entire ? sv::SaveTarget::KitPattern : sv::SaveTarget::DrumPattern;
	}
	return sv::SaveTarget::MelodicPattern;
}

/// @brief A scene on a shell over the fake surfaces, over the clip view, with the app's jobs run as the device runs
///        them: the save job, the instrument load and the browser host's answers. A subclass opens its scene and names
///        what is up.
class ShellSide : public diff::Side {
public:
	ShellSide(const CaseSpec& spec, SongScope& song) : spec_(spec), song_(song) {}
	~ShellSide() override {
		settle();
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
		nullifyUIs();
	}
	ShellSide(const ShellSide&) = delete;
	ShellSide& operator=(const ShellSide&) = delete;

	void enter() override {
		steps_ = 0;
		offset_ms_ = 0;
		nullifyUIs();
		currentUIMode = UI_MODE_NONE;
		setRootUILowLevel(&instrumentClipView);
		shell_.init(open_scene());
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
		settle(now);
		if (spec_.hold_after != 0 && steps_ == spec_.hold_after) {
			// The case holds the button past the long press, as the freezer fired legacy's timer.
			offset_ms_ += sv::SaveScene::kLongPressMs + 1;
			settle(at_ms + offset_ms_);
		}
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		settle(at_ms + offset_ms_);
		diff::Frame f;
		const std::string_view top = top_name();
		if (top != "none") {
			f.oled = fake_.pbm(0);
			// The device's pads: the scene's, and where it leaves the sidebar to the view beneath, that view's sidebar
			// under the scene's greyout.
			const deluge::ui::gfx::grid::PadGrid& g = fake_.grid().grid();
			const std::optional<deluge::ui::widgets::grid::GreyoutMask> view_sidebar = sidebar_greyout();
			for (size_t y = 0; y < diff::Mask::kRows; ++y) {
				for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
					if (view_sidebar.has_value() && x >= kDisplayWidth) {
						RGB c = PadLEDs::image[y][x];
						if (((view_sidebar->cols >> (diff::Mask::kColumns - 1 - x)) & 1U) != 0
						    || ((view_sidebar->rows >> y) & 1U) != 0) {
							c = c.greyOut(kGreyoutFull);
						}
						f.pads[y][x] = {.r = c.r, .g = c.g, .b = c.b};
						continue;
					}
					const auto c = g.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
					f.pads[y][x] = {c.r, c.g, c.b};
				}
			}
		}
		f.model = top == "none" ? closed_digest(spec_, song_) : browser_digest(top);
		f.popups = popups_and_errors(popups_.events());
		popups_.clear();
		return f;
	}

protected:
	/// @return The scene to open, its context bound.
	virtual deluge::ui::shell::SceneId open_scene() = 0;
	/// @return What is up, as the digest names it: the browser's name, a menu's, or "none".
	[[nodiscard]] virtual std::string_view browser_name() const = 0;
	/// @return The digest of a frame with the browser or a menu over it up.
	[[nodiscard]] virtual std::string browser_digest(std::string_view top) = 0;
	/// @return The scene's greyout when it leaves the sidebar to the view beneath, which draws it; none when the scene
	///         draws the sidebar itself.
	[[nodiscard]] virtual std::optional<deluge::ui::widgets::grid::GreyoutMask> sidebar_greyout() const {
		return std::nullopt;
	}

	/// @return The LEDs as the digest lists them, from @p browser's frame and, when a menu is up, the menu's over it.
	[[nodiscard]] static std::string leds_of(deluge::ui::shell::Scene& browser, bool menu_up) {
		deluge::ui::widgets::core::LedFrame frame;
		browser.leds(frame);
		if (menu_up) {
			cm::context_menu_scene().leds(frame);
		}
		static constexpr std::array kIds{ButtonId::Load,       ButtonId::Save,    ButtonId::Back, ButtonId::Play,
		                                 ButtonId::Keyboard,   ButtonId::Synth,   ButtonId::Kit,  ButtonId::Midi,
		                                 ButtonId::Cv,         ButtonId::Session, ButtonId::Clip, ButtonId::Scale,
		                                 ButtonId::CrossScreen};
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

	const CaseSpec& spec_;
	SongScope& song_;
	deluge::ui::scenes::bind::test::RecordingCardActions cards_;

private:
	/// @brief Run the shell, and each job the device would, until none has more to do, taking each popup as legacy's
	///        display took it.
	void settle(std::optional<uint32_t> now = std::nullopt) {
		for (int32_t i = 0; i < 20000; ++i) {
			if (now.has_value()) {
				shell_.tick(*now);
			}
			deluge::gui::ui::pollShellBrowserHost();
			drain_notices();
			lift_popup();
			bool busy = false;
			if (deluge::gui::save::anySaveInFlight()) {
				deluge::gui::save::saveRoutine();
				busy = true;
			}
			if (deluge::gui::instrumentLoad.inFlight()) {
				deluge::gui::instrumentLoad.routine();
				busy = true;
			}
			if (!busy) {
				break;
			}
		}
		if (now.has_value()) {
			shell_.tick(*now);
			deluge::gui::ui::pollShellBrowserHost();
			drain_notices();
			lift_popup();
		}
	}

	/// @brief Take the notices before the shell shows them as its own popups: a notice is recorded as legacy's display
	///        recorded it, an error as its code.
	void drain_notices() {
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
		if (top.kind() == cm::kContextMenuSceneKind) {
			switch (cm::context_menu_scene().descriptor_id()) {
			case cm::DescriptorId::OverwriteFile:
				return "overwrite_menu";
			case cm::DescriptorId::SaveOptions:
				return "options_menu";
			case cm::DescriptorId::DeleteFile:
				return "delete_menu";
			default:
				return "menu";
			}
		}
		return browser_name();
	}

	deluge::ui::shell::SceneRegistry reg_ = deluge::ui::scenes::scene_registry();
	uitest::FakeSurfaceSet fake_{deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()};
	deluge::ui::shell::Shell shell_{fake_, deluge::ui::scenes::deluge_profile(), reg_, deluge::ui::shell::Services{},
	                                deluge::ui::shell::ShellConfig{}};
	PopupCapture popups_;
	size_t steps_ = 0;
	uint32_t offset_ms_ = 0;
};

/// @brief The save browser, saving for real through the host's saver bound to the case's clip or MIDI track.
class SaveSide final : public ShellSide {
public:
	using ShellSide::ShellSide;

protected:
	deluge::ui::shell::SceneId open_scene() override {
		const bool midi = spec_.opens == Opens::SaveMidi;
		const bool drum_only = spec_.plays == Plays::Kit && !spec_.affect_entire;
		deluge::gui::shell_host::bind_preset_save(
		    {.kind = midi ? deluge::gui::save::DocumentKind::MidiDevice : deluge::gui::save::DocumentKind::Pattern,
		     .output_type = song_.song.instrument->type,
		     .instrument = song_.song.instrument,
		     .clip = song_.song.clip,
		     .selected_drum_only = drum_only});
		deluge::ui::scenes::menu::MenuContext ctx{};
		ctx.ports.catalogue = &deluge::gui::shell_host::catalogue();
		ctx.ports.preset_save = &deluge::gui::shell_host::preset_save();
		ctx.ports.card_actions = &cards_;
		sv::save_scene().open(ctx);
		return deluge::ui::shell::SceneId{sv::kSaveSceneKind, std::to_underlying(save_row(spec_))};
	}
	[[nodiscard]] std::string_view browser_name() const override {
		return spec_.opens == Opens::SaveMidi ? "save_midi" : "save_pattern";
	}
	[[nodiscard]] std::string browser_digest(std::string_view top) override {
		const sv::SaveScene& scene = sv::save_scene();
		return fx::browser_digest(top, model_digest(spec_, song_), leds_of(sv::save_scene(), top != browser_name()),
		                          scene.current_dir(), scene.entered_text(), scene.file_index());
	}
};

/// @brief The file browser on the MIDI device definition row, as the clip view's LOAD + mod encoder opens it, loading
///        for real through the app's browser host.
class MidiLoadSide final : public ShellSide {
public:
	using ShellSide::ShellSide;

protected:
	deluge::ui::shell::SceneId open_scene() override {
		deluge::gui::ui::wireShellBrowserHost();
		deluge::ui::scenes::menu::MenuContext ctx = deluge::gui::shell_host::midi_device_load_context();
		ctx.ports.catalogue = &deluge::gui::shell_host::catalogue();
		ctx.ports.card_actions = &cards_;
		br::browser_scene().open(ctx);
		return deluge::ui::shell::SceneId{br::kBrowserSceneKind,
		                                  std::to_underlying(br::BrowserId::MidiDeviceDefinition)};
	}
	[[nodiscard]] std::string_view browser_name() const override { return "load_midi"; }
	[[nodiscard]] std::optional<deluge::ui::widgets::grid::GreyoutMask> sidebar_greyout() const override {
		return br::browser_scene().greyout_mask();
	}
	[[nodiscard]] std::string browser_digest(std::string_view top) override {
		const br::BrowserScene& scene = br::browser_scene();
		return fx::browser_digest(top, model_digest(spec_, song_), leds_of(br::browser_scene(), top != browser_name()),
		                          scene.current_dir(), scene.entered_text(), scene.file_index());
	}
};

// --- the cases ------------------------------------------------------------------------------------------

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

constexpr uint8_t kMuteColumn = 16;

/// The melodic folder lists PAT000, PAT001, ZBROKEN, ZGROOVES; a pattern load opens on PAT000. The definitions folder
/// lists DEV000, DEV001, ZBROKEN.
///
/// @return Every case, in the order the files are written.
const std::vector<CaseSpec>& cases() {
	static const std::vector<CaseSpec> all = [] {
		std::vector<CaseSpec> v;
		const auto add = [&](std::string name, std::vector<diff::Step> steps) -> CaseSpec& {
			CaseSpec& spec = v.emplace_back();
			spec.c = diff::Case{.name = std::move(name), .steps = std::move(steps)};
			spec.folder = std::string{kMelodic};
			return spec;
		};
		const auto kit = [](CaseSpec& c, bool entire) -> CaseSpec& {
			c.plays = Plays::Kit;
			c.affect_entire = entire;
			c.folder = std::string{entire ? kKitPatterns : kDrumPatterns};
			return c;
		};
		const auto midi = [](CaseSpec& c, Opens opens, bool linked) -> CaseSpec& {
			c.plays = Plays::Midi;
			c.opens = opens;
			c.linked = linked;
			c.folder = std::string{kDefinitions};
			return c;
		};
		std::vector<diff::Step> s;

		// The pattern load's opening in each mode, then BACK at the top; the kit's and the drum's.
		click(s, ButtonId::Back);
		add("pattern_open_plain", s);
		add("pattern_open_nooverwrite", s).mode = Mode::NoOverwrite;
		add("pattern_open_noscaling", s).mode = Mode::NoScaling;
		kit(add("kit_pattern_open", s), true);
		kit(add("drum_pattern_open", s), false);
		s.clear();

		// A scroll in each mode loads nothing.
		turn(s, EncoderRole::Select, 1);
		turn(s, EncoderRole::Select, -1);
		add("pattern_scroll_plain", s);
		add("pattern_scroll_nooverwrite", s).mode = Mode::NoOverwrite;
		add("pattern_scroll_noscaling", s).mode = Mode::NoScaling;
		s.clear();

		// PLAY on a file, on a folder, and in an empty folder.
		click(s, ButtonId::Play);
		add("pattern_play_file", s);
		s.clear();
		turn(s, EncoderRole::Select, 3);
		click(s, ButtonId::Play);
		add("pattern_play_folder", s);
		s.clear();
		turn(s, EncoderRole::Select, 3);
		click(s, ButtonId::SelectEnc);
		turn(s, EncoderRole::Select, 1);
		click(s, ButtonId::Play);
		add("pattern_play_empty", s);
		s.clear();

		// Select on a file pastes and closes; twice (the second paste reverts the first); in no-overwrite and
		// no-scaling; the drum's.
		turn(s, EncoderRole::Select, 1);
		click(s, ButtonId::SelectEnc);
		add("pattern_paste", s);
		add("pattern_paste_nooverwrite", s).mode = Mode::NoOverwrite;
		add("pattern_paste_noscaling", s).mode = Mode::NoScaling;
		s.clear();
		click(s, ButtonId::Play);
		turn(s, EncoderRole::Select, 1);
		click(s, ButtonId::Load);
		add("pattern_paste_after_preview", s);
		s.clear();
		click(s, ButtonId::SelectEnc);
		kit(add("drum_pattern_paste", s), false);
		s.clear();

		// BACK at the top after a preview undoes it; into a folder and back up; Shift+SAVE on a file and a folder.
		click(s, ButtonId::Play);
		click(s, ButtonId::Back);
		add("pattern_back_top", s);
		s.clear();
		turn(s, EncoderRole::Select, 3);
		click(s, ButtonId::SelectEnc);
		click(s, ButtonId::Back);
		add("pattern_back_deeper", s);
		s.clear();
		s.push_back(diff::Step::press(ButtonId::Shift, true));
		click(s, ButtonId::Save);
		s.push_back(diff::Step::press(ButtonId::Shift, false));
		add("pattern_delete", s);
		s.clear();
		turn(s, EncoderRole::Select, 3);
		s.push_back(diff::Step::press(ButtonId::Shift, true));
		click(s, ButtonId::Save);
		s.push_back(diff::Step::press(ButtonId::Shift, false));
		add("pattern_delete_folder", s);
		s.clear();

		// A file that is not a pattern (D226); the sidebar's exit after a preview (D225).
		turn(s, EncoderRole::Select, 2);
		click(s, ButtonId::Play);
		add("pattern_broken", s);
		s.clear();
		click(s, ButtonId::Play);
		tap(s, kMuteColumn, 0);
		add("pattern_sidebar_exit", s);
		s.clear();

		// The MIDI device load: linked (D227) and unlinked opens, then BACK; a load; a load that fails; input while a
		// load is out; BACK deeper is the same as at the top in a flat folder; the sidebar's exit.
		click(s, ButtonId::Back);
		{
			// D227: legacy searches for the linked name with `.XML` appended again and lands on the folder's first
			// file; the scene lands on the linked one.
			CaseSpec& linked = midi(add("midi_load_linked", s), Opens::LoadMidi, true);
			linked.c.mask.oled_d_row = 227;
			linked.c.mask.model_d_row = 227;
		}
		midi(add("midi_load_unlinked", s), Opens::LoadMidi, false);
		s.clear();
		turn(s, EncoderRole::Select, 1);
		click(s, ButtonId::SelectEnc);
		midi(add("midi_load", s), Opens::LoadMidi, false);
		s.clear();
		turn(s, EncoderRole::Select, 2);
		click(s, ButtonId::SelectEnc);
		midi(add("midi_load_error", s), Opens::LoadMidi, false);
		s.clear();
		tap(s, kMuteColumn, 0);
		midi(add("midi_sidebar_exit", s), Opens::LoadMidi, false);
		s.clear();

		// The pattern saves: each title, then a save; over an existing file (OVERWRITE, accepted); the long press's
		// options; BACK at the top.
		click(s, ButtonId::SelectEnc);
		add("pattern_save_melodic", s).opens = Opens::SavePattern;
		kit(add("pattern_save_kit", s), true).opens = Opens::SavePattern;
		kit(add("pattern_save_drum", s), false).opens = Opens::SavePattern;
		s.clear();
		turn(s, EncoderRole::Select, -4);
		click(s, ButtonId::SelectEnc);
		click(s, ButtonId::SelectEnc);
		add("pattern_save_overwrite", s).opens = Opens::SavePattern;
		s.clear();
		s.push_back(diff::Step::press(ButtonId::SelectEnc, true));
		s.push_back(diff::Step::press(ButtonId::SelectEnc, false));
		{
			CaseSpec& o = add("pattern_save_options", s);
			o.opens = Opens::SavePattern;
			o.hold_after = 1;
		}
		s.clear();
		click(s, ButtonId::Back);
		add("pattern_save_back", s).opens = Opens::SavePattern;
		s.clear();

		// The MIDI device saves: linked (the name offered is the linked file's, so the save asks to overwrite) and
		// unlinked opens, then a save; the overwrite accepted, linking the track.
		click(s, ButtonId::SelectEnc);
		midi(add("midi_save_linked", s), Opens::SaveMidi, true);
		midi(add("midi_save_unlinked", s), Opens::SaveMidi, false);
		click(s, ButtonId::SelectEnc);
		midi(add("midi_save_overwrite", s), Opens::SaveMidi, true);
		s.clear();
		return v;
	}();
	return all;
}

} // namespace

// clang-format off
describe pattern_browser_differential_body("the pattern and MIDI device browsers against legacy's", $ {
	it("records the legacy load browsers' frames: written when PATTERN_BROWSER_ORACLE_OUT names a directory, else matching the files", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		write_card();
		const char* const out_dir = std::getenv("PATTERN_BROWSER_ORACLE_OUT");
		for (const CaseSpec& spec : cases()) {
			if (on_scene(spec.opens)) {
				continue;
			}
			// A case starts from the card as the setup wrote it: a save or a delete by an earlier case is undone.
			write_card();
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
				const std::filesystem::path path = fx::pattern_browser_oracle_dir() / diff::frozen_file_name(spec.c.name);
				std::ifstream file{path, std::ios::binary};
				const std::string frozen{std::istreambuf_iterator<char>{file}, {}};
				expect(frozen).to_equal(text, spec.c.name + " is what legacy recorded");
			}
		}
	});

	it("draws and does what legacy's pattern and MIDI device save browsers and MIDI device load did, for every case", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		for (const CaseSpec& spec : cases()) {
			if (!on_scene(spec.opens)) {
				continue;
			}
			const std::optional<std::string> text =
			    diff::read_file(fx::pattern_browser_oracle_dir() / diff::frozen_file_name(spec.c.name));
			const std::optional<std::vector<diff::Frame>> frames =
			    text.has_value() ? diff::frozen_decode(*text) : std::nullopt;
			expect(frames.has_value()).to_be_true(spec.c.name + " is frozen");
			if (!frames.has_value()) {
				continue;
			}
			write_card();
			SongScope song{spec};
			diff::FrozenSide frozen{*frames};
			std::optional<diff::Divergence> d;
			if (spec.opens == Opens::LoadMidi) {
				MidiLoadSide scene{spec, song};
				d = diff::run(spec.c, frozen, scene);
			}
			else {
				SaveSide scene{spec, song};
				d = diff::run(spec.c, frozen, scene);
			}
			expect(diff::report(spec.c, d)).to_equal(std::string{});
		}
	});

	it("lands the MIDI device load on the track's linked file, not the folder's first (D227)", _ {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		write_card();
		for (const CaseSpec& spec : cases()) {
			if (spec.c.name != "midi_load_linked") {
				continue;
			}
			SongScope song{spec};
			MidiLoadSide scene{spec, song};
			scene.enter();
			expect(std::string{br::browser_scene().entered_text()}).to_equal(std::string{"DEV001"});
			expect(br::browser_scene().file_index()).to_equal(1);
		}
	});

	it("reads every frozen case: it decodes, with one frame more than its case has steps", _ {
		for (const CaseSpec& spec : cases()) {
			const std::filesystem::path path = fx::pattern_browser_oracle_dir() / diff::frozen_file_name(spec.c.name);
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

DELUGE_SPEC(pattern_browser_differential_spec, pattern_browser_differential_body)
