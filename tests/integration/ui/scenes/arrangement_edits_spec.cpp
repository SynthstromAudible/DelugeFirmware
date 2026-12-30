/// @file
/// @brief The host's `ArrangementEdits` on the arranged song: what each edit makes of the arrangement, its undo step,
///        and each refusal.

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/edits/reversible_edit.h"
#include "model/edits/write_recorder.h"
#include "modulation/action/action_type.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "project/record_store.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "support/arranger_rig.h"
#include "support/pattern_card.h"
#include "support/popup_capture.h"
#include "ui/scenes/bind/ports/error_code.h"
#include "ui/scenes/services/track_notices.h"

#include "gui/ui/shell_host/arrangement_edits.h"
#include "gui/ui/shell_host/transport_actions.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "model/action/action_logger.h"
#include "model/channel/instance_copy.h"
#include "model/clip/clip.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/take_writes.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "playback/recording_pass.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_edit.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/transport_actions.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

#include "definitions_cxx.hpp"
#include "model/action/step_owner.h"
#include "model/edits/reversible_edit.h"
#include "modulation/action/action_type.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/param_automation.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "project/record_store.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include <cstdint>
#include <expected>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.l10n;

namespace ar = deluge::ui::test::arranger;
namespace spec = deluge::ui::scenes::spec;
using deluge::ui::scenes::bind::EditRefusal;
using deluge::ui::scenes::bind::InstancePlace;

namespace {

/// @brief The arranged song with the arranger as the root, where its gestures run: an undo step opens only on a
///        root view. The rig takes the UIs down when it goes.
struct ArrangerRig {
	ar::Rig rig{ar::SongKind::ARRANGED};
	ArrangerRig() { setRootUILowLevel(&arrangerView); }
	ArrangerRig(const ArrangerRig&) = delete;
	ArrangerRig& operator=(const ArrangerRig&) = delete;
};

/// @brief The refusal @p r holds, or -1 for none.
template <typename T>
int refusal_of(const std::expected<T, EditRefusal>& r) {
	return r ? -1 : static_cast<int>(r.error());
}

/// @return @p r's refusal as a number; -1 for none.
template <typename T>
int refusal_of(const std::expected<T, deluge::ui::scenes::bind::InstanceRefusal>& r) {
	return r ? -1 : static_cast<int>(r.error().why);
}

/// @brief The song volume's lane, its automated flag raised as a write raises it; none where the song has none.
std::optional<deluge::bridge::LaneTarget> song_volume() {
	const deluge::project::ParamAddress volume{
	    .owner = deluge::project::OwnerId::song(),
	    .space = deluge::project::ParamSpace::ENGINE,
	    .id = deluge::bridge::paramIdOf(deluge::modulation::params::Kind::UnpatchedGlobal,
		                                deluge::modulation::params::UNPATCHED_VOLUME)};
	return deluge::bridge::lane_exact(*currentSong, volume);
}

/// @brief One node a leg gives a lane: its position, value and whether it ramps into it.
struct NodeAt {
	int32_t pos;
	int32_t value;
	bool ramp;
};

/// @brief Gives the song volume's lane @p nodes, flagged automated as a write flags it, outside any step.
void set_nodes(const deluge::bridge::LaneTarget& lane, std::initializer_list<NodeAt> nodes) {
	deluge::project::DocAutoParam& doc = *deluge::bridge::doc_of(lane);
	const deluge::project::LaneFrame frame = deluge::bridge::frame_of(lane);
	{
		const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Fresh};
		for (const NodeAt& node : nodes) {
			(void)deluge::project::setNodeAtPos(frame, doc, node.pos, node.value, node.ramp);
		}
	}
	lane.collection->notifyParamModifiedInSomeWay(
	    lane, {.automation_changed = true, .automated_before = false, .automated_now = true});
}

/// @brief @p lane's nodes, each its position, offset and whether it ramps, flattened, and its clip offset last.
std::vector<int64_t> nodes_of(const deluge::bridge::LaneTarget& lane) {
	const deluge::project::DocAutoParam& doc = *deluge::bridge::doc_of(lane);
	std::vector<int64_t> out;
	for (const deluge::project::RelativeParamNode& node : doc.nodes()) {
		out.insert(out.end(), {node.pos, node.offset(), node.interpolated() ? 1 : 0});
	}
	out.push_back(doc.clip_offset);
	return out;
}

