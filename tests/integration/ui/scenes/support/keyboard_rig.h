#pragma once
/// @file
/// @brief The keyboard view's differential rig: a song whose current clip the view plays, legacy's side of the
///        differential driver, and the model digest both sides are compared on.
///
/// The digest reads the song, its clip and its instrument, never either side: what is sounding (the note log), the
/// notes the clip holds, the clip's keyboard state and scale mode, the song's key and the undo depth. So it stays valid
/// when the legacy view is gone, and a note one side plays and the other does not shows as a model difference.

#include "support/differential/differential.h"
#include "support/mocks/fake_surfaces.h"
#include "support/popup_capture.h"
#include "support/real_services.h"
#include "support/song_fixture.h"

#include "base/notify/notice_queue.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_host/host_ports.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/registry.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/shell.h"

#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/keyboard/keyboard_state_bridge.h"
#include "gui/ui/keyboard/layout.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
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
#include <optional>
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
namespace deluge::gui::ui::keyboard {
/// @brief Legacy's seven layouts (`keyboard_screen.cpp`), for resetting what each keeps of its own.
extern std::array<KeyboardLayout*, KeyboardLayoutType::KeyboardLayoutTypeMaxElement> layout_list;
} // namespace deluge::gui::ui::keyboard

namespace PadLEDs {
extern uint32_t greyoutCols;
extern uint32_t greyoutRows;
extern uint8_t slowFlashSquares[kDisplayHeight];
} // namespace PadLEDs
/// @}

