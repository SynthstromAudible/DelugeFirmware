/// @file
/// @brief The automation editor's lane edits, as the legacy view's gestures leave the lanes: the frozen oracle each
///        `bind::AutomationEdits` call is compared with.
///
/// Each oracle case opens the view in its context, plays its setup, then its gesture through the legacy view, and
/// keeps the lanes after it (`automation::lane_digest`) and the popups the gesture raised. With
/// `AUTOMATION_EDITS_ORACLE_OUT=<dir>` the examples write every case with no file yet there; the files kept in
/// `tests/golden/ui/automation_oracle/edits/` were written so, before the view's writes went through the port.

#include "support/automation_rig.h"
#include "support/differential/differential.h"

#include "gui/ui/rename/rename_midi_cc_ui.h"
#include "gui/views/automation_view.h"
#include "model/clip/clip.h"
#include "model/instrument/midi_instrument.h"
#include "model/song/song.h"

#include "cppspec.hpp"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "support/spec_main.h"

namespace am = deluge::ui::test::automation;
namespace diff = deluge::ui::test::differential;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

using K = am::SongKind;

/// @brief Builds a gesture's steps as a parity script writes them.
struct Steps {
	std::vector<diff::Step> s;
	Steps& tap(ButtonId b) { return hold(b).release(b); }
	Steps& hold(ButtonId b) {
		s.push_back(diff::Step::press(b, true));
		return *this;
	}
	Steps& release(ButtonId b) {
		s.push_back(diff::Step::press(b, false));
		return *this;
	}
	/// @brief @p held down, @p b tapped, @p held up.
	Steps& chord(ButtonId held, ButtonId b) { return hold(held).tap(b).release(held); }
	Steps& pad(uint8_t x, uint8_t y) { return down(x, y).up(x, y); }
	Steps& down(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		return *this;
	}
	Steps& up(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, false));
		return *this;
	}
	Steps& turn(EncoderRole role, int8_t detents) {
		s.push_back(diff::Step::turn(role, detents));
		return *this;
	}
	Steps& then(const Steps& more) {
		s.insert(s.end(), more.s.begin(), more.s.end());
		return *this;
	}
};

/// @brief The low-pass filter's shortcut: the param editor's lane in a sound's and a global effectable's context.
constexpr uint8_t kLpfX = 8;
constexpr uint8_t kLpfY = 7;
/// @brief A MIDI clip's overview pad for CC 74, in `main`'s CC order.
constexpr uint8_t kCc74X = 11;
constexpr uint8_t kCc74Y = 4;
/// @brief The range the fill cases press: square 2 on row 1, square 9 on row 6.
constexpr uint8_t kRangeFirstX = 2;
constexpr uint8_t kRangeFirstY = 1;
constexpr uint8_t kRangeSecondX = 9;
constexpr uint8_t kRangeSecondY = 6;

/// @brief The param editor on the low-pass filter, from the overview.
Steps editor() {
	return Steps{}.pad(kLpfX, kLpfY);
}

/// @brief A two-pad range from square 2 to square 9.
Steps range() {
	return Steps{}
	    .down(kRangeFirstX, kRangeFirstY)
	    .down(kRangeSecondX, kRangeSecondY)
	    .up(kRangeSecondX, kRangeSecondY)
	    .up(kRangeFirstX, kRangeFirstY);
}

/// @brief The clip doubled and the view zoomed back in, so the clip spans two windows; a pad written in the second,
///        and the view back on the first.
Steps two_windows() {
	return Steps{}
	    .chord(ButtonId::Shift, ButtonId::XEnc)
	    .hold(ButtonId::XEnc)
	    .turn(EncoderRole::Horizontal, 1)
	    .release(ButtonId::XEnc)
	    .turn(EncoderRole::Horizontal, 1)
	    .pad(9, 6)
	    .turn(EncoderRole::Horizontal, -1);
}

/// @brief A live run of steps into the legacy view, from its context's start, a frame after each; the popups its
///        frames show since the last `forget_popups`.
struct LegacyRun {
	am::Rig rig;
	am::LegacySide side{rig};
	uint32_t at_ms = diff::kFirstFrameMs;
	std::string popups;

	explicit LegacyRun(K kind) : rig(kind) {
		side.enter();
		take(side.frame(at_ms));
	}
	void feed(const Steps& steps) {
		for (const diff::Step& step : steps.s) {
			at_ms += 1;
			side.feed(step, at_ms);
			at_ms += step.wait_ms;
			take(side.frame(at_ms));
		}
	}
	/// @brief Time passing with no input, then a frame.
	void settle() {
		at_ms += 10;
		take(side.frame(at_ms));
	}
	void forget_popups() { popups.clear(); }

private:
	void take(const diff::Frame& frame) { popups += frame.popups; }
};

/// @brief An oracle case: its context, the steps that set it up, and the legacy gesture whose result it keeps.
struct OracleCase {
	std::string_view name;
	K song = K::SYNTH;
	Steps setup;
	/// The gesture, through the legacy view.
	void (*gesture)(LegacyRun&) = nullptr;
};