/// @return The track at @p index's output.
Output& output_at(int32_t index) {
	return *currentSong->getOutputFromIndex(index);
}

/// @brief Applies @p edit in a new step, or into @p step when given.
Error apply_edit(deluge::edits::ReversibleEdit& edit, Action* step = nullptr) {
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	if (step != nullptr) {
		return deluge::edits::apply(ctx, edit, step);
	}
	return deluge::edits::apply(
	    ctx, edit, deluge::edits::StepOpening{.type = ActionType::MISC, .addition = ActionAddition::NOT_ALLOWED});
}

/// @brief A take on @p output of its first session clip at @p pos, one bar long, its instance undoable in its pass's
///        step, committed and ended.
void take_at(Output& output, Clip& clip, int32_t pos) {
	(void)deluge::channel::begin_take_instance(output, clip, pos, ar::bar(), true);
	deluge::channel::commit_instance_copies(*currentSong);
	deluge::channel::end_take_instances(output);
	deluge::channel::commit_instance_copies(*currentSong);
	deluge::channel::forget_take_added(output);
}

/// @return The positions of the track at @p index's instances.
std::vector<int32_t> positions(int32_t index) {
	std::vector<int32_t> out;
	for (const auto& v : ar::instances(index)) {
		out.push_back(v.pos);
	}
	return out;
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

} // namespace

