// A clip-wide edit's lanes through undo and redo: each lane it changed comes back node for node and in its clip value,
// a run of the edit merged into one step comes back as one, and a lane changed behind the record refuses the undo,
// left as it is.
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "instruments/classic/cables.h"
#include "instruments/classic/params.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_param_value.h"
#include "model/edits/set_patch_cable.h"
#include "model/edits/shift_clip.h"
#include "model/edits/shift_note_row.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "support/song_fixture.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

#include <cstdint>
#include <optional>
#include <ostream>
#include <vector>

using namespace deluge::ui::scenes;
namespace project = deluge::project;
namespace classic = deluge::instruments::classic;

namespace {

/// What undo and redo must give back of a lane: its nodes and its clip offset.
struct LaneSeen {
	std::vector<project::RelativeParamNode> nodes;
	int64_t clip_offset{0};
	bool operator==(const LaneSeen&) const = default;
};

std::ostream& operator<<(std::ostream& out, const LaneSeen& lane) {
	out << "{offset " << lane.clip_offset << ":";
	for (const project::RelativeParamNode& node : lane.nodes) {
		out << " " << node.pos << "=" << node.offset() << (node.interpolated() ? "i" : "");
	}
	return out << "}";
}

LaneSeen seen(Song& song, const project::ParamAddress& address) {
	const project::DocAutoParam* lane = song.project.resolveParam(address);
	if (lane == nullptr) {
		return {.nodes = {}, .clip_offset = -1};
	}
	return {.nodes = {lane->nodes().begin(), lane->nodes().end()}, .clip_offset = lane->clip_offset};
}

std::vector<LaneSeen> seen_all(Song& song, const std::vector<project::ParamAddress>& addresses) {
	std::vector<LaneSeen> out;
	for (const project::ParamAddress& address : addresses) {
		out.push_back(seen(song, address));
	}
	return out;
}

/// Automates @p address with two regions, as the editor writes them, outside any step.
bool automate(Song& song, const project::ParamAddress& address, int32_t low, int32_t high) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetParamValue first{address, low, 0, 12};
	deluge::edits::SetParamValue second{address, high, 30, 12};
	const bool written =
	    deluge::edits::apply(ctx, first) == Error::NONE && deluge::edits::apply(ctx, second) == Error::NONE;
	actionLogger.deleteAllLogs();
	return written;
}

project::ParamAddress synth_lane(const spec::SongFixture& f, project::ParamTarget target) {
	return project::ParamAddress::of(project::OwnerId::instrument(*f.instrument->id()), target, f.clip->id());
}

/// A synth clip automated on two params, its expression and a cable's depth; the addresses of those lanes.
std::vector<project::ParamAddress> automated_synth(spec::SongFixture& f) {
	const project::ParamAddress lpf = synth_lane(f, {project::ParamSpace::ENGINE, classic::param::kLpfFrequency});
	const project::ParamAddress resonance = synth_lane(f, {project::ParamSpace::ENGINE, classic::param::kLpfResonance});
	std::vector<project::ParamAddress> lanes{lpf, resonance};
	(void)f.clip->paramManager.getOrCreateExpressionParamSet();
	lanes.push_back(synth_lane(f, {project::ParamSpace::EXPRESSION, deluge::plugin::ParamId{0}}));
	if (const std::optional<deluge::plugin::ParamId> depth =
	        classic::cable_depth_id(classic::PatchSource::LfoGlobal1, classic::param::kLpfFrequency)) {
		const project::ParamAddress cable = synth_lane(f, {project::ParamSpace::ENGINE, *depth});
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetPatchCable make{cable, 1 << 28, classic::Polarity::Bipolar};
		if (deluge::edits::apply(ctx, make) == Error::NONE) {
			lanes.push_back(cable);
		}
	}
	for (const project::ParamAddress& lane : lanes) {
		(void)automate(*f.song, lane, 0x10000000, 0x30000000);
	}
	actionLogger.deleteAllLogs();
	return lanes;
}

Error shift_clip(spec::SongFixture& f, int32_t amount) {
	deluge::edits::Context ctx{*f.song, f.song->project};
	deluge::edits::ShiftClip shift{{f.clip->id()}, amount, true, true};
	return deluge::edits::apply(ctx, shift,
	                            deluge::edits::StepOpening{.type = ActionType::CLIP_HORIZONTAL_SHIFT,
	                                                       .addition = ActionAddition::ALLOWED,
	                                                       .join_same_scope_only = true});
}

