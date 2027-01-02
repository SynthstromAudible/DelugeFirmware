/// @file
/// @brief A scale change undone and redone by its step's pairs alone: the song's key is a record (ScaleRecord), a row
///        a merge takes away comes back with its automated expression set from its lanes' pairs, each clip's scroll
///        is the step's view, and a run of MIDI transposes is one step.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/change_scale.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/scale_change_request.h"
#include "model/edits/set_clip_scale_mode.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param_set.h"
#include "project/iterance.h"
#include "project/lane_write_scope.h"
#include "project/note_probability.h"
#include "project/param_automation.h"
#include "project/param_node.h"
#include "project/scale_settings.h"
#include "project/song.h"
#include "project/unrecorded.h"
#include "storage/document_format.h"
#include "storage/storage_manager.h"
#include "support/note_edit_rig.h"
#include "support/printers/pitch_class_set_printer.h"
#include "support/printers/song_settings_printer.h"
#include "support/scale_presets.h"
#include "support/scene_steps.h"
#include "support/song_fixture.h"
#include "support/song_load.h"
#include "support/step_records.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <ostream>
#include <regex>
#include <string>
#include <utility>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.music.core;
import deluge.ui.shell.profile;

namespace spec = deluge::ui::scenes::spec;
namespace project = deluge::project;
namespace scale = deluge::edits::scale;
namespace ne = deluge::ui::test::note_edit;
using deluge::ui::shell::ButtonId;
using deluge::ui::test::scene_steps::Step;

namespace {

/// The root the spec brings up for the undo step's views, taken down at its end.
struct ViewUp {
	ViewUp() { deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); }
	~ViewUp() { deluge::app::take_down_uis(); }
	ViewUp(const ViewUp&) = delete;
	ViewUp& operator=(const ViewUp&) = delete;
	ViewUp(ViewUp&&) = delete;
	ViewUp& operator=(ViewUp&&) = delete;
};

/// The MIDI transpose's step: a run of them joins one (`io/midi/midi_transpose.cpp`).
constexpr deluge::edits::StepOpening kTransposeStep{.type = ActionType::MIDI_TRANSPOSE,
                                                    .addition = ActionAddition::ALLOWED};

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

/// The key, the user scale and each row's pitch and notes: what an undo must give back of a scale change.
struct ScaleSeen {
	project::SongKey key;
	std::vector<std::pair<int32_t, std::size_t>> rows; ///< Each row's pitch and its notes' count, in order.
	bool operator==(const ScaleSeen&) const = default;
};

std::ostream& operator<<(std::ostream& out, const ScaleSeen& seen) {
	out << "{" << seen.key << " rows:";
	for (const auto& [pitch, notes] : seen.rows) {
		out << " " << pitch << "x" << notes;
	}
	return out << "}";
}

ScaleSeen seen(const spec::SongFixture& f) {
	ScaleSeen out{.key = f.song->project.scale.song_key(), .rows = {}};
	for (const NoteRow& row : f.clip->noteRows) {
		out.rows.emplace_back(row.y(), row.notes().size());
	}
	return out;
}

/// Adds a note at @p pos on the row at @p pitch of @p f's clip, the row made if need be, outside any step.
NoteRow* add_note(spec::SongFixture& f, int32_t pitch, int32_t pos) {
	alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack =
	    f.clip->getOrCreateNoteRowForYNote(pitch, setupModelStackWithTimelineCounter(memory, f.song, f.clip));
	NoteRow* row = stack != nullptr ? stack->getNoteRowAllowNull() : nullptr;
	if (row != nullptr) {
		row->attemptNoteAdd(pos, 24, 100, project::kProbabilityValueCount, project::Iterance{}, 0, stack);
	}
	return row;
}

/// A synth song in C major, its clip in scale mode with a note on each of @p pitches, the history empty.
spec::SongFixture scale_song(std::initializer_list<int32_t> pitches) {
	spec::SongFixture f = spec::make_synth_song();
	spec::make_current(f.song);
	{
		const project::LaneWriteScope fresh{project::LaneWrite::Fresh};
		project::SongKeyWrite key = f.song->project.write_song_key(project::kUnrecorded);
		key.key() = project::new_song_key();
		key.user_scale() = {};
		f.clip->set_in_scale_mode(true);
	}
	for (const int32_t pitch : pitches) {
		(void)add_note(f, pitch, 0);
	}
	actionLogger.deleteAllLogs();
	return f;
}

