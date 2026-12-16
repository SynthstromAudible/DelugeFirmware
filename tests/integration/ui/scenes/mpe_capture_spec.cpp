/// @file
/// @brief MPE capture (`model/note/mpe_capture.h`): MPE input on a row whose note the clip screen holds for editing is
///        written into that note, each value as it arrives and the hardest-pressed reading at the note-off; and the
///        instruments report their MPE through it, naming no clip view.
///
/// The synth song's row on pad row 1 has notes at squares 2, 3 and 14 (ticks 48, 72 and 336), each a square long.

#include "gui/ui/note_edit_seam.h"
#include "modulation/action/action_type.h"
#include "project/note_address.h"

#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/mpe_capture.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/playing_value.h"

#include "support/differential/differential.h"
#include "support/note_edit_rig.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <stdio.h>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace project = deluge::project;
using diff::Step;

namespace {

/// @brief The pad row of the synth song's row with notes at squares 2, 3 and 14.
constexpr uint8_t kRow = 1;
/// @brief The note held: square 2, ticks 48 to 72.
constexpr uint8_t kSquare = 2;
constexpr int32_t kNoteStart = 48;
/// @brief The next note's start, past the held note's span.
constexpr int32_t kNextNote = 72;
/// @brief The expression dimensions.
constexpr int32_t kX = 0;
constexpr int32_t kY = 1;
constexpr int32_t kPressure = 2;

/// @brief The row on pad row @p y of the current clip, by its address.
project::NoteRowAddress address_at(uint8_t y) {
	InstrumentClip* clip = getCurrentInstrumentClip();
	const NoteRow* row = clip->getNoteRowOnScreen(y, currentSong);
	return row != nullptr ? deluge::bridge::address_of(*clip, *row).value_or(project::NoteRowAddress{})
	                      : project::NoteRowAddress{};
}

/// @return Expression dimension @p dimension's value on @p row at @p pos; 0 where the row has no expression.
int32_t expression_at(project::NoteRowAddress row, int32_t dimension, int32_t pos) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = deluge::bridge::row_stack_at(memory, *currentSong, row);
	NoteRow* note_row = stack != nullptr ? stack->getNoteRowAllowNull() : nullptr;
	if (note_row == nullptr) {
		return 0;
	}
	ParamCollectionSummary* summary = note_row->paramManager.getExpressionParamSetSummary();
	auto* params = static_cast<ExpressionParamSet*>(summary->paramCollection);
	if (params == nullptr) {
		return 0;
	}
	ModelStackWithAutoParam* lane = stack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParam(
	    params, summary, dimension, &params->params[dimension]);
	return deluge::players::valuePossiblyAtPos(*lane, pos);
}

/// @brief A 16-bit reading as the expression param stores it.
constexpr int32_t stored(int32_t reading) {
	return reading << 16;
}

/// @return The `InstrumentClipView::` members @p object names, by name.
std::vector<std::string> view_members_of(const std::string& object) {
	std::vector<std::string> members;
	if (FILE* nm = popen(("nm -C '" + object + "'").c_str(), "r"); nm != nullptr) {
		std::array<char, 1024> line{};
		while (fgets(line.data(), static_cast<int>(line.size()), nm) != nullptr) {
			const std::string text{line.data()};
			if (const size_t at = text.find("InstrumentClipView::"); at != std::string::npos) {
				members.push_back(text.substr(at, text.find('(', at) - at));
			}
		}
		pclose(nm);
	}
	return members;
}

/// @return The MPE capture functions @p object calls, by name.
std::vector<std::string> mpe_calls_of(const std::string& object) {
	std::vector<std::string> calls;
	if (FILE* nm = popen(("nm -C '" + object + "'").c_str(), "r"); nm != nullptr) {
		std::array<char, 1024> line{};
		while (fgets(line.data(), static_cast<int>(line.size()), nm) != nullptr) {
			const std::string text{line.data()};
			if (const size_t at = text.find("deluge::model::mpe_"); at != std::string::npos) {
				calls.push_back(text.substr(at, text.find('(', at) - at));
			}
		}
		pclose(nm);
	}
	return calls;
}

} // namespace

