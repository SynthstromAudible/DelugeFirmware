/// @file
/// @brief #5459's automation view rows for the clip view's automation defaults (`main`'s AutomationViewTests at
///        2516a216c): the clip view's shift, clear and nudge move or clear the notes and, by default, not the
///        automation the editor drew.

#include "gui/ui/shell_host/shell_host.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "project/edit_guard.h"
#include "project/param_address.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include "support/automation_ledger.h"
#include "upstream_5459/main_editor.h"

#include "cppspec.hpp"
#include "gui/ui/shell_host/automation_facts.h"
#include "support/spec_main.h"

using namespace deluge::ui::test::upstream_5459;

namespace {

/// @brief Every note's position in the current clip.
std::vector<int32_t> notes() {
	std::vector<int32_t> out;
	for (const NoteRow& row : static_cast<InstrumentClip*>(getCurrentClip())->noteRows) {
		for (const Note& note : row.notes) {
			out.push_back(note.pos);
		}
	}
	std::ranges::sort(out);
	return out;
}

/// @brief `main`'s `ClipViewWithAutomation`: the synth clip's low-pass filter drawn in the editor a row a column, then
///        the clip view, a note on its first step (the clip's own notes cleared first, as `main`'s fixture has none).
struct ClipViewWithAutomation {
	project::ParamAddress lpf;
	std::array<int32_t, 16> drawn{};

	explicit ClipViewWithAutomation(RootRun& run) {
		main_clip();
		clear_notes();
		run.feed(deluge::ui::test::automation_ledger::editor(K::SYNTH));
		Steps pads;
		for (uint8_t x = 0; x < 16; ++x) {
			pads.pad(x, x % 8);
		}
		run.feed(pads);
		run.settle();
		lpf = Shown::lane().address;
		drawn = now();
		run.feed(Steps{}.tap(ButtonId::Clip));
		run.settle(1000);
		run.feed(Steps{}.pad(0, 3));
		run.settle();
	}
	/// @brief The low-pass filter at each step's start now.
	[[nodiscard]] std::array<int32_t, 16> now() const {
		std::array<int32_t, 16> out{};
		for (int32_t x = 0; x < 16; ++x) {
			out.at(x) = deluge::gui::shell_host::automation_facts().knob_at(lpf, x * 12).value_or(-999) + 64;
		}
		return out;
	}

private:
	static void clear_notes() {
		alignas(ModelStackWithTimelineCounter) std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		project::EditGuard guard{project::ModelEdit::NODES};
		static_cast<InstrumentClip*>(getCurrentClip())
		    ->clearArea(currentSong->setupModelStackWithCurrentClip(memory.data()), 0, getCurrentClip()->loopLength());
	}
};

} // namespace

// clang-format off
describe upstream_5459_clip_view_defaults("scenes/automation #5459's rows for the clip view's automation defaults", $ {
	it("ShiftingInTheClipViewLeavesAutomation", _ {
		RootRun run{K::SYNTH};
		const ClipViewWithAutomation clip_view{run};
		const std::vector<int32_t> before = notes();
		run.feed(shift_lane(1));
		run.settle();
		expect(before).to_equal(std::vector<int32_t>{0});
		expect(notes()).not_().to_equal(before);
		expect(clip_view.now()).to_equal(clip_view.drawn);
	});

	it("ClearingInTheClipViewLeavesAutomation", _ {
		RootRun run{K::SYNTH};
		const ClipViewWithAutomation clip_view{run};
		const std::vector<int32_t> before = notes();
		run.feed(Steps{}.chord(ButtonId::XEnc, ButtonId::Back));
		run.settle();
		expect(before).to_equal(std::vector<int32_t>{0});
		expect(notes().empty()).to_be_true();
		expect(clip_view.now()).to_equal(clip_view.drawn);
	});

	it("NudgingANoteLeavesAutomation", _ {
		RootRun run{K::SYNTH};
		const ClipViewWithAutomation clip_view{run};
		run.feed(Steps{}.pad(5, 3));
		const std::vector<int32_t> before = notes();
		run.feed(Steps{}.down(5, 3).hold(ButtonId::XEnc).turn(EncoderRole::Horizontal, 1).release(ButtonId::XEnc).up(5, 3));
		run.settle();
		expect(before).to_equal(std::vector<int32_t>{0, 60});
		expect(notes()).not_().to_equal(before);
		expect(clip_view.now()).to_equal(clip_view.drawn);
	});
});
// clang-format on

DELUGE_SPEC(upstream_5459_clip_view_defaults_spec, upstream_5459_clip_view_defaults)
