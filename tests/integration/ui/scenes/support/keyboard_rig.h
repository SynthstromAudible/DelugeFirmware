#pragma once
/// @file
/// @brief The keyboard view's differential rig: a song whose current clip the view plays, legacy's side of the
///        differential driver, and the model digest both sides are compared on.
///
/// The digest reads the song, its clip and its instrument, never either side: what is sounding (the note log), the
/// notes the clip holds, the clip's keyboard state and scale mode, the song's key and the undo depth. So it stays valid
/// when the legacy view is gone, and a note one side plays and the other does not shows as a model difference.

#include "support/differential/differential.h"
#include "support/popup_capture.h"
#include "support/song_fixture.h"

#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/ui.h"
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
#include "ui/shell/profile.h"
#include "unit/ui/gfx/support/pbm.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <format>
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

namespace deluge::ui::test::keyboard {

namespace diff = deluge::ui::test::differential;
using deluge::ui::shell::ButtonId;

/// @brief Which song a case plays on.
enum class SongKind : uint8_t { Synth, Kit, Midi, Cv };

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
		// The clip is its instrument's active clip, as a loaded song's current clip is: the mod column and the notes
		// reach the instrument's params through it.
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		(void)f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip),
		                                  PgmChangeSend::NEVER);
		setRootUILowLevel(&keyboardScreen);
		view.setActiveModControllableTimelineCounter(f.clip, false);
	}
};

/// @brief Seconds pass between visits on the device, so whatever an earlier case armed has expired by the next.
inline constexpr uint32_t kGapBetweenCasesMs = 10'000;

/// @brief Legacy's `KeyboardScreen`, driven through its own hooks with legacy's held-button state set first, read back
///        through `UI`'s public render hooks (the screen's own are private).
class LegacySide final : public diff::Side {
public:
	/// @param enter_view Runs the view's entry for a case: a fresh song of the case's kind, the view opened on it.
	explicit LegacySide(void (*enter_view)()) : enter_view_(enter_view) {}

	void enter() override {
		for (uint8_t b = 1; b < static_cast<uint8_t>(ButtonId::Count); ++b) {
			legacy_hold(static_cast<ButtonId>(b), false);
		}
		for (auto& column : matrixDriver.padStates) {
			std::ranges::fill(column, false);
		}
		currentUIMode = UI_MODE_NONE;
		base_samples_ = AudioEngine::audioSampleTimer + kGapBetweenCasesMs * kSamplesPerMs;
		AudioEngine::audioSampleTimer = base_samples_;
		enter_view_();
		(void)static_cast<UI&>(keyboardScreen).opened();
		seen_ = popups_.events().size();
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
		out.model = model_digest();
		const auto& events = popups_.events();
		std::vector<deluge::ui::scenes::spec::PopupEvent> fresh{events.begin() + static_cast<std::ptrdiff_t>(seen_),
		                                                        events.end()};
		seen_ = events.size();
		out.popups = diff::popups_text(fresh);
		return out;
	}

private:
	static constexpr uint32_t kSamplesPerMs = 44;
	void (*enter_view_)();
	deluge::ui::scenes::spec::PopupCapture popups_;
	size_t seen_ = 0;
	uint32_t base_samples_ = 0;
};

} // namespace deluge::ui::test::keyboard