// clang-format off
describe mpe_capture_group("model MPE capture: MPE input written into the notes held for editing", $ {
	it("writes nothing with no note held", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const project::NoteRowAddress row = address_at(kRow);

		deluge::model::mpe_note_on(row, std::array<int16_t, kNumExpressionDimensions>{0, 1000, 0});
		expect(deluge::model::mpe_value(row, kY, stored(2000))).to_be_false();
		deluge::model::mpe_note_off(row);

		expect(expression_at(row, kY, kNoteStart)).to_equal(0);
		expect(ne::undo_steps()).to_equal(0);
	});

	// The value joins the step the press opened, as the held note's other edits do.
	it("writes a value over the held note's span as it arrives, in the press's step, which undo takes back", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kSquare, kRow, true)});
		const project::NoteRowAddress row = address_at(kRow);
		expect(ne::undo_steps()).to_equal(1);

		deluge::model::mpe_note_on(row, std::array<int16_t, kNumExpressionDimensions>{0, 1000, 0});
		expect(deluge::model::mpe_value(row, kY, stored(2000))).to_be_true();

		expect(expression_at(row, kY, kNoteStart)).to_equal(stored(2000));
		expect(expression_at(row, kY, kNextNote)).to_equal(0);
		expect(expression_at(row, kX, kNoteStart)).to_equal(0);
		expect(ne::undo_steps()).to_equal(1);
		expect(static_cast<int32_t>(actionLogger.firstAction[BEFORE]->type))
		    .to_equal(static_cast<int32_t>(ActionType::NOTE_EDIT));

		actionLogger.revert(BEFORE);
		expect(expression_at(row, kY, kNoteStart)).to_equal(0);
		expect(ne::undo_steps()).to_equal(0);
	});

	it("leaves another row's value to be recorded as the song plays", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kSquare, kRow, true)});
		const project::NoteRowAddress other = address_at(ne::kNoteRows[1]);

		expect(deluge::model::mpe_value(other, kY, stored(2000))).to_be_false();
		expect(expression_at(other, kY, kNoteStart)).to_equal(0);
	});

	it("writes the note-on's values at the note-off", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kSquare, kRow, true)});
		const project::NoteRowAddress row = address_at(kRow);

		deluge::model::mpe_note_on(row, std::array<int16_t, kNumExpressionDimensions>{300, 1000, 50});
		deluge::model::mpe_note_off(row);

		expect(expression_at(row, kX, kNoteStart)).to_equal(stored(300));
		expect(expression_at(row, kY, kNoteStart)).to_equal(stored(1000));
		expect(expression_at(row, kPressure, kNoteStart)).to_equal(stored(50));
		expect(expression_at(row, kY, kNextNote)).to_equal(0);
	});

	// The reading keeps the values that came with the hardest pressure: a lighter press's values are written as they
	// arrive, and the note-off puts back the hardest press's.
	it("writes the hardest-pressed values at the note-off, the lighter ones only as they arrive", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kSquare, kRow, true)});
		const project::NoteRowAddress row = address_at(kRow);

		deluge::model::mpe_note_on(row, std::array<int16_t, kNumExpressionDimensions>{0, 0, 0});
		expect(deluge::model::mpe_value(row, kPressure, stored(3000))).to_be_true();
		expect(deluge::model::mpe_value(row, kY, stored(700))).to_be_true();
		expect(deluge::model::mpe_value(row, kPressure, stored(1000))).to_be_true();
		expect(deluge::model::mpe_value(row, kY, stored(900))).to_be_true();
		expect(expression_at(row, kY, kNoteStart)).to_equal(stored(900));

		deluge::model::mpe_note_off(row);

		expect(expression_at(row, kY, kNoteStart)).to_equal(stored(700));
		expect(expression_at(row, kPressure, kNoteStart)).to_equal(stored(3000));
	});

	// Each quarter of a second starts a new reading; the note-off writes the oldest kept, three quarters at most.
	it("rolls its readings each quarter of a second, the note-off writing the oldest kept", _ {
		constexpr uint32_t kQuarter = kSampleRate >> 2;
		for (const int32_t quarters : {1, 3}) {
			ne::TwinRun run{ne::SongKind::SYNTH};
			run.begin({Step::pad(kSquare, kRow, true)});
			const project::NoteRowAddress row = address_at(kRow);
			deluge::model::mpe_note_on(row, std::array<int16_t, kNumExpressionDimensions>{0, 0, 0});
			(void)deluge::model::mpe_value(row, kPressure, stored(3000));
			(void)deluge::model::mpe_value(row, kY, stored(700));
			for (int32_t quarter = 1; quarter <= quarters; quarter++) {
				AudioEngine::audioSampleTimer += kQuarter;
				(void)deluge::model::mpe_value(row, kPressure, stored(100 * quarter));
				(void)deluge::model::mpe_value(row, kY, stored(10 * quarter));
			}

			deluge::model::mpe_note_off(row);

			// one quarter on, the first reading is still kept; three on, it has gone and the second is the oldest
			expect(expression_at(row, kY, kNoteStart)).to_equal(quarters == 1 ? stored(700) : stored(10));
			expect(expression_at(row, kPressure, kNoteStart)).to_equal(quarters == 1 ? stored(3000) : stored(100));
		}
	});

	// A second press takes the step-edit region to its note, and its readings start empty: the first press's note-on
	// is not written into the second note.
	it("starts a new press's readings afresh", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin({Step::pad(kSquare, kRow, true)});
		const project::NoteRowAddress row = address_at(kRow);
		deluge::model::mpe_note_on(row, std::array<int16_t, kNumExpressionDimensions>{0, 1000, 0});

		run.feed({Step::pad(kSquare + 1, kRow, true)});
		deluge::model::mpe_note_off(row);

		expect(expression_at(row, kY, kNextNote)).to_equal(0);
		expect(expression_at(row, kY, kNoteStart)).to_equal(0);
	});

	// The instruments report a note's MPE through the model's capture, and a kit posts the row its MIDI input selects,
	// so their objects name no clip view member.
	it("leaves the instruments naming no clip view member", _ {
		const std::string dir = std::string{DELUGE_APP_OBJECT_DIR} + "/model/";
		const std::string kit = dir + "instrument/kit.cpp.o";
		const std::string melodic = dir + "instrument/melodic_instrument.cpp.o";
		const std::string note_row = dir + "note/note_row.cpp.o";
		for (const std::string& object : {kit, melodic, note_row}) {
			expect(std::filesystem::exists(object)).to_be_true(object + " is built");
		}

		expect(view_members_of(kit)).to_equal(std::vector<std::string>{});
		expect(view_members_of(melodic)).to_equal(std::vector<std::string>{});
		expect(view_members_of(note_row)).to_equal(std::vector<std::string>{});
		expect(mpe_calls_of(kit))
		    .to_equal(std::vector<std::string>{"deluge::model::mpe_note_on", "deluge::model::mpe_note_off"});
		expect(mpe_calls_of(melodic))
		    .to_equal(std::vector<std::string>{"deluge::model::mpe_note_on", "deluge::model::mpe_note_off"});
		expect(mpe_calls_of(note_row))
		    .to_equal(std::vector<std::string>{"deluge::model::mpe_notes_held", "deluge::model::mpe_value"});
	});
});
// clang-format on

DELUGE_SPEC(mpe_capture_spec, mpe_capture_group)