/// What undo and redo must give back of a lane: its nodes and its clip offset.
struct LaneSeen {
	std::vector<project::RelativeParamNode> nodes;
	int64_t clip_offset{0};
	bool operator==(const LaneSeen&) const = default;
};

std::ostream& operator<<(std::ostream& out, const LaneSeen& lane) {
	out << "{offset " << lane.clip_offset << ":";
	for (const project::RelativeParamNode& node : lane.nodes) {
		out << " " << node.pos << "=" << node.offset();
	}
	return out << "}";
}

/// The first MPE lane of the row at @p pitch of @p f's clip; an empty one with clip offset -1 for no row or no set.
LaneSeen mpe_seen(spec::SongFixture& f, int32_t pitch) {
	NoteRow* row = f.clip->getNoteRowForYNote(pitch);
	ExpressionParamSet* mpe = row != nullptr ? row->params().getExpressionParamSet() : nullptr;
	if (mpe == nullptr) {
		return {.nodes = {}, .clip_offset = -1};
	}
	const project::DocAutoParam& lane = *mpe->docForParam(0);
	return {.nodes = {lane.nodes().begin(), lane.nodes().end()}, .clip_offset = lane.clip_offset};
}

/// Gives the row at @p pitch of @p f's clip an expression set whose first lane holds nodes at 0 and 24, outside any
/// step.
void automate_mpe(spec::SongFixture& f, int32_t pitch) {
	NoteRow* row = f.clip->getNoteRowForYNote(pitch);
	ExpressionParamSet* mpe = row != nullptr ? row->params().getOrCreateExpressionParamSet() : nullptr;
	if (mpe == nullptr) {
		return;
	}
	{
		const project::LaneWriteScope fresh{project::LaneWrite::Fresh};
		auto& nodes = mpe->docForParam(0)->write_nodes();
		for (const int32_t pos : {0, 24}) {
			if (const auto at = nodes.insertSorted(pos)) {
				nodes[*at].pos = pos;
				nodes[*at].set_offset(int64_t{pos + 1} << 24);
			}
		}
	}
	mpe->refreshAutomationFlags(*row->params().getExpressionParamSetSummary()); // as a write flags it
}

/// @return The song as `ne::model_digest` gives it, less the rows with no notes and the row count: a press on a
///         square with no row makes one, and its undo leaves the empty row behind.
[[nodiscard]] std::string notes_digest() {
	static const std::regex kEmptyRow{R"( \[r[0-9]+ [^\]]*:\])"};
	static const std::regex kRowCount{R"(rows=[0-9]+ )"};
	return std::regex_replace(std::regex_replace(ne::model_digest(), kEmptyRow, ""), kRowCount, "");
}

/// @brief BACK: an undo, as the user presses it.
void press_undo(ne::TwinRun& run) {
	run.feed({Step::press(ButtonId::Back, true), Step::press(ButtonId::Back, false)});
}

/// @brief SHIFT+BACK: a redo, as the user presses it.
void press_redo(ne::TwinRun& run) {
	run.feed({Step::press(ButtonId::Shift, true), Step::press(ButtonId::Back, true), Step::press(ButtonId::Back, false),
	          Step::press(ButtonId::Shift, false)});
}

} // namespace