// clang-format off
describe arrangement_edits("scenes/arranger the host's ArrangementEdits", $ {
	it("adds an instance on empty time, cut short of the next, in one undo step", _ {
		ArrangerRig rig;
		auto& edits = deluge::gui::shell_host::arrangement_edits();
		const int32_t depth = ar::undo_depth();
		const auto made = edits.add_instance(InstancePlace{.track = ar::track(0), .pos = 6 * ar::bar()},
		                                     ar::session_clip(0), 4 * ar::bar());
		expect(refusal_of(made)).to_equal(-1);
		const auto after = ar::instances(0);
		expect(after.size()).to_equal(size_t{4});
		expect(after[1].pos).to_equal(6 * ar::bar());
		expect(after[1].length).to_equal(2 * ar::bar()); // the arrangement-only instance starts at bar 8
		expect(std::to_underlying(after[1].id)).to_equal(std::to_underlying(*made));
		expect(ar::undo_depth()).to_equal(depth + 1);
	});

	it("removes the last instance of an arrangement-only clip, and the clip with it", _ {
		ArrangerRig rig;
		const auto only = ar::instances(0)[1];
		const uint32_t clip_id = only.clip->id();
		const int32_t depth = ar::undo_depth();
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().remove_instance(ar::track(0), only.id)))
		    .to_equal(-1);
		expect(ar::undo_depth()).to_equal(depth + 1);
		expect(currentSong->clipForId(clip_id)).to_be_null();
		expect(ar::instances(0).size()).to_equal(size_t{2});
	});

	it("shortens an instance, and lengthens it only as far as the next", _ {
		ArrangerRig rig;
		auto& edits = deluge::gui::shell_host::arrangement_edits();
		const auto first = ar::instances(0)[0];
		expect(refusal_of(edits.resize_instance(ar::track(0), first.id, ar::bar()))).to_equal(-1);
		expect(ar::instances(0)[0].length).to_equal(ar::bar());
		expect(refusal_of(edits.resize_instance(ar::track(0), first.id, 20 * ar::bar()))).to_equal(-1);
		expect(ar::instances(0)[0].length).to_equal(8 * ar::bar()); // the arrangement-only instance starts at bar 8
	});

	it("moves an instance between the audio tracks and refuses an overlap or a synth track", _ {
		ArrangerRig rig;
		auto& edits = deluge::gui::shell_host::arrangement_edits();
		const auto audio = ar::instances(4)[0];
		// An audio track whose session clip is active takes no instance: the second track's is stopped first
		for (Clip* clip : currentSong->live.clips.session_clips) {
			if (clip->output == currentSong->getOutputFromIndex(5)) {
				clip->activeIfNoSolo = false;
			}
		}
		expect(refusal_of(edits.move_instance(ar::track(4), audio.id, {.track = ar::track(5), .pos = 2 * ar::bar()})))
		    .to_equal(-1);
		expect(ar::instances(5).size()).to_equal(size_t{1});
		for (const auto& moved : ar::instances(5)) {
			expect(std::to_underlying(moved.id)).to_equal(std::to_underlying(audio.id)); // the id travels with it
		}
		expect(refusal_of(edits.move_instance(ar::track(5), audio.id, {.track = ar::track(0), .pos = 0})))
		    .to_equal(static_cast<int>(EditRefusal::NotAudio));
		const auto synth = ar::instances(0)[2];
		expect(refusal_of(edits.move_instance(ar::track(0), synth.id, {.track = ar::track(0), .pos = ar::bar()})))
		    .to_equal(static_cast<int>(EditRefusal::Overlaps));
		expect(ar::instances(0)[2].pos).to_equal(12 * ar::bar());
	});

	it("points an instance at a session clip with that clip's length, and at none keeping its length", _ {
		ArrangerRig rig;
		auto& edits = deluge::gui::shell_host::arrangement_edits();
		const auto empty = ar::instances(0)[2];
		const int32_t depth = ar::undo_depth();
		expect(refusal_of(edits.set_instance_clip(ar::track(0), empty.id, ar::session_clip(0)))).to_equal(-1);
		expect(ar::undo_depth()).to_equal(depth + 1);
		expect(ar::instances(0)[2].clip).to_equal(currentSong->live.clips.session_clips[0]);
		expect(ar::instances(0)[2].length).to_equal(currentSong->live.clips.session_clips[0]->loopLength());
		const auto first = ar::instances(0)[0];
		expect(refusal_of(edits.set_instance_clip(ar::track(0), first.id, std::nullopt))).to_equal(-1);
		expect(ar::undo_depth()).to_equal(depth + 1); // the held instance's step, joined
		expect(ar::instances(0)[0].clip).to_be_null();
		expect(ar::instances(0)[0].length).to_equal(first.length);
	});

	it("empties an instance and sets the length the hold asks for in one step, which one undo takes back", _ {
		ArrangerRig rig;
		auto& edits = deluge::gui::shell_host::arrangement_edits();
		const auto first = ar::instances(0)[0];
		const int32_t depth = ar::undo_depth();
		expect(refusal_of(edits.set_instance_clip(ar::track(0), first.id, std::nullopt))).to_equal(-1);
		expect(refusal_of(edits.resize_instance(ar::track(0), first.id, 3 * ar::bar()))).to_equal(-1);
		expect(ar::undo_depth()).to_equal(depth + 1);
		expect(ar::instances(0)[0].clip).to_be_null();
		expect(ar::instances(0)[0].length).to_equal(3 * ar::bar());
		deluge::gui::shell_host::transport_actions().undo(false);
		expect(ar::instances(0)[0].clip).to_equal(first.clip);
		expect(ar::instances(0)[0].length).to_equal(first.length);
	});

	it("gives an empty instance its own clip, and makes another instance's clip unique", _ {
		ArrangerRig rig;
		auto& edits = deluge::gui::shell_host::arrangement_edits();
		const auto empty = ar::instances(0)[2];
		const auto given = edits.give_clip(ar::track(0), empty.id);
		expect(refusal_of(given)).to_equal(-1);
		expect(ar::instances(0)[2].clip).not_().to_be_null();
		expect(ar::instances(0)[2].clip->isArrangementOnlyClip()).to_be_true();
		expect(ar::instances(0)[2].clip->id()).to_equal(static_cast<uint32_t>(*given));
		const auto first = ar::instances(0)[0];
		const auto white = edits.clone_to_white(ar::track(0), first.id);
		expect(refusal_of(white)).to_equal(-1);
		expect(ar::instances(0)[0].clip->id()).to_equal(static_cast<uint32_t>(*white));
		expect(ar::instances(0)[0].clip->isArrangementOnlyClip()).to_be_true();
	});

	it("moves an arrangement-only clip into the session, and refuses an empty instance", _ {
		ArrangerRig rig;
		auto& edits = deluge::gui::shell_host::arrangement_edits();
		const auto only = ar::instances(0)[1];
		const auto moved = edits.move_to_session(ar::track(0), only.id, 0);
		expect(refusal_of(moved)).to_equal(-1);
		expect(moved->clip_id).to_equal(only.clip->id());
		expect(only.clip->isArrangementOnlyClip()).to_be_false();
		expect(currentSong->live.clips.session_clips.getIndexForClip(only.clip)).not_().to_equal(-1);
		const auto empty = ar::instances(0)[2];
		expect(refusal_of(edits.move_to_session(ar::track(0), empty.id, 0)))
		    .to_equal(static_cast<int>(EditRefusal::EmptyInstance));
	});

	it("says an instance edit's error, and that an empty instance may not move to the session; nothing else", _ {
		using deluge::ui::scenes::bind::InstanceRefusal;
		using deluge::ui::scenes::spec::PopupEvent;
		const auto said = [](InstanceRefusal refusal) {
			deluge::ui::scenes::spec::PopupCapture popups;
			deluge::ui::scenes::services::show_instance_refusal(std::expected<void, InstanceRefusal>{
			    std::unexpect, refusal});
			return popups.events();
		};
		const std::vector<PopupEvent> failed = said(
		    {EditRefusal::InsufficientRam,
		     deluge::ui::scenes::bind::ErrorCode{.code = static_cast<int16_t>(deluge::Error::INSUFFICIENT_RAM)}});
		expect(failed.size()).to_equal(size_t{1});
		if (failed.size() == 1) {
			expect(static_cast<int>(failed[0].kind)).to_equal(static_cast<int>(PopupEvent::Kind::ERROR_CODE));
		}
		const std::vector<PopupEvent> empty = said(EditRefusal::EmptyInstance);
		expect(empty.size()).to_equal(size_t{1});
		if (empty.size() == 1) {
			expect(empty[0].text).to_equal(std::string{
			    deluge::ui::l10n::c_str(deluge::ui::l10n::TextId::EmptyClipInstancesCantBeMovedToTheSession)});
		}
		expect(said(EditRefusal::Overlaps).size()).to_equal(size_t{0});
	});

	it("inserts time after a position on every track, as one undo step", _ {
		ArrangerRig rig;
		const int32_t depth = ar::undo_depth();
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().shift_time(4 * ar::bar(), ar::bar())))
		    .to_equal(-1);
		expect(ar::instances(0)[1].pos).to_equal(9 * ar::bar());
		expect(ar::instances(0)[0].pos).to_equal(0);
		expect(ar::undo_depth()).to_equal(depth + 1);
	});

	it("joins a second insert into the step at the scroll it began at, and opens a step of its own once scrolled", _ {
		ArrangerRig rig;
		const int32_t depth = ar::undo_depth();
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().shift_time(4 * ar::bar(), ar::bar())))
		    .to_equal(-1);
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().shift_time(4 * ar::bar(), ar::bar())))
		    .to_equal(-1);
		expect(ar::undo_depth()).to_equal(depth + 1);
		currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] += ar::bar();
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().shift_time(4 * ar::bar(), ar::bar())))
		    .to_equal(-1);
		expect(ar::undo_depth()).to_equal(depth + 2);
		currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] -= ar::bar();
	});

	it("undoing inserted time moves the song's automation back, a fade it stretched playing as before (#5425)", _ {
		ArrangerRig rig;
		const std::optional<deluge::bridge::LaneTarget> lane = song_volume();
		expect(lane.has_value()).to_be_true();
		if (!lane) {
			return;
		}
		deluge::project::DocAutoParam& doc = *deluge::bridge::doc_of(*lane);
		const deluge::project::LaneFrame frame = deluge::bridge::frame_of(*lane);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			(void)deluge::project::setNodeAtPos(frame, doc, 0, 0, false);
			(void)deluge::project::setNodeAtPos(frame, doc, 72, 7200, true);
		}
		lane->collection->notifyParamModifiedInSomeWay(
		    *lane, {.automation_changed = true, .automated_before = false, .automated_now = true});
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().shift_time(24, 24))).to_equal(-1);
		deluge::gui::shell_host::transport_actions().undo(false);
		std::vector<int32_t> wrong;
		for (int32_t tick = 0; tick <= 72; ++tick) {
			if (deluge::project::getValueAtPos(frame, doc, tick, 2147483647) != tick * 100) {
				wrong.push_back(tick);
			}
		}
		expect(std::pair{doc.nodes().size(), wrong}).to_equal(std::pair{std::size_t{2}, std::vector<int32_t>{}});
	});

	it("deletes time, the instances it would move before the position removed", _ {
		ArrangerRig rig;
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().shift_time(8 * ar::bar(), -4 * ar::bar())))
		    .to_equal(-1);
		const auto after = ar::instances(0);
		expect(after.size()).to_equal(size_t{2});
		expect(after[1].pos).to_equal(8 * ar::bar()); // bar 12's instance
	});

	it("an instance edit that writes its track twice reads its own first write", _ {
		ArrangerRig rig;
		const auto before = ar::instances(0);
		const deluge::project::Shared<deluge::project::Track> held =
		    currentSong->project.topology.track_version(ar::track(0)); // the next write copies
		deluge::edits::ShiftInstances shift{ar::track(0), {before[1].id, before[2].id}, ar::bar()};
		expect(apply_edit(shift)).to_equal(Error::NONE);
		const auto after = ar::instances(0);
		expect(std::pair{after[1].pos, after[2].pos})
		    .to_equal(std::pair{before[1].pos + ar::bar(), before[2].pos + ar::bar()});
		expect(undo()).to_equal(true);
		expect(positions(0)).to_equal(std::vector<int32_t>{before[0].pos, before[1].pos, before[2].pos});
	});

	it("a newer take's step undoes behind an older pass's later instance", _ {
		ArrangerRig rig;
		Output& output = output_at(0);
		Clip& clip = *currentSong->clipForId(std::to_underlying(ar::session_clip(0)));
		const std::vector<int32_t> was = positions(0);
		deluge::playback::begin_pass();
		const deluge::playback::RecordingPass older = deluge::playback::current_pass();
		take_at(output, clip, 40 * ar::bar());
		deluge::playback::begin_pass();
		take_at(output, clip, 48 * ar::bar());
		// The older pass's drain records an instance after the newer pass's step
		Action* older_step = actionLogger.step_for(ActionType::RECORD, StepOwner{older});
		deluge::edits::AddInstance later{ar::track(0), {.clip = ar::session_clip(0), .pos = 56 * ar::bar(), .length = ar::bar()}};
		expect(apply_edit(later, older_step)).to_equal(Error::NONE);
		expect(undo()).to_equal(true);
		std::vector<int32_t> kept = was;
		kept.push_back(40 * ar::bar());
		kept.push_back(56 * ar::bar());
		expect(positions(0)).to_equal(kept);
	});

	it("undoes a take whose made clip's row was written past what its step held", _ {
		ArrangerRig rig;
		Output& output = output_at(0);
		auto& source = *static_cast<InstrumentClip*>(currentSong->clipForId(std::to_underlying(ar::session_clip(0))));
		const std::vector<int32_t> was = positions(0);
		const std::size_t clips_were = currentSong->live.clips.arrangement_only_clips.size();
		actionLogger.deleteAllLogs();
		Action* step = actionLogger.getNewAction(ActionType::ARRANGEMENT_RECORD, ActionAddition::NOT_ALLOWED);
		expect(step).not_().to_be_null();
		if (step != nullptr) {
			// The take's clip, made as the render makes one, with a row its repeats write in the take's frame
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, &source);
			expect(source.clone(stack, true)).to_equal(Error::NONE);
			auto* take = static_cast<InstrumentClip*>(stack->getTimelineCounter());
			take->setSection(255);
			expect(deluge::channel::note_made_clip(*take, deluge::model::ClipList::ARRANGEMENT_ONLY, 0,
			                                       deluge::channel::MadeKind::TAKE))
			    .to_equal(true);
			deluge::channel::hand_in_made_clips(*currentSong);
			(void)deluge::channel::begin_take_instance(output, *take, 40 * ar::bar(), ar::bar());
			deluge::channel::commit_instance_copies(*currentSong);
			spec::add_note(take, 60, 0, 12);
			deluge::edits::record_take_writes(*currentSong, step, [&] {
				spec::add_note(take, 60, 24, 12);
				take->setLoopLength(2 * ar::bar());
			});
			// The render's writes since, which no frame holds: the frame's own note lengthened, as a held note is
			if (NoteRow* row = take->getNoteRowForYNote(60); row != nullptr) {
				if (Note* note = row->write_notes().try_get(row->notes().first_at_or_after(24))) {
					note->length = 30;
				}
			}
			take->setLoopLength(3 * ar::bar());
			deluge::channel::end_take_instances(output);
			deluge::channel::finish_take(*currentSong);
			actionLogger.closeAction(ActionType::ARRANGEMENT_RECORD);
		}
		expect(undo()).to_equal(true);
		expect(positions(0)).to_equal(was);
		expect(currentSong->live.clips.arrangement_only_clips.size()).to_equal(clips_were);
	});

	it("undo of removing an instance and its clip brings both back", _ {
		ArrangerRig rig;
		const auto only = ar::instances(0)[1];
		const uint32_t clip_id = only.clip->id();
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().remove_instance(ar::track(0), only.id)))
		    .to_equal(-1);
		expect(undo()).to_equal(true);
		const auto back = ar::instances(0);
		expect(back.size()).to_equal(size_t{3});
		expect(std::pair{std::to_underlying(back[1].id), back[1].clip != nullptr ? back[1].clip->id() : 0u})
		    .to_equal(std::pair{std::to_underlying(only.id), clip_id});
	});

	it("an instance edit's undo is refused where the result would overlap", _ {
		ArrangerRig rig;
		const auto inst = ar::instances(0)[1];
		deluge::edits::ResizeInstance shrink{ar::track(0), inst.id, inst.length / 2};
		expect(apply_edit(shrink)).to_equal(Error::NONE);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Runtime};
			deluge::edits::Context ctx{*currentSong, currentSong->project};
			(void)deluge::edits::writes::insert(ctx, output_at(0), nullptr, inst.pos + inst.length / 2, inst.length / 4);
		}
		expect(undo()).to_equal(false);
		expect(ar::instances(0)[1].length).to_equal(inst.length / 2);
	});

	it("refuses to remove an instance its track's record does not hold, opening no undo step", _ {
		ArrangerRig rig;
		const auto only = ar::instances(0)[1];
		// The record loses the instance while the published track table still lists it: the removal has nothing to
		// remove.
		deluge::project::Topology& topology = currentSong->project.topology;
		expect(std::ranges::count(topology.tracks(), ar::track(0), &deluge::project::Track::id)).to_equal(std::ptrdiff_t{1});
		const deluge::project::LaneWriteScope seed1{deluge::project::LaneWrite::Fresh}; // the spec's seed
		std::optional<deluge::project::RecordWriter<deluge::project::Track>> writer = topology.write_track(ar::track(0), deluge::edits::sink<deluge::project::TrackRecords>(currentSong->project));
		deluge::project::Track* record = writer ? &**writer : nullptr;
		if (record == nullptr) {
			return;
		}
		const deluge::project::Instance kept = *record->instances.find(only.id);
		record->instances.erase(only.id);
		const int32_t depth = ar::undo_depth();
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().remove_instance(ar::track(0), only.id)))
		    .to_equal(static_cast<int>(EditRefusal::NothingThere));
		expect(ar::undo_depth()).to_equal(depth);
		record->instances.insert(kept);
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().remove_instance(ar::track(0), deluge::project::InstanceId{0xFFFFFF})))
		    .to_equal(static_cast<int>(EditRefusal::NothingThere));
		expect(ar::undo_depth()).to_equal(depth);
	});

	it("refuses an insert that would carry the arrangement past its limit, changing nothing", _ {
		ArrangerRig rig;
		const int32_t depth = ar::undo_depth();
		// The arrangement ends at bar 13: room for an insert up to the limit less that
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().shift_time(0, kMaxSequenceLength)))
		    .to_equal(static_cast<int>(EditRefusal::BreachesMaxLength));
		expect(ar::instances(0)[1].pos).to_equal(8 * ar::bar());
		expect(ar::undo_depth()).to_equal(depth);
		expect(refusal_of(
		           deluge::gui::shell_host::arrangement_edits().shift_time(0, kMaxSequenceLength - 13 * ar::bar())))
		    .to_equal(-1);
	});

	it("clears the arrangement, and one undo brings every instance back under its id", _ {
		ArrangerRig rig;
		const auto before = ar::instances(0);
		deluge::gui::shell_host::arrangement_edits().clear_arrangement();
		expect(ar::instances(0).empty()).to_be_true();
		deluge::gui::shell_host::transport_actions().undo(false);
		const auto back = ar::instances(0);
		expect(back.size()).to_equal(before.size());
		expect(std::to_underlying(back[1].id)).to_equal(std::to_underlying(before[1].id));
	});
	it("inserting arranger time undoes the song's lanes exactly", _ {
		ArrangerRig rig;
		const std::optional<deluge::bridge::LaneTarget> lane = song_volume();
		expect(lane.has_value()).to_equal(true);
		if (!lane) {
			return;
		}
		set_nodes(*lane, {{0, 0, false}, {4 * ar::bar(), 1 << 28, true}, {6 * ar::bar(), 1 << 26, false},
		                  {10 * ar::bar(), 3 << 27, true}});
		const std::vector<int64_t> before = nodes_of(*lane);
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().shift_time(3 * ar::bar(), ar::bar())))
		    .to_equal(-1);
		const std::vector<int64_t> after = nodes_of(*lane);
		expect(after).not_().to_equal(before);
		expect(undo()).to_equal(true);
		expect(nodes_of(*lane)).to_equal(before);
		expect(redo()).to_equal(true);
		expect(nodes_of(*lane)).to_equal(after);
	});

	it("deleting arranger time over ramps and holds undoes exactly", _ {
		ArrangerRig rig;
		const std::optional<deluge::bridge::LaneTarget> lane = song_volume();
		expect(lane.has_value()).to_equal(true);
		if (!lane) {
			return;
		}
		set_nodes(*lane, {{0, 0, false}, {4 * ar::bar(), 1 << 28, true}, {6 * ar::bar(), 1 << 26, false},
		                  {10 * ar::bar(), 3 << 27, true}});
		const std::vector<int64_t> before = nodes_of(*lane);
		// Through the ramp to the node at its far edge, then through the ramp short of it
		for (const int32_t bars : {2, 1}) {
			expect(refusal_of(
			           deluge::gui::shell_host::arrangement_edits().shift_time(2 * ar::bar(), -bars * ar::bar())))
			    .to_equal(-1);
			const std::vector<int64_t> after = nodes_of(*lane);
			expect(after).not_().to_equal(before);
			expect(undo()).to_equal(true);
			expect(nodes_of(*lane)).to_equal(before);
			expect(redo()).to_equal(true);
			expect(nodes_of(*lane)).to_equal(after);
			expect(undo()).to_equal(true);
		}
	});

	it("refuses the undo of an arranger time edit whose song lane changed behind its record, and leaves the lane", _ {
		ArrangerRig rig;
		const std::optional<deluge::bridge::LaneTarget> lane = song_volume();
		expect(lane.has_value()).to_equal(true);
		if (!lane) {
			return;
		}
		set_nodes(*lane, {{0, 0, false}, {4 * ar::bar(), 1 << 28, true}});
		for (const int32_t amount : {ar::bar(), -ar::bar()}) {
			expect(refusal_of(deluge::gui::shell_host::arrangement_edits().shift_time(2 * ar::bar(), amount)))
			    .to_equal(-1);
			{
				// A write the history holds no record of, as a slip would make it
				const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Runtime};
				std::ignore = deluge::bridge::doc_of(*lane)->write_nodes().insertSorted(amount > 0 ? 7 : 9);
			}
			const std::vector<int64_t> changed = nodes_of(*lane);
			expect(undo()).to_equal(false);
			expect(nodes_of(*lane)).to_equal(changed);
			actionLogger.deleteAllLogs();
		}
	});
});
// clang-format on

DELUGE_SPEC(arrangement_edits_spec, arrangement_edits)
