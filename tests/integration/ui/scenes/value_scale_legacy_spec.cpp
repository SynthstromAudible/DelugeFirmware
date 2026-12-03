/// @file
/// @brief `automation::ValueScale` against legacy's pad presses: every row, in each lane shape, as a single press and
///        as a two-row press, read back from the lane, and each row's note velocity in the note editor.
///
/// The legacy automation view is driven through its pad hook on a sound's low-pass filter (unipolar), pan (bipolar)
/// and the vibrato cable's depth, and on a MIDI clip's CC lane (unipolar, a 0..127 range). The lane is read back
/// through the view's own knob-position read at the pressed column's first tick.

#include "support/automation_rig.h"
#include "support/differential/differential.h"

#include "gui/views/automation_view.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "ui/scenes/automation/value_scale.h"

#include "cppspec.hpp"

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace am = deluge::ui::test::automation;
using deluge::ui::shell::ButtonId;
using namespace deluge::ui::scenes::automation;

namespace {

using K = am::SongKind;

constexpr uint8_t kAudition = 17;
constexpr uint8_t kNoteRow = 1;
constexpr uint8_t kVelocityX = 15;
constexpr uint8_t kVelocityY = 1;
/// The note editor's column holding a note (the third note of the rig's first row).
constexpr uint8_t kNoteColumn = 14;

/// @brief A lane to press: its context, the overview pad that opens it, its shape, and whether its owner sends MIDI.
struct Lane {
	std::string_view name;
	K song;
	uint8_t shortcut_x;
	uint8_t shortcut_y;
	LaneShape shape;
	bool midi_range;
};

constexpr Lane kLanes[] = {
    {"unipolar (low-pass frequency)", K::SYNTH, 8, 7, LaneShape::UNIPOLAR, false},
    {"bipolar (pan)", K::SYNTH, 6, 3, LaneShape::BIPOLAR, false},
    {"cable depth (vibrato)", K::SYNTH, 6, 2, LaneShape::CABLE_DEPTH, false},
    {"MIDI CC", K::MIDI, 8, 7, LaneShape::UNIPOLAR, true},
};

struct Run {
	am::Rig rig;
	am::LegacySide side{rig};
	uint32_t at_ms = diff::kFirstFrameMs;

	explicit Run(K kind) : rig(kind) { side.enter(); }
	void feed(diff::Step step) {
		at_ms += 1;
		side.feed(step, at_ms);
		(void)side.frame(at_ms);
	}
	void down(uint8_t x, uint8_t y) { feed(diff::Step::pad(x, y, true)); }
	void up(uint8_t x, uint8_t y) { feed(diff::Step::pad(x, y, false)); }
};

/// @brief The lane's knob position at the first tick of the pressed column, as the view reads it.
int32_t lane_knob() {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* const stack = currentSong->setupModelStackWithCurrentClip(memory);
	ModelStackWithAutoParam* const param = automationView.getModelStackWithParamForClip(stack, getCurrentClip(), true);
	return param != nullptr && param->autoParam != nullptr ? automationView.getAutomationParameterKnobPos(param, 0)
	                                                       : INT32_MIN;
}

/// @brief What legacy leaves a press writing on @p lane: a fresh run on the lane's editor, the press (the pad at
///        row @p press.y of column 0, with @p press.held_y held first), the lane read back.
int32_t legacy_knob(const Lane& lane, RowPress press) {
	Run run{lane.song};
	run.down(lane.shortcut_x, lane.shortcut_y);
	run.up(lane.shortcut_x, lane.shortcut_y);
	if (press.held_y) {
		run.down(0, *press.held_y);
	}
	run.down(0, press.y);
	run.up(0, press.y);
	if (press.held_y) {
		run.up(0, *press.held_y);
	}
	return lane_knob();
}

/// @brief Every note's velocity on column @p kNoteColumn, in the clip's row order.
std::vector<int32_t> column_velocities() {
	std::vector<int32_t> out;
	const auto zoom = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
	auto* const clip = static_cast<InstrumentClip*>(getCurrentClip());
	for (NoteRow& row : clip->noteRows) {
		for (Note& note : row.notes) {
			if (note.pos == kNoteColumn * zoom) {
				out.push_back(note.getVelocity());
			}
		}
	}
	return out;
}

} // namespace

// clang-format off
describe value_scale_legacy("automation::ValueScale against legacy's pad presses", $ {
	it("writes each row's single press, in every lane shape", _ {
		for (const Lane& lane : kLanes) {
			for (uint8_t y = 0; y < kRows; ++y) {
				expect(legacy_knob(lane, {.y = y}))
				    .to_equal(press_knob(lane.shape, {.y = y}, lane.midi_range), std::format("{} row {}", lane.name, y));
			}
		}
	});

	it("writes each two-row press, in every lane shape, whichever pad is held", _ {
		for (const Lane& lane : kLanes) {
			for (uint8_t held = 0; held < kRows; ++held) {
				for (uint8_t y = 0; y < kRows; ++y) {
					if (y == held) {
						continue;
					}
					const RowPress press{.y = y, .held_y = held};
					expect(legacy_knob(lane, press))
					    .to_equal(press_knob(lane.shape, press, lane.midi_range),
					              std::format("{} row {} with {} held", lane.name, y, held));
				}
			}
		}
	});

	it("gives a note the velocity of the row pressed in the note editor", _ {
		for (uint8_t y = 0; y < kRows; ++y) {
			Run run{K::SYNTH};
			run.down(kAudition, kNoteRow);
			run.down(kVelocityX, kVelocityY);
			run.up(kVelocityX, kVelocityY);
			run.up(kAudition, kNoteRow);
			// A press on the row a note's velocity already shows removes the note, so the note first takes another row.
			const uint8_t other = y == kRows - 1 ? 0 : kRows - 1;
			run.down(kNoteColumn, other);
			run.up(kNoteColumn, other);
			run.down(kNoteColumn, y);
			run.up(kNoteColumn, y);
			const std::vector<int32_t> velocities = column_velocities();
			expect(velocities.empty()).to_be_false(std::format("a note on column {}", kNoteColumn));
			for (const int32_t v : velocities) {
				expect(v).to_equal(static_cast<int32_t>(velocity_for_row(y)), std::format("row {}", y));
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(value_scale_legacy_spec, value_scale_legacy)