namespace deluge::ui::test::keyboard {

namespace diff = deluge::ui::test::differential;
using deluge::ui::shell::ButtonId;

/// @brief Which song a case plays on.
/// `SynthStored`: a synth clip saved with chord memory in two slots, the chord memory column on the left and a latched
/// chord on the right. `SynthSavedDrums`: a synth clip saved on velocity drums, a layout a synth cannot show.
enum class SongKind : uint8_t { Synth, Kit, Midi, Cv, SynthStored, SynthSavedDrums };

/// @brief How many steps the undo log holds.
inline int32_t undo_steps() {
	int32_t n = 0;
	for (const Action* a = actionLogger.firstAction[BEFORE]; a != nullptr; a = a->nextAction) {
		n++;
	}
	return n;
}

/// @brief The note log: what the clip's instrument is sounding now, read from the instrument (a melodic instrument's
///        auditioned notes with their velocities, a kit's auditioned drums by row), sorted.
inline std::string sounding() {
	std::string out = "sounding=";
	auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	Output* output = clip->output;
	if (output->type == OutputType::KIT) {
		for (size_t i = 0; i < clip->noteRows.size(); ++i) {
			const Drum* drum = clip->noteRows[i].drum;
			if (drum != nullptr && drum->auditioned) {
				out += std::format("d{} ", i);
			}
		}
		return out;
	}
	std::vector<std::pair<int16_t, int32_t>> notes;
	for (const auto& [note, info] : static_cast<MelodicInstrument*>(output)->notesAuditioned) {
		notes.emplace_back(note, info.velocity);
	}
	std::ranges::sort(notes);
	for (const auto& [note, velocity] : notes) {
		out += std::format("{}:{} ", note, velocity);
	}
	return out;
}

/// @brief The notes the clip holds, row by row (a melodic row by pitch, a kit row by index): position, length and
///        velocity of each, the exact positions a recording put them at.
inline std::string recorded() {
	std::string out = "recorded=";
	auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	const bool kit = clip->output->type == OutputType::KIT;
	for (size_t i = 0; i < clip->noteRows.size(); ++i) {
		const NoteRow& row = clip->noteRows[i];
		if (row.notes.empty()) {
			continue;
		}
		out += kit ? std::format("[d{}", i) : std::format("[{}", row.getNoteCode());
		for (const Note& note : row.notes) {
			out += std::format(" {}+{}v{}", note.pos, note.length, note.velocity);
		}
		out += "] ";
	}
	return out;
}

/// @brief The clip's keyboard state that a gesture can change: the layout, each layout's scroll and the two columns'
///        functions.
inline std::string keyboard_state() {
	const auto& k = static_cast<InstrumentClip*>(currentSong->getCurrentClip())->keyboardState;
	return std::format("layout={} iso={},{} inkey={},{} piano={},{} drums={},{} chord={},{} lib={},{} cols={},{}",
	                   static_cast<int32_t>(k.currentLayout), k.isomorphic.scrollOffset, k.isomorphic.rowInterval,
	                   k.inKey.scrollOffset, k.inKey.rowInterval, k.piano.scrollOffset, k.piano.noteOffset,
	                   k.drums.scroll_offset, k.drums.zoom_level, k.chord.noteOffset, k.chord.modOffset,
	                   k.chordLibrary.scrollOffset, k.chordLibrary.noteOffset,
	                   static_cast<int32_t>(k.columnControl.leftColFunc),
	                   static_cast<int32_t>(k.columnControl.rightColFunc));
}

/// @brief The digest both sides are compared on: the note log, the recorded notes, the keyboard state, the clip's
///        scale mode and scroll, the song's key, the undo depth.
inline std::string model_digest() {
	auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	const auto& key = currentSong->project.scale.key;
	return std::format("{}| {}| {} scale={} yScroll={} root={} mode={:#x} undo={}", sounding(), recorded(),
	                   keyboard_state(), clip->inScaleMode ? 1 : 0, clip->yScroll, key.rootNote, key.modeNotes.toBits(),
	                   undo_steps());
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

/// @brief A song of the case's kind whose one clip is current, with the keyboard view as its root. `reseed()` puts a
///        fresh song in its place, so every case starts from the same model.
struct Rig {
	/// The popups both sides raise: each side clears it on entry and takes a step's popups from it.
	deluge::ui::scenes::spec::PopupCapture popups{deluge::ui::scenes::spec::PopupCapture::Mode::RECORD};
	deluge::ui::scenes::spec::SongFixture f{};
	Song* const saved_song = currentSong;
	explicit Rig(SongKind kind = SongKind::Synth) { reseed(kind); }
	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
	~Rig() {
		view.releaseActiveModControllable();
		nullifyUIs();
		actionLogger.deleteAllLogs();
		deluge::ui::scenes::spec::make_current(saved_song);
	}
	/// @brief A fresh song of @p kind, current, its clip current, the view as its root and an empty undo log. A kit
	/// gets
	///        two drums, so velocity drums has rows to play.
	void reseed(SongKind kind) {
		namespace spec = deluge::ui::scenes::spec;
		actionLogger.deleteAllLogs();
		switch (kind) {
		case SongKind::Synth:
		case SongKind::SynthStored:
		case SongKind::SynthSavedDrums:
			f = spec::make_synth_song();
			break;
		case SongKind::Kit:
			f = spec::make_kit_song();
			(void)spec::add_drum<SoundDrum>(f);
			(void)spec::add_drum<SoundDrum>(f);
			break;
		case SongKind::Midi:
			f = spec::make_midi_song();
			break;
		case SongKind::Cv:
			f = spec::make_cv_song();
			break;
		}
		spec::make_current(f.song);
		f.song->setCurrentClip(f.clip);
		if (kind == SongKind::SynthStored || kind == SongKind::SynthSavedDrums) {
			namespace kbd = deluge::gui::ui::keyboard;
			deluge::project::KeyboardState saved = kbd::to_project(f.clip->keyboardState);
			if (kind == SongKind::SynthStored) {
				saved.columns.left = deluge::project::KeyboardColumn::ChordMem;
				saved.columns.right = deluge::project::KeyboardColumn::Chord;
				saved.columns.chord_mem.note_count[1] = 3;
				saved.columns.chord_mem.notes[1] = {60, 64, 67};
				saved.columns.chord_mem.note_count[4] = 2;
				saved.columns.chord_mem.notes[4] = {55, 62};
				saved.columns.chord.default_chord = 4;
				saved.columns.chord.active_chord = 4;
				saved.columns.chord.semitone_offsets = {0, 4, 7, 0};
			}
			else {
				saved.layout = deluge::project::KeyboardLayout::Drums;
			}
			kbd::from_project(saved, f.clip->keyboardState);
		}
		// The clip is its instrument's active clip, as a loaded song's current clip is: the mod column and the notes
		// reach the instrument's params through it.
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		(void)f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip),
		                                  PgmChangeSend::NEVER);
		setRootUILowLevel(&keyboardScreen);
		view.setActiveModControllableTimelineCounter(f.clip, false);
	}
};

/// @brief A frame's OLED while a UI is open over the view.
inline constexpr const char* kUiOverView = "(a UI over the view)";

/// @brief Seconds pass between visits on the device, so whatever an earlier case armed has expired by the next.
inline constexpr uint32_t kGapBetweenCasesMs = 10'000;

/// @brief Legacy's `KeyboardScreen`, driven through its own hooks with legacy's held-button state set first, read back
///        through `UI`'s public render hooks (the screen's own are private).
class LegacySide final : public diff::Side {
public:
	/// @param enter_view Runs the view's entry for a case: a fresh song of the case's kind, the view opened on it.
	LegacySide(void (*enter_view)(), deluge::ui::scenes::spec::PopupCapture& popups)
	    : enter_view_(enter_view), popups_(popups) {}