/// @brief The rename UI's write, as its keyboard's confirm calls it.
struct RenameWrite : RenameUI {
	using RenameUI::trySetName;
};

/// @brief The label the oracle's rename writes, and its CC.
constexpr std::string_view kCcLabel = "CUTOFF";
constexpr uint8_t kRenamedCc = 74;

/// @brief The oracle's cases: each lane edit the editor makes, as its gesture makes it.
const std::vector<OracleCase>& oracle_cases() {
	static const std::vector<OracleCase> cases{
	    {"write_region_square_3", K::SYNTH, editor(), [](LegacyRun& run) { run.feed(Steps{}.pad(3, 5)); }},
	    {"write_region_beside_range", K::SYNTH, editor().then(range()),
	     [](LegacyRun& run) { run.feed(Steps{}.pad(10, 4)); }},
	    {"write_region_inside_range", K::SYNTH, editor().then(range()),
	     [](LegacyRun& run) { run.feed(Steps{}.pad(5, 4)); }},
	    {"fill_linear_squares_2_to_9", K::SYNTH, editor(), [](LegacyRun& run) { run.feed(range()); }},
	    {"fill_linear_squares_2_to_9_interpolation_off", K::SYNTH,
	     editor().then(Steps{}.hold(ButtonId::Shift).pad(0, 6).release(ButtonId::Shift)),
	     [](LegacyRun& run) { run.feed(range()); }},
	    {"shift_right_one_square", K::SYNTH, editor().pad(4, 3),
	     [](LegacyRun& run) {
		     run.feed(Steps{}.hold(ButtonId::YEnc).turn(EncoderRole::Horizontal, 1).release(ButtonId::YEnc));
	     }},
	    {"clear", K::SYNTH, editor().pad(4, 3),
	     [](LegacyRun& run) { run.feed(Steps{}.chord(ButtonId::XEnc, ButtonId::Back)); }},
	    {"clear_all_kit_affect_entire", K::KIT_AFFECT_ENTIRE,
	     editor().pad(4, 3).then(Steps{}.chord(ButtonId::Shift, ButtonId::Clip)),
	     [](LegacyRun& run) { run.feed(Steps{}.chord(ButtonId::XEnc, ButtonId::Back)); }},
	    {"copy_then_paste_one_window_right", K::SYNTH, editor().pad(4, 3).then(two_windows()),
	     [](LegacyRun& run) {
		     run.feed(Steps{}
		                  .chord(ButtonId::Learn, ButtonId::XEnc)
		                  .turn(EncoderRole::Horizontal, 1)
		                  .hold(ButtonId::Learn)
		                  .chord(ButtonId::Shift, ButtonId::XEnc)
		                  .release(ButtonId::Learn));
	     }},
	    {"rename_cc_74", K::MIDI, Steps{}.pad(kCc74X, kCc74Y),
	     [](LegacyRun& run) {
		     (void)(static_cast<RenameUI&>(renameMidiCCUI).*&RenameWrite::trySetName)(kCcLabel);
		     run.settle();
	     }},
	};
	return cases;
}

/// @brief The current clip's MIDI instrument, or null.
MIDIInstrument* current_midi() {
	Clip* const clip = getCurrentClip();
	return clip != nullptr && clip->output != nullptr && clip->output->type == OutputType::MIDI_OUT
	           ? static_cast<MIDIInstrument*>(clip->output)
	           : nullptr;
}

/// @brief What an oracle case keeps: the lanes, the popups the gesture raised, and on a MIDI clip the renamed CC's
///        label and whether its instrument is marked edited.
std::string oracle_text(LegacyRun& run) {
	std::string out = am::lane_digest() + "\n" + run.popups;
	if (MIDIInstrument* const midi = current_midi()) {
		out += std::format("label: {} edited={}\n", midi->getNameFromCC(kRenamedCc), midi->editedByUser ? 1 : 0);
	}
	return out;
}

/// @brief The file an oracle case is kept in.
std::filesystem::path oracle_file(const std::filesystem::path& dir, std::string_view name) {
	return dir / (std::string{name} + ".txt");
}

} // namespace

// clang-format off
describe automation_edits("scenes/automation the lane edits against legacy's gestures", $ {
	it("records each legacy gesture's lanes with no file yet, when asked to", _ {
		const char* const out = std::getenv("AUTOMATION_EDITS_ORACLE_OUT");
		if (out == nullptr || *out == '\0') {
			return; // `AUTOMATION_EDITS_ORACLE_OUT=<dir>` writes the files
		}
		for (const OracleCase& c : oracle_cases()) {
			const std::filesystem::path path = oracle_file(out, c.name);
			if (std::filesystem::exists(path)) {
				continue;
			}
			LegacyRun run{c.song};
			run.feed(c.setup);
			run.settle();
			run.forget_popups();
			c.gesture(run);
			run.settle();
			std::ofstream{path} << oracle_text(run);
			expect(std::filesystem::exists(path)).to_be_true(std::string{c.name});
		}
	});
});
// clang-format on

DELUGE_SPEC(automation_edits_spec, automation_edits)