// clang-format off
describe scale_records("a scale change undone by its pairs and its views", ${
	it("holds a scale change as pairs alone", _ {
		spec::SongFixture f = scale_song({60, 64, 67});
		const ViewUp view;
		const ScaleSeen before = seen(f);
		expect(deluge::edits::change_scale(*f.song, scale::ChangeRoot{.root = 2})).to_equal(Error::NONE);
		const ScaleSeen after = seen(f);
		expect(after).not_().to_equal(before, "the root change moved the key");
		expect(spec::inverses_in(actionLogger.firstAction[BEFORE])).to_equal(std::size_t{0});
		expect(undo()).to_equal(true);
		expect(seen(f)).to_equal(before);
		expect(redo()).to_equal(true);
		expect(seen(f)).to_equal(after);
	});

	it("undoes a run of MIDI transposes in one step", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		InstrumentClip* const clip = getCurrentInstrumentClip();
		expect(clip->isScaleModeClip()).to_equal(true);
		actionLogger.deleteAllLogs();
		const project::SongKey before = currentSong->project.scale.song_key();
		const int32_t scroll = clip->yScroll;
		for (int i = 0; i < 3; i++) {
			expect(deluge::edits::change_scale(*currentSong, scale::Transpose{.amount = 1, .chromatic = false},
			                                   kTransposeStep))
			    .to_equal(Error::NONE);
		}
		const project::SongKey after = currentSong->project.scale.song_key();
		expect(after).not_().to_equal(before, "the transposes moved the key");
		expect(clip->yScroll).not_().to_equal(scroll, "and scrolled the clip with its rows");
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		expect(actionLogger.firstAction[BEFORE]->nextAction).to_be_null();
		expect(spec::inverses_in(actionLogger.firstAction[BEFORE])).to_equal(std::size_t{0});
		press_undo(run);
		expect(currentSong->project.scale.song_key()).to_equal(before);
		expect(clip->yScroll).to_equal(scroll);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		press_redo(run);
		expect(currentSong->project.scale.song_key()).to_equal(after);
	});

	it("undoes a transpose run across a clip entering scale mode, a step between", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		InstrumentClip* const clip = getCurrentInstrumentClip();
		(void)deluge::edits::leave_scale_mode(*currentSong, *clip);
		actionLogger.deleteAllLogs();
		// Entering scale mode is a scale change of its own kind: it ends the run, a step between the transposes
		const std::string start = ne::model_digest() + " scroll=" + std::to_string(clip->yScroll);
		expect(deluge::edits::change_scale(*currentSong, scale::Transpose{.amount = 1, .chromatic = false},
		                                   kTransposeStep))
		    .to_equal(Error::NONE);
		const std::string transposed = ne::model_digest() + " scroll=" + std::to_string(clip->yScroll);
		expect(deluge::edits::change_scale(*currentSong,
		                                   scale::EnterScaleMode{.clip = {.clip_id = clip->id()}, .root = 0}))
		    .to_equal(Error::NONE);
		const std::string entered = ne::model_digest() + " scroll=" + std::to_string(clip->yScroll);
		expect(deluge::edits::change_scale(*currentSong, scale::Transpose{.amount = 2, .chromatic = false},
		                                   kTransposeStep))
		    .to_equal(Error::NONE);
		const std::string last = ne::model_digest() + " scroll=" + std::to_string(clip->yScroll);
		expect(last).not_().to_equal(entered, "the transpose moved the clip now in scale mode");
		press_undo(run);
		expect(ne::model_digest() + " scroll=" + std::to_string(clip->yScroll)).to_equal(entered);
		press_undo(run);
		expect(ne::model_digest() + " scroll=" + std::to_string(clip->yScroll)).to_equal(transposed);
		press_undo(run);
		expect(ne::model_digest() + " scroll=" + std::to_string(clip->yScroll)).to_equal(start);
		press_redo(run);
		press_redo(run);
		press_redo(run);
		expect(ne::model_digest() + " scroll=" + std::to_string(clip->yScroll)).to_equal(last);
	});

	it("puts the key back before the rows, a note edit after the change undone first", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		const project::SongKey start_key = currentSong->project.scale.song_key();
		const std::string start = notes_digest();
		expect(deluge::edits::change_scale(*currentSong, scale::SetPresetScale{.scale = deluge::test::preset(
		                                                                           "pentatonicMinor")}))
		    .to_equal(Error::NONE);
		const project::SongKey changed_key = currentSong->project.scale.song_key();
		const std::string changed = notes_digest();
		expect(changed_key).not_().to_equal(start_key, "the change moved the key");
		// A note made under the new key, on a square with no note: its row is laid out by that key
		run.feed({Step::pad(9, 3, true), Step::pad(9, 3, false)});
		const std::string noted = notes_digest();
		expect(noted).not_().to_equal(changed, "the press made a note");
		press_undo(run);
		expect(currentSong->project.scale.song_key()).to_equal(changed_key);
		expect(notes_digest()).to_equal(changed);
		press_undo(run);
		expect(currentSong->project.scale.song_key()).to_equal(start_key);
		expect(notes_digest()).to_equal(start);
		press_redo(run);
		press_redo(run);
		expect(currentSong->project.scale.song_key()).to_equal(changed_key);
		expect(notes_digest()).to_equal(noted);
	});

	it("undoes a song transpose, the Y encoder's in the song view, as a step of its own", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		actionLogger.deleteAllLogs();
		const project::SongKey before = currentSong->project.scale.song_key();
		const std::string start = ne::model_digest();
		expect(currentSong->transpose(2)).to_equal(true);
		const project::SongKey after = currentSong->project.scale.song_key();
		expect(after.key.root).to_equal(static_cast<int16_t>(before.key.root + 2));
		const std::string transposed = ne::model_digest();
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		press_undo(run);
		expect(currentSong->project.scale.song_key()).to_equal(before);
		press_redo(run);
		expect(currentSong->project.scale.song_key()).to_equal(after);
		expect(ne::model_digest()).to_equal(transposed);
		press_undo(run);
		expect(ne::model_digest()).to_equal(start);
	});

	it("gives a merged row its automated set back", _ {
		spec::SongFixture f = scale_song({65, 66}); // F, and F# an accidental
		const ViewUp view;
		automate_mpe(f, 66);
		actionLogger.deleteAllLogs();
		const ScaleSeen before = seen(f);
		const LaneSeen lane = mpe_seen(f, 66);
		expect(lane.nodes.size()).to_equal(std::size_t{2});
		// Sharpening F moves it onto F#: the two rows merge into one
		expect(deluge::edits::change_scale(*f.song, scale::ChangeDegree{.y_visual_within_octave = 3, .by = 1}))
		    .to_equal(Error::NONE);
		const ScaleSeen merged = seen(f);
		expect(merged.rows.size()).to_equal(std::size_t{1});
		expect(undo()).to_equal(true);
		expect(seen(f)).to_equal(before);
		expect(mpe_seen(f, 66)).to_equal(lane);
		expect(redo()).to_equal(true);
		expect(seen(f)).to_equal(merged);
	});

	it("undoes a user-scale learn", _ {
		spec::SongFixture f = scale_song({60, 61, 64, 66, 69}); // C, C#, E, F#, A: no preset scale
		const ViewUp view;
		const ScaleSeen before = seen(f);
		expect(deluge::edits::change_scale(*f.song, scale::LearnUserScale{})).to_equal(Error::NONE);
		const ScaleSeen learnt = seen(f);
		expect(learnt.key.user_scale.empty()).to_equal(false);
		expect(learnt.key).not_().to_equal(before.key, "the learn moved the mode");
		expect(undo()).to_equal(true);
		expect(seen(f)).to_equal(before);
		expect(redo()).to_equal(true);
		expect(seen(f)).to_equal(learnt);
	});

	it("takes the file's key on a load, with no edit any step would miss", _ {
		spec::SongFixture f = scale_song({60});
		{
			const project::LaneWriteScope fresh{project::LaneWrite::Fresh};
			f.song->project.write_song_key(project::kUnrecorded).key().root = 7;
		}
		const project::SongKey saved = f.song->project.scale.song_key();
		const std::string json = spec::saved_json(*f.song);
		expect(json.empty()).to_equal(false);
		project::reset_unheld_record_edits();
		Song* loaded = spec::load_song(json, deluge::storage::DocumentFormat::JSON);
		expect(loaded).not_().to_be_null();
		if (loaded != nullptr) {
			expect(loaded->project.scale.song_key()).to_equal(saved);
		}
		expect(project::unheld_record_edits()).to_equal(uint32_t{0});
		spec::make_current(f.song);
	});

	it("takes each clip back to its scroll before the change", _ {
		ne::TwinRun run{ne::SongKind::SYNTH};
		run.begin();
		InstrumentClip* clip = getCurrentInstrumentClip();
		if (!clip->in_scale_mode()) {
			expect(deluge::edits::change_scale(*currentSong, scale::EnterScaleMode{
			                                                     .clip = {.clip_id = clip->id()}, .root = 0}))
			    .to_equal(Error::NONE);
		}
		const int32_t scroll = clip->yScroll;
		const project::SongKey key = currentSong->project.scale.song_key();
		expect(deluge::edits::change_scale(*currentSong, scale::ChangeRoot{.root = 5})).to_equal(Error::NONE);
		const int32_t moved = clip->yScroll;
		expect(moved).not_().to_equal(scroll, "the root change scrolled the clip");
		press_undo(run);
		expect(clip->yScroll).to_equal(scroll);
		expect(currentSong->project.scale.song_key()).to_equal(key);
		press_redo(run);
		expect(clip->yScroll).to_equal(moved);
	});
});
// clang-format on

DELUGE_SPEC(scale_records_spec, scale_records)
