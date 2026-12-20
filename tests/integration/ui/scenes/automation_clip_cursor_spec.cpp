/// @file
/// @brief The automation view over an instrument clip, against frames frozen from the clip view's code it once called:
///        the tick squares its graphics routine sends (stopped, playing, a row muted, the note editor's one row, a row
///        playing at a position of its own) and the note editor's tempo-encoder quantize (its popups and the notes it
///        moves).
///
/// With `AUTOMATION_CLIP_CURSOR_OUT=<file>` set the spec writes the frames there instead of comparing them; the
/// frozen file is `tests/golden/ui/automation_oracle/clip_cursor.txt`.

#include "board_layout.hpp"
#include "gui/views/automation_root.h"
#include "hid/led/pad_leds.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"

#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/note_edit_rig.h"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "ui/scenes/automation/automation_scene.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

// The tick squares `PadLEDs::setTickSquares` was last handed, which its header does not declare.
namespace PadLEDs {
extern uint8_t slowFlashSquares[kDisplayHeight];
extern uint8_t slowFlashColours[kDisplayHeight];
} // namespace PadLEDs

namespace ne = deluge::ui::test::note_edit;
namespace diff = deluge::ui::test::differential;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using diff::Step;

namespace {

constexpr uint8_t kAudition = 17;
constexpr uint8_t kMute = 16;
constexpr uint8_t kShortcutX = 15;
constexpr uint8_t kShortcutY = 1;
constexpr uint8_t kRow = 3;

/// @brief The quantize feature on for one example, restored after it.
struct QuantizeOn {
	uint32_t saved = runtimeFeatureSettings.get(RuntimeFeatureSettingType::Quantize);
	QuantizeOn() { runtimeFeatureSettings.set(RuntimeFeatureSettingType::Quantize, RuntimeFeatureStateToggle::On); }
	~QuantizeOn() { runtimeFeatureSettings.set(RuntimeFeatureSettingType::Quantize, saved); }
	QuantizeOn(const QuantizeOn&) = delete;
	QuantizeOn& operator=(const QuantizeOn&) = delete;
};

/// @brief The graphics routine run once, the tick squares it sent as a line: a column (or `--`) and its colour per row
///        from the bottom.
std::string tick_squares() {
	PadLEDs::flashCursor = FLASH_CURSOR_FAST; // the scene reads pads/playCursor, which the host maps to this
	PadLEDs::clearTickSquares(/*shouldSend=*/false);
	AutomationRootHooks::graphics_routine();
	const auto ticks = deluge::ui::scenes::automation::automation_scene().shown_ticks();
	std::string out;
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		out += ticks[y].col == 255 ? std::string{"--"} : std::format("{:02}", ticks[y].col);
		out += std::format(":{} ", static_cast<int32_t>(ticks[y].colour));
	}
	return out;
}

/// @brief The current clip's notes, a line a row: its pitch, then each note's position and length.
std::string clip_notes() {
	std::string out;
	InstrumentClip* const clip = getCurrentInstrumentClip();
	for (NoteRow& row : clip->noteRows) {
		out += std::format("  row {}:", row.getNoteCode());
		for (Note& note : row.notes) {
			out += std::format(" {}+{}", note.pos, note.getLength());
		}
		out += '\n';
	}
	return out;
}

/// @brief Into the note editor from the automation overview: an audition held, the velocity shortcut, let go.
std::vector<Step> into_note_editor() {
	return {Step::pad(kAudition, kRow, true), Step::pad(kShortcutX, kShortcutY, true),
	        Step::pad(kShortcutX, kShortcutY, false), Step::pad(kAudition, kRow, false)};
}

/// @brief Every run's frames, in the frozen file's text.
std::string frames() {
	std::string out;
	const auto squares_after = [&](const std::string& name, bool playing, const std::vector<Step>& steps) {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.rig.start = ne::Start::AUTOMATION;
		run.rig.playing = playing;
		run.begin(std::span<const Step>{steps});
		out += std::format("{}: {}\n", name, tick_squares());
		run.feed({Step::turn(ne::kIdle, 0).then_wait(400)});
		out += std::format("{} later: {}\n", name, tick_squares());
	};
	squares_after("stopped", false, {});
	squares_after("playing", true, {});
	squares_after("playing, a row muted", true, {Step::pad(kMute, 1, true), Step::pad(kMute, 1, false)});
	squares_after("playing, the note editor", true, into_note_editor());
	// Scrolled past the clip's start, where it plays: no square
	std::vector<Step> scrolled = into_note_editor();
	scrolled.push_back(Step::turn(EncoderRole::Horizontal, 4));
	squares_after("playing, scrolled past the play position", true, scrolled);
	// The edited row's length shortened under its audition: it plays at a position of its own
	squares_after("playing, a row of its own length", true,
	              {Step::pad(kAudition, kRow, true), Step::pad(kShortcutX, kShortcutY, true),
	               Step::pad(kShortcutX, kShortcutY, false), Step::turn(EncoderRole::Horizontal, -3),
	               Step::pad(kAudition, kRow, false)});

	const QuantizeOn quantize;
	ne::TwinRun run{ne::SongKind::SYNTH};
	run.rig.start = ne::Start::AUTOMATION;
	const std::vector<Step> into = into_note_editor();
	run.begin(std::span<const Step>{into});
	// Zoomed out a step, so the notes stand off the grid the quantize pulls them to
	run.feed({Step::press(ButtonId::XEnc, true), Step::turn(EncoderRole::Horizontal, 1),
	          Step::press(ButtonId::XEnc, false)});
	(void)run.popups();
	out += "quantize, before:\n" + clip_notes();
	// The held row's quantize, then every row's with the encoder held, then humanized
	run.feed({Step::pad(kAudition, kRow, true), Step::turn(EncoderRole::Tempo, 1), Step::turn(EncoderRole::Tempo, 1),
	          Step::turn(EncoderRole::Tempo, 1), Step::press(ButtonId::TempoEnc, true),
	          Step::turn(EncoderRole::Tempo, 3), Step::turn(EncoderRole::Tempo, -9),
	          Step::press(ButtonId::TempoEnc, false)});
	for (const std::string& popup : run.popups()) {
		out += std::format("quantize popup: {}\n", popup);
	}
	out += "quantize, held:\n" + clip_notes();
	run.feed({Step::pad(kAudition, kRow, false)});
	out += "quantize, after:\n" + clip_notes();
	return out;
}

} // namespace

// clang-format off
describe automation_clip_cursor("scenes/automation an instrument clip's tick squares and the note editor's quantize", $ {
	it("sends the tick squares and quantizes as the frozen frames show", _ {
		const std::string got = frames();
		if (const char* const out = std::getenv("AUTOMATION_CLIP_CURSOR_OUT"); out != nullptr && *out != '\0') {
			std::ofstream{std::filesystem::path{out}, std::ios::binary} << got;
			return;
		}
		const std::optional<std::string> frozen =
		    diff::read_file(std::filesystem::path{GOLDEN_ROOT} / "ui/automation_oracle/clip_cursor.txt");
		expect(frozen.has_value()).to_equal(true, "the frozen file is there");
		expect(got).to_equal(frozen.value_or(std::string{}));
	});
});
// clang-format on

DELUGE_SPEC(automation_clip_cursor_spec, automation_clip_cursor)