	void enter() override {
		// A case starts with no popup up: one the other side left would make this side's same popup a no-op.
		display->cancelPopup();
		// Nor any incoming note highlighted: the host's arrays outlive a case, and the side before left its own.
		std::ranges::fill(deluge::gui::shell_host::incoming_note_highlights(), 0);
		std::ranges::fill(deluge::gui::shell_host::norns_note_highlights(), 0);
		for (uint8_t b = 1; b < static_cast<uint8_t>(ButtonId::Count); ++b) {
			legacy_hold(static_cast<ButtonId>(b), false);
		}
		for (auto& column : matrixDriver.padStates) {
			std::ranges::fill(column, false);
		}
		currentUIMode = UI_MODE_NONE;
		// The keyboard greys and flashes nothing: what the scene side's shell left is not legacy's.
		::PadLEDs::greyoutCols = 0;
		::PadLEDs::greyoutRows = 0;
		std::memset(::PadLEDs::slowFlashSquares, 255, sizeof(::PadLEDs::slowFlashSquares));
		// Each layout's velocity is the layout's own, not the clip's: as a fresh boot finds it, as the scene's reset.
		// So are its notes: a layout left with a note held keeps it until it next evaluates (D245).
		for (deluge::gui::ui::keyboard::KeyboardLayout* l : deluge::gui::ui::keyboard::layout_list) {
			if (l != nullptr) {
				l->velocity = 64;
				l->getNotesState() = {};
			}
		}
		base_samples_ = AudioEngine::audioSampleTimer + kGapBetweenCasesMs * kSamplesPerMs;
		AudioEngine::audioSampleTimer = base_samples_;
		enter_view_();
		(void)static_cast<UI&>(keyboardScreen).opened();
		popups_.clear();
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		AudioEngine::audioSampleTimer = base_samples_ + at_ms * kSamplesPerMs;
		switch (s.kind) {
		case diff::Step::Kind::Button:
			legacy_hold(s.button, s.down);
			(void)keyboardScreen.buttonAction(legacy_button(s.button), s.down);
			break;
		case diff::Step::Kind::Pad:
			matrixDriver.padStates[s.x][s.y] = s.down;
			(void)keyboardScreen.padAction(s.x, s.y, s.down ? 64 : 0);
			break;
		case diff::Step::Kind::Encoder:
			if (s.encoder == widgets::core::EncoderRole::Select) {
				keyboardScreen.selectEncoderAction(s.detents);
			}
			else if (s.encoder == widgets::core::EncoderRole::Horizontal) {
				(void)keyboardScreen.horizontalEncoderAction(s.detents);
			}
			else if (s.encoder == widgets::core::EncoderRole::Vertical) {
				(void)keyboardScreen.verticalEncoderAction(s.detents);
			}
			break;
		}
	}