/// A view as the root UI for the leg's life: an undo step opens only with a view as the current UI.
struct ViewUp {
	ViewUp() { changeRootUI(&sessionView); }
	~ViewUp() { nullifyUIs(); }
	ViewUp(const ViewUp&) = delete;
	ViewUp& operator=(const ViewUp&) = delete;
	ViewUp(ViewUp&&) = delete;
	ViewUp& operator=(ViewUp&&) = delete;
};

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

} // namespace

// clang-format off
describe lane_records("a clip-wide edit's lanes through undo and redo", ${
	it("restores every lane of a clip shift undone and redone", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		expect(lanes.size()).to_equal(std::size_t{4});
		const std::vector<LaneSeen> before = seen_all(*f.song, lanes);
		expect(shift_clip(f, 5)).to_equal(Error::NONE);
		const std::vector<LaneSeen> after = seen_all(*f.song, lanes);
		expect(after).not_().to_equal(before);
		expect(undo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(before);
		expect(redo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("restores a kit row's lanes after its row shift", _ {
		spec::SongFixture f = spec::make_kit_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		SoundDrum* drum = spec::add_drum<SoundDrum>(f);
		NoteRow* row = f.clip->getNoteRowForDrum(drum);
		const project::ParamAddress lpf = project::ParamAddress::of(
		    project::OwnerId::drum(*drum->id()), {project::ParamSpace::ENGINE, classic::param::kLpfFrequency},
		    f.clip->id());
		expect(automate(*f.song, lpf, 0x10000000, 0x30000000)).to_equal(true);
		const LaneSeen before = seen(*f.song, lpf);
		const std::optional<project::NoteRowAddress> address = deluge::bridge::address_of(*f.clip, *row);
		expect(address.has_value()).to_equal(true);
		if (address) {
			deluge::edits::Context ctx{*f.song, f.song->project};
			deluge::edits::ShiftNoteRow shift{*address, 7, true, true};
			expect(deluge::edits::apply(ctx, shift,
			                            deluge::edits::StepOpening{.type = ActionType::NOTEROW_HORIZONTAL_SHIFT,
			                                                       .addition = ActionAddition::ALLOWED,
			                                                       .join_same_scope_only = true}))
			    .to_equal(Error::NONE);
			const LaneSeen after = seen(*f.song, lpf);
			expect(after).not_().to_equal(before);
			expect(undo()).to_equal(true);
			expect(seen(*f.song, lpf)).to_equal(before);
			expect(redo()).to_equal(true);
			expect(seen(*f.song, lpf)).to_equal(after);
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("restores every lane of a run of three clip shifts undone as one step", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		const std::vector<LaneSeen> before = seen_all(*f.song, lanes);
		expect(shift_clip(f, 5)).to_equal(Error::NONE);
		expect(shift_clip(f, 3)).to_equal(Error::NONE);
		expect(shift_clip(f, -11)).to_equal(Error::NONE);
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		const std::vector<LaneSeen> after = seen_all(*f.song, lanes);
		expect(undo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(before);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		expect(redo()).to_equal(true);
		expect(seen_all(*f.song, lanes)).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("undoes the automation editor's lane shift", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		const LaneSeen before = seen(*f.song, lanes[0]);
		deluge::gui::shell_host::automation_edits().shift(lanes[0], 5);
		const LaneSeen after = seen(*f.song, lanes[0]);
		expect(after).not_().to_equal(before);
		expect(undo()).to_equal(true);
		expect(seen(*f.song, lanes[0])).to_equal(before);
		expect(redo()).to_equal(true);
		expect(seen(*f.song, lanes[0])).to_equal(after);
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});

	it("refuses the undo of a lane changed behind its record, and leaves the lane", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::vector<project::ParamAddress> lanes = automated_synth(f);
		expect(shift_clip(f, 5)).to_equal(Error::NONE);
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		project::DocAutoParam* lane = f.song->project.resolveParam(lanes[0]);
		expect(lane).not_().to_be_null();
		if (lane != nullptr) {
			{
				// A write the history holds no record of, as a slip would make it
				const project::LaneWriteScope scope{project::LaneWrite::Edit};
				std::ignore = lane->write_nodes().insertSorted(1);
			}
			const LaneSeen changed = seen(*f.song, lanes[0]);
			expect(undo()).to_equal(false);
			expect(seen(*f.song, lanes[0])).to_equal(changed);
			expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		}
		actionLogger.deleteAllLogs();
		spec::make_current(nullptr);
	});
});
// clang-format on

DELUGE_SPEC(lane_records_spec, lane_records)