	[[nodiscard]] diff::Frame frame(uint32_t /*at_ms*/) override {
		diff::Frame out;
		deluge::hid::display::OLED::clearMainImage();
		static_cast<UI&>(keyboardScreen).renderOLED(deluge::hid::display::OLED::main);
		out.oled = page_major_to_pbm(deluge::hid::display::OLED::main.bytes().data(), 128, 48);
		std::memset(PadLEDs::image, 0, sizeof(PadLEDs::image));
		// The screen writes an occupancy mask on every render, so it gets one.
		uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		(void)keyboardScreen.renderMainPads(0xFFFFFFFFu, PadLEDs::image, occupancy, true);
		(void)keyboardScreen.renderSidebar(0xFFFFFFFFu, PadLEDs::image, occupancy);
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
				const RGB c =
				    PadLEDs::prepareColour(static_cast<int32_t>(x), static_cast<int32_t>(y), PadLEDs::image[y][x]);
				out.pads[y][x] = {c.r, c.g, c.b};
			}
		}
		if (getCurrentUI() != getRootUI()) {
			// A UI over the view (a menu, a browser) is the shared shell's guest on every side: its screen, and the
			// greyout it lays on the pads, are the menu and browser specs', not this comparison's.
			out.oled = kUiOverView;
			out.pads = {};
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

/// @brief `KeyboardScene` on a shell of its own over fake surfaces, fed as the shell feeds a root scene (a pad at the
///        press, the rest lowered), the real services after it as the router runs them, read back from the surfaces.
class SceneSide final : public diff::Side {
public:
	/// @param enter_view Puts a fresh song of the case's kind in place (the same as legacy's side uses).
	SceneSide(void (*enter_view)(), deluge::ui::scenes::spec::PopupCapture& popups)
	    : enter_view_(enter_view), popups_(popups),
	      fake_(deluge::ui::shell::kDelugeBoard, deluge::ui::scenes::deluge_profile()),
	      shell_(fake_, deluge::ui::scenes::deluge_profile(), reg_, deluge::ui::shell::Services{},
	             deluge::ui::shell::ShellConfig{.frame_ms = deluge::ui::shell::kGraphicsRoutineMs}) {
		ports_ = deluge::gui::shell_host::host_ports();
		deluge::ui::scenes::keyboard::keyboard_scene().set_ports(&ports_);
	}
	~SceneSide() override {
		shell_.set_services({});
		while (shell_.stack().depth() > 0) {
			shell_.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
		deluge::gui::ui::wireShellGuestServices();
		deluge::ui::scenes::keyboard::keyboard_scene().reset();
	}
	SceneSide(const SceneSide&) = delete;
	SceneSide& operator=(const SceneSide&) = delete;

	void enter() override {
		// A case starts with no popup up: one the other side left would make this side's same popup a no-op.
		display->cancelPopup();
		// Nor any incoming note highlighted: the host's arrays outlive a case, and the side before left its own.
		std::ranges::fill(deluge::gui::shell_host::incoming_note_highlights(), 0);
		std::ranges::fill(deluge::gui::shell_host::norns_note_highlights(), 0);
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
		services_.emplace();
		services_->song = currentSong;
		services_->installer()(shell_);
		// Notices an earlier spec left queued would otherwise be drawn as this case's popups.
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
		epoch_ms_ += kGapBetweenCasesMs;
		auto& scene = deluge::ui::scenes::keyboard::keyboard_scene();
		scene.set_global_controls(&*services_->controls);
		scene.reset();
		scene.open(std::nullopt, &currentSong->project);
		shell_.init(deluge::ui::shell::SceneId{deluge::ui::scenes::keyboard::kKeyboardSceneKind, 0});
		shell_.tick(epoch_ms_);
		popups_.clear();
	}

	void feed(const diff::Step& s, uint32_t case_ms) override {
		const uint32_t at_ms = epoch_ms_ + case_ms;
		AudioEngine::audioSampleTimer = base_samples_ + case_ms * kSamplesPerMs;
		lowering_->begin_tick(at_ms);
		using deluge::ui::shell::UiEvent;
		switch (s.kind) {
		case diff::Step::Kind::Button: {
			// The hardware state the host's legacy code reads (`isShiftButtonPressed`), set before the shell runs as
			// `Buttons::buttonAction` sets it on the device.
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
			// The live path: the pad reaches the scene at the press, the matrix's state set first as on the device.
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
	}

	[[nodiscard]] diff::Frame frame(uint32_t case_ms) override {
		const uint32_t at_ms = epoch_ms_ + case_ms;
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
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
		if (getCurrentUI() != getRootUI()) {
			// A UI over the view (a menu, a browser) is the shared shell's guest on every side: its screen, and the
			// greyout it lays on the pads, are the menu and browser specs', not this comparison's.
			out.oled = kUiOverView;
			out.pads = {};
		}
		out.model = model_digest();
		out.popups = diff::popups_text(popups_.events());
		popups_.clear();
		return out;
	}

private:
	static constexpr uint32_t kSamplesPerMs = 44;
	[[nodiscard]] deluge::ui::shell::UiContext ui_context(uint32_t at_ms) const {
		return deluge::ui::shell::UiContext{
		    lowering_->held(),    lowering_->held_pads(), lowering_->shift(), lowering_->sticky(), at_ms,
		    lowering_->profile(), lowering_.get()};
	}
	/// @brief The scene, then each service in the router's order until one handles @p e.
	void route(const deluge::ui::shell::UiEvent& e, uint32_t at_ms) {
		const deluge::ui::shell::UiContext ctx = ui_context(at_ms);
		const deluge::ui::shell::Result r = deluge::ui::scenes::keyboard::keyboard_scene().handle(e, ctx);
		popups_.take(r);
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

/// @brief `keyboardSceneView`, the scene as the firmware hosts a root: legacy's hooks in, the shared shell's frame out.
class ShimSide final : public diff::Side {
public:
	/// @param enter_view Puts a fresh song of the case's kind in place (the same as legacy's side uses).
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
		// The scene as the firmware leaves it, and the sample clock where the side found it.
		deluge::gui::ui::wireShellGuestServices();
		deluge::ui::scenes::keyboard::keyboard_scene().reset();
		AudioEngine::audioSampleTimer = saved_samples_;
	}
	ShimSide(const ShimSide&) = delete;
	ShimSide& operator=(const ShimSide&) = delete;

	void enter() override {
		display->cancelPopup();
		std::ranges::fill(deluge::gui::shell_host::incoming_note_highlights(), 0);
		std::ranges::fill(deluge::gui::shell_host::norns_note_highlights(), 0);
		for (uint8_t b = 1; b < static_cast<uint8_t>(ButtonId::Count); ++b) {
			legacy_hold(static_cast<ButtonId>(b), false);
		}
		for (auto& column : matrixDriver.padStates) {
			std::ranges::fill(column, false);
		}
		std::memset(::PadLEDs::slowFlashSquares, 255, sizeof(::PadLEDs::slowFlashSquares));
		currentUIMode = UI_MODE_NONE;
		nullifyUIs();
		// Nothing held on the runtime's lowering either: a case that opened a UI over the view may have taken a
		// release the lowering never saw.
		deluge::ui::shell::InputLowering& lowering = deluge::gui::ui::shellRuntime().shell().lowering();
		lowering.clear_all_held(deluge::gui::ui::shellRuntime().nowMs());
		lowering.clear_shift_sticky();
		deluge::gui::ui::shellRuntime().shell().stack().reset();
		enter_view_();
		deluge::gui::ui::wireShellGuestServices();
		auto& scene = deluge::ui::scenes::keyboard::keyboard_scene();
		scene.reset();
		deluge::base::notify::Notice n;
		while (deluge::base::notify::notices().pop(n)) {}
		base_samples_ = AudioEngine::audioSampleTimer + kGapBetweenCasesMs * kSamplesPerMs;
		AudioEngine::audioSampleTimer = base_samples_;
		setRootUILowLevel(&keyboardSceneView);
		(void)keyboardSceneView.opened();
		(void)keyboardSceneView.timerCallback();
		popups_.clear();
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		AudioEngine::audioSampleTimer = base_samples_ + at_ms * kSamplesPerMs;
		switch (s.kind) {
		case diff::Step::Kind::Button:
			legacy_hold(s.button, s.down);
			(void)keyboardSceneView.buttonAction(legacy_button(s.button), s.down);
			break;
		case diff::Step::Kind::Pad:
			matrixDriver.padStates[s.x][s.y] = s.down;
			(void)keyboardSceneView.padAction(s.x, s.y, s.down ? 64 : 0);
			break;
		case diff::Step::Kind::Encoder:
			if (s.encoder == widgets::core::EncoderRole::Select) {
				keyboardSceneView.selectEncoderAction(s.detents);
			}
			else if (s.encoder == widgets::core::EncoderRole::Horizontal) {
				(void)keyboardSceneView.horizontalEncoderAction(s.detents);
			}
			else if (s.encoder == widgets::core::EncoderRole::Vertical) {
				(void)keyboardSceneView.verticalEncoderAction(s.detents);
			}
			break;
		}
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		AudioEngine::audioSampleTimer = base_samples_ + at_ms * kSamplesPerMs;
		// The guest's timer: the shell draws and sends its frame.
		(void)keyboardSceneView.timerCallback();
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
			(void)keyboardSceneView.timerCallback();
		}
		diff::Frame out;
		deluge::hid::display::OLED::clearMainImage();
		deluge::gui::ui::shellRuntime().copyOled(deluge::hid::display::OLED::main); // the shell's frame
		out.oled = page_major_to_pbm(deluge::hid::display::OLED::main.bytes().data(), 128, 48);
		std::memset(PadLEDs::image, 0, sizeof(PadLEDs::image));
		uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		(void)keyboardSceneView.renderMainPads(0xFFFFFFFFu, PadLEDs::image, occupancy, true);
		(void)keyboardSceneView.renderSidebar(0xFFFFFFFFu, PadLEDs::image, occupancy);
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
				const RGB c =
				    PadLEDs::prepareColour(static_cast<int32_t>(x), static_cast<int32_t>(y), PadLEDs::image[y][x]);
				out.pads[y][x] = {c.r, c.g, c.b};
			}
		}
		if (getCurrentUI() != getRootUI()) {
			// A UI over the view (a menu, a browser) is the shared shell's guest on every side: its screen, and the
			// greyout it lays on the pads, are the menu and browser specs', not this comparison's.
			out.oled = kUiOverView;
			out.pads = {};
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
	uint32_t idle_ms_;
	uint32_t saved_samples_ = AudioEngine::audioSampleTimer;
	uint32_t base_samples_ = 0;
};

} // namespace deluge::ui::test::keyboard
