/// @file
/// @brief The host's `ArrangementEdits`: the arrangement's instance edits on the current song by track and instance
///        id, each through the instance Edits and filed as one undo step as `main` files the arranger's gesture, with
///        the arrangement's playback told of every span an edit changes.

#include "gui/ui/shell_host/shell_host.h"

#include "gui/ui/shell_host/instance_lookup.h"

#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "gui/views/view.h"
#include "hid/display/display.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence_arranger_params_time_inserted.h"
#include "model/edits/clip_edits.h"
#include "model/edits/instance_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/instance_list.h"
#include "model/topology/render_instances.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "storage/flash_storage.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"

#include <algorithm>
#include <expected>
#include <iterator>
#include <new>
#include <optional>

namespace deluge::gui::shell_host {

namespace {

namespace bind = deluge::ui::scenes::bind;
using bind::EditRefusal;
using model::InstanceView;

/// The step a held instance's resize, drag and section cycle record into: the hold's open one, or a new one.
constexpr edits::StepOpening kHeldInstanceStep{.type = ActionType::CLIP_INSTANCE_EDIT,
                                               .addition = ActionAddition::ALLOWED};

/// @return The refusal for an edit that failed with @p error, after its error is shown.
[[nodiscard]] std::unexpected<EditRefusal> refuse_error(Error error) {
	display->displayError(error);
	return std::unexpected{error == Error::INSUFFICIENT_RAM ? EditRefusal::InsufficientRam : EditRefusal::NothingThere};
}

/// @return The instance after @p id on @p output, or nullopt for the last.
[[nodiscard]] std::optional<InstanceView> instance_after(const ::Output& output, project::InstanceId id) {
	const std::optional<int32_t> at = model::instances_of(*currentSong, output).index_of(id);
	return at ? instance_at(output, *at + 1) : std::nullopt;
}

/// @return @p length cut short of @p next's start and of the arrangement's limit, for an instance at @p pos.
[[nodiscard]] int32_t room_from(int32_t pos, int32_t length, const std::optional<InstanceView>& next) {
	if (next) {
		length = std::min(length, next->pos - pos);
	}
	return std::min(length, kMaxSequenceLength - pos);
}

/// @return Whether an instance on @p output other than @p except plays @p clip.
[[nodiscard]] bool other_instances_of(const ::Output& output, const ::Clip& clip, project::InstanceId except) {
	for (const InstanceView other : model::instances_of(*currentSong, output)) {
		if (other.clip == &clip && other.id != except) {
			return true;
		}
	}
	return false;
}

/// @brief The song's automation shifted with time inserted (@p amount > 0) or deleted at @p from, its undo in
///        @p action (null: none).
void shift_song_automation(int32_t from, int32_t amount, Action* action) {
	ParamCollectionSummary* summary = currentSong->paramManager.getUnpatchedParamSetSummary();
	auto* params = static_cast<UnpatchedParamSet*>(summary->paramCollection);

	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithParamCollection* stack =
	    currentSong->setupModelStackWithSongAsTimelineCounter(memory)->addParamCollection(params, summary);

	if (amount >= 0) {
		// No action (it couldn't be allocated) means nothing to hang the consequence on: the insert isn't undoable then
		void* memory_for =
		    action != nullptr ? memory::alloc_sdram(sizeof(ConsequenceArrangerParamsTimeInserted)) : nullptr;
		if (memory_for != nullptr) {
			action->addConsequence(new (memory_for) ConsequenceArrangerParamsTimeInserted(from, amount));
		}
		else if (action != nullptr) {
			actionLogger.note_record_failed();
		}
		params->insertTime(stack, from, amount);
	}
	else {
		if (action != nullptr) {
			params->backUpAllAutomatedParamsToAction(action, stack);
		}
		params->deleteTime(stack, from, -amount);
	}
}

/// @brief Every track's instances moved by @p amount from @p from, as one run each; deleting time first removes the
///        instances it would move before @p from, then cuts the instance before the run where the run would overlap it.
void shift_instances(int32_t from, int32_t amount, Action* action) {
	edits::Context ctx{*currentSong, currentSong->project};
	for (::Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		const int32_t i = model::instances_of(*currentSong, *output).first_at_or_after(from);

		if (amount < 0) {
			// Each read again after the removal before it
			for (std::optional<InstanceView> going = instance_at(*output, i); going && going->pos + amount < from;
			     going = instance_at(*output, i)) {
				(void)edits::remove_instance_and_its_clip(ctx, *output, going->id, action);
			}
			// The previous instance's tail is cut only as far as the moved ones would overlap it; a tail they leave
			// room for stays
			const model::InstanceList instances = model::instances_of(*currentSong, *output);
			if (i > 0 && i < instances.size()) {
				const InstanceView previous = instances[i - 1];
				const int32_t max_length = instances[i].pos + amount - previous.pos;
				if (previous.length > max_length) {
					edits::ResizeInstance edit{track_of(*output), previous.id, max_length};
					(void)edits::apply(ctx, edit, action);
				}
			}
		}

		if (i < model::instances_of(*currentSong, *output).size()) {
			edits::ShiftInstances edit{track_of(*output), from, amount};
			(void)edits::apply(ctx, edit, action);
		}
	}
}

class HostArrangementEdits final : public bind::ArrangementEdits {
public:
	std::expected<project::InstanceId, EditRefusal>
	add_instance(bind::InstancePlace at, std::optional<project::ClipId> clip, int32_t length) override {
		::Output* const output = output_for(at.track);
		::Clip* const played = clip ? currentSong->clipForId(static_cast<uint32_t>(*clip)) : nullptr;
		if (output == nullptr || (clip && played == nullptr) || length < 1) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		const model::InstanceList instances = model::instances_of(*currentSong, *output);
		const int32_t next_at = instances.first_at_or_after(at.pos);
		if (const std::optional<InstanceView> before = instance_at(*output, next_at - 1);
		    before && before->pos + before->length > at.pos) {
			return std::unexpected{EditRefusal::Overlaps};
		}
		length = room_from(at.pos, length, instance_at(*output, next_at));
		if (length < 1) {
			return std::unexpected{EditRefusal::Overlaps};
		}

		edits::Context ctx{*currentSong, currentSong->project};
		edits::AddInstance edit{at.track, {.clip = clip, .pos = at.pos, .length = length}};
		const Error error =
		    edits::apply(ctx, edit, {.type = ActionType::CLIP_INSTANCE_EDIT, .addition = ActionAddition::NOT_ALLOWED});
		const std::optional<InstanceView> added = error == Error::NONE && edit.added()
		                                              ? model::instance_view(*currentSong, *output, *edit.added())
		                                              : std::nullopt;
		if (!added) {
			return refuse_error(error != Error::NONE ? error : Error::BUG);
		}
		arrangement.rowEdited(output, added->pos, added->pos + added->length, nullptr, &*added);
		return added->id;
	}

	std::expected<void, EditRefusal> remove_instance(project::TrackId track, project::InstanceId id) override {
		::Output* const output = output_for(track);
		const std::optional<InstanceView> instance =
		    output != nullptr ? model::instance_view(*currentSong, *output, id) : std::nullopt;
		if (!instance) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		arrangement.rowEdited(output, instance->pos, instance->pos + instance->length, instance->clip, nullptr);
		Action* const action = actionLogger.getNewAction(ActionType::CLIP_INSTANCE_EDIT, ActionAddition::NOT_ALLOWED);
		edits::Context ctx{*currentSong, currentSong->project};
		if (edits::remove_instance_and_its_clip(ctx, *output, id, action) != Error::NONE) {
			return std::unexpected{EditRefusal::NothingThere}; // nothing changed, and the gesture shows nothing
		}
		return {};
	}

	std::expected<void, EditRefusal> resize_instance(project::TrackId track, project::InstanceId id,
	                                                 int32_t length) override {
		::Output* const output = output_for(track);
		const std::optional<InstanceView> instance =
		    output != nullptr ? model::instance_view(*currentSong, *output, id) : std::nullopt;
		if (!instance || length < 1) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		const int32_t old_length = instance->length;
		edits::Context ctx{*currentSong, currentSong->project};
		if (length < old_length) {
			if (instance->clip != nullptr) {
				arrangement.rowEdited(output, instance->pos + length, instance->pos + old_length, instance->clip,
				                      nullptr);
			}
			edits::ResizeInstance edit{track, id, length};
			(void)edits::apply(ctx, edit, kHeldInstanceStep);
			return {};
		}
		length = room_from(instance->pos, length, instance_after(*output, id));
		if (length <= old_length) {
			return {};
		}
		edits::ResizeInstance edit{track, id, length};
		(void)edits::apply(ctx, edit, kHeldInstanceStep);
		if (const std::optional<InstanceView> resized = model::instance_view(*currentSong, *output, id)) {
			arrangement.rowEdited(output, resized->pos + old_length, resized->pos + resized->length, nullptr,
			                      &*resized);
		}
		return {};
	}

	std::expected<void, EditRefusal> move_instance(project::TrackId track, project::InstanceId id,
	                                               bind::InstancePlace to) override {
		::Output* const from = output_for(track);
		::Output* const into = output_for(to.track);
		const std::optional<InstanceView> instance =
		    from != nullptr ? model::instance_view(*currentSong, *from, id) : std::nullopt;
		if (!instance || into == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		::Clip* const clip = instance->clip;
		const bool same_track = into == from;
		if (same_track && to.pos == instance->pos) {
			return {};
		}
		if (!same_track && clip != nullptr) {
			if (into->type != OutputType::AUDIO || from->type != OutputType::AUDIO) {
				return std::unexpected{EditRefusal::NotAudio};
			}
			// An active session clip holds the target track; a recording clip's track feeds it; instances left behind
			// would play a clip of another track
			if (currentSong->doesOutputHaveActiveClipInSession(into) || clip->getCurrentlyRecordingLinearly()
			    || other_instances_of(*from, *clip, id)) {
				return std::unexpected{EditRefusal::Overlaps};
			}
		}
		const int32_t length = instance->length;
		if (to.pos < 0 || to.pos > kMaxSequenceLength - length) {
			return std::unexpected{EditRefusal::Overlaps};
		}
		// The instances either side of the new place, the moved one itself not counted
		const auto is_self = [&](const std::optional<InstanceView>& other) {
			return other && same_track && other->id == id;
		};
		const int32_t i_prev = model::instances_of(*currentSong, *into).first_at_or_after(to.pos) - 1;
		const std::optional<InstanceView> previous = instance_at(*into, i_prev);
		if (previous && !is_self(previous)) {
			if (into->recordingInArrangement ? to.pos <= arrangement.getLivePos()
			                                 : previous->pos + previous->length > to.pos) {
				return std::unexpected{EditRefusal::Overlaps};
			}
		}
		const std::optional<InstanceView> next = instance_at(*into, i_prev + 1);
		if (next && !is_self(next) && next->pos < to.pos + length) {
			return std::unexpected{EditRefusal::Overlaps};
		}

		if (clip != nullptr) {
			arrangement.rowEdited(from, instance->pos, instance->pos + length, clip, nullptr);
		}
		std::optional<InstanceView> moved;
		{
			// One move, in its row or to another, the instance keeping its id; a clip changing track goes with it in
			// the same step, so undo puts both back. The render sees the instance and its clip on the same track,
			// before both Edits or after
			AudioEngine::AudioTickHold hold;
			edits::Context ctx{*currentSong, currentSong->project};
			edits::MoveInstance edit{track, id, to.track, to.pos};
			(void)edits::apply(ctx, edit, kHeldInstanceStep);
			moved = model::instance_view(*currentSong, *into, id);
			if (!moved) {
				return std::unexpected{EditRefusal::NothingThere}; // the move changed nothing
			}
			if (clip != nullptr && !same_track) {
				edits::SetClipTrack to_track{project::ClipId{clip->id()}, to.track};
				if (edits::apply(ctx, to_track, kHeldInstanceStep) != Error::NONE) {
					// The checks above make this a record bug: the instance goes back, and the place is refused
					edits::MoveInstance back{to.track, id, track, instance->pos};
					(void)edits::apply(ctx, back, kHeldInstanceStep);
					if (const std::optional<InstanceView> restored = model::instance_view(*currentSong, *from, id)) {
						arrangement.rowEdited(from, instance->pos, instance->pos + length, nullptr, &*restored);
					}
					return std::unexpected{EditRefusal::Overlaps};
				}
			}
		}
		if (clip != nullptr) {
			arrangement.rowEdited(into, moved->pos, moved->pos + length, nullptr, &*moved);
		}
		return {};
	}

	std::expected<void, EditRefusal> set_instance_clip(project::TrackId track, project::InstanceId id,
	                                                   std::optional<project::ClipId> clip) override {
		::Output* const output = output_for(track);
		const std::optional<InstanceView> instance =
		    output != nullptr ? model::instance_view(*currentSong, *output, id) : std::nullopt;
		::Clip* const played = clip ? currentSong->clipForId(static_cast<uint32_t>(*clip)) : nullptr;
		if (!instance || (clip && played == nullptr)
		    || (instance->clip != nullptr && instance->clip->isArrangementOnlyClip())) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		if (played == instance->clip) {
			return {};
		}
		if (instance->clip != nullptr) {
			arrangement.rowEdited(output, instance->pos, instance->pos + instance->length, instance->clip, nullptr);
		}
		const int32_t length = room_from(instance->pos, played != nullptr ? played->loopLength() : instance->length,
		                                 instance_after(*output, id));
		edits::Context ctx{*currentSong, currentSong->project};
		edits::SetInstanceClip edit{track, id, clip, length};
		(void)edits::apply(ctx, edit, kHeldInstanceStep);
		if (const std::optional<InstanceView> set = model::instance_view(*currentSong, *output, id)) {
			arrangement.rowEdited(output, set->pos, set->pos + set->length, nullptr, &*set);
		}
		return {};
	}

	std::expected<project::ClipId, EditRefusal> clone_to_white(project::TrackId track,
	                                                           project::InstanceId id) override {
		::Output* const output = output_for(track);
		const std::optional<InstanceView> instance =
		    output != nullptr ? model::instance_view(*currentSong, *output, id) : std::nullopt;
		::Clip* const old_clip = instance ? instance->clip : nullptr;
		if (old_clip == nullptr || old_clip->isArrangementOnlyClip() || old_clip->getCurrentlyRecordingLinearly()) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		// One undo step: the clone handed in, then the instance pointed at it
		Action* step = nullptr;
		const Error error =
		    arrangement.doUniqueCloneOnClipInstance(*output, id, instance->length, true, &step,
		                                            edits::StepOpening{.type = ActionType::CLIP_INSTANCE_EDIT,
		                                                               .addition = ActionAddition::NOT_ALLOWED,
		                                                               .break_history_without_step = true});
		if (error != Error::NONE) {
			return refuse_error(error);
		}
		const std::optional<InstanceView> cloned = model::instance_view(*currentSong, *output, id);
		if (!cloned || cloned->clip == nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		return project::ClipId{cloned->clip->id()};
	}

	std::expected<project::ClipId, EditRefusal> give_clip(project::TrackId track, project::InstanceId id) override {
		::Output* const output = output_for(track);
		const std::optional<InstanceView> instance =
		    output != nullptr ? model::instance_view(*currentSong, *output, id) : std::nullopt;
		if (!instance || instance->clip != nullptr) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		const bool audio = output->type == OutputType::AUDIO;
		void* const memory = memory::alloc_fast(audio ? sizeof(AudioClip) : sizeof(InstrumentClip));
		if (memory == nullptr) {
			return refuse_error(Error::INSUFFICIENT_RAM);
		}
		::Clip* const made = audio ? static_cast<::Clip*>(new (memory) AudioClip(*currentSong))
		                           : static_cast<::Clip*>(new (memory) InstrumentClip(*currentSong));
		made->setLoopLength(instance->length);
		made->setSection(255);
		made->activeIfNoSolo = false; // an arrangement-only clip is always made inactive

		alignas(ModelStackWithAutoParam) char stack_memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(stack_memory, currentSong, made);
		const Error set_error = audio ? static_cast<AudioClip*>(made)->setOutput(stack, output)
		                              : static_cast<InstrumentClip*>(made)->setInstrument(
		                                    static_cast<Instrument*>(output), currentSong, nullptr);
		if (set_error != Error::NONE) {
			made->~Clip();
			delugeDealloc(memory);
			return refuse_error(set_error);
		}
		if (!audio) {
			static_cast<Instrument*>(output)->setupPatching(stack);
			static_cast<InstrumentClip*>(made)->setupAsNewKitClipIfNecessary(stack);
		}
		// The track's active clip, if it had none: soon after setInstrument, in case this is its first clip and it
		// just took the backed-up param manager, which it might look for again if the audio routine ran meanwhile
		if (output->getActiveClip() == nullptr) {
			output->setActiveClip(stack);
		}

		// One undo step: the clip handed to the model under its id, then the instance pointed at it
		edits::Context ctx{*currentSong, currentSong->project};
		Action* action = nullptr;
		const std::expected<project::ClipId, Error> handed =
		    edits::hand_in(ctx, *made, model::ClipList::ARRANGEMENT_ONLY, 0,
		                   edits::StepOpening{.type = ActionType::CLIP_INSTANCE_EDIT,
		                                      .addition = ActionAddition::NOT_ALLOWED,
		                                      .break_history_without_step = true},
		                   &action);
		if (!handed) {
			return refuse_error(handed.error());
		}
		edits::SetInstanceClip edit{track, id, *handed, instance->length};
		if (const Error error = edits::apply(ctx, edit, action); error != Error::NONE) {
			actionLogger.note_record_failed(); // the clip is in, its instance not: older steps must not replay onto it
			return refuse_error(error);
		}
		if (const std::optional<InstanceView> given = model::instance_view(*currentSong, *output, id)) {
			arrangement.rowEdited(output, given->pos, given->pos + given->length, nullptr, &*given);
		}
		return *handed;
	}

	std::expected<project::ClipAddress, EditRefusal> move_to_session(project::TrackId track, project::InstanceId id,
	                                                                 uint8_t row) override {
		::Output* const output = output_for(track);
		const std::optional<InstanceView> instance =
		    output != nullptr ? model::instance_view(*currentSong, *output, id) : std::nullopt;
		if (!instance) {
			return std::unexpected{EditRefusal::NothingThere};
		}
		::Clip* const clip = instance->clip;
		if (clip == nullptr) {
			display->displayPopup(
			    l10n::get(l10n::String::STRING_FOR_EMPTY_CLIP_INSTANCES_CANT_BE_MOVED_TO_THE_SESSION));
			return std::unexpected{EditRefusal::NothingThere};
		}
		auto& view = currentSong->persistentView;
		const auto& session_clips = currentSong->live.clips.session_clips;
		if (!clip->isArrangementOnlyClip()) {
			view.songViewYScroll = session_clips.getIndexForClip(clip) - row; // already in the session: shown there
			return project::ClipAddress{.clip_id = clip->id()};
		}
		int32_t index = view.songViewYScroll + row;
		if (index < 0) {
			view.songViewYScroll -= index;
			index = 0;
		}
		else if (index > std::ssize(session_clips)) {
			view.songViewYScroll -= index - std::ssize(session_clips);
			index = static_cast<int32_t>(std::ssize(session_clips));
		}
		edits::Context ctx{*currentSong, currentSong->project};
		const auto section = static_cast<uint8_t>(currentSong->getLowestSectionWithNoSessionClipForOutput(output));
		edits::ClipToSession move{project::ClipId{clip->id()}, index, section};
		const Error error = edits::apply(ctx, move,
		                                 edits::StepOpening{.type = ActionType::CLIP_EDIT,
		                                                    .addition = ActionAddition::NOT_ALLOWED,
		                                                    .break_history_without_step = true});
		if (error != Error::NONE) {
			return refuse_error(error);
		}
		return project::ClipAddress{.clip_id = clip->id()};
	}

	std::expected<void, EditRefusal> shift_time(int32_t from, int32_t amount) override {
		if (amount >= 0 && arrangement_rows().length() > kMaxSequenceLength - amount) {
			return std::unexpected{EditRefusal::BreachesMaxLength};
		}
		const ActionType type =
		    amount >= 0 ? ActionType::ARRANGEMENT_TIME_EXPAND : ActionType::ARRANGEMENT_TIME_CONTRACT;
		const auto& view = currentSong->persistentView;
		Action* action = actionLogger.getNewAction(type, ActionAddition::ALLOWED);
		// A turn joins the open step only while the arrangement is scrolled and zoomed as when the step began
		if (action != nullptr
		    && (action->xScrollArranger[BEFORE] != view.xScroll[NAVIGATION_ARRANGEMENT]
		        || action->xZoomArranger[BEFORE] != view.xZoom[NAVIGATION_ARRANGEMENT])) {
			action = actionLogger.getNewAction(type, ActionAddition::NOT_ALLOWED);
		}
		shift_song_automation(from, amount, action);
		shift_instances(from, amount, action);
		return {};
	}

	void clear_arrangement() override {
		if (arrangement.hasPlaybackActive()) {
			playbackHandler.endPlayback();
		}
		Action* const action = actionLogger.getNewAction(ActionType::ARRANGEMENT_CLEAR, ActionAddition::NOT_ALLOWED);

		// With this setting on, automation is cleared only in the automation view
		if (!FlashStorage::automationClear) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithThreeMainThings* stack = currentSong->setupModelStackWithSongAsTimelineCounter(memory);
			currentSong->paramManager.deleteAllAutomation(action, stack);
		}

		// One structural operation: the render's lanes and topology are published once, after the whole clear
		modulation::LaneOperation operation;

		// One instance at a time, last first: a clip's deletion has its track pick another active clip, so no
		// instance may outlive its clip for a moment
		edits::Context ctx{*currentSong, currentSong->project};
		for (::Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
			for (int32_t i = model::instances_of(*currentSong, *output).size() - 1; i >= 0; i--) {
				(void)edits::remove_instance_and_its_clip(ctx, *output,
				                                          model::instances_of(*currentSong, *output)[i].id, action);
			}
		}
	}

	void focus_instance(project::TrackId track, project::InstanceId id) override {
		::Output* const output = output_for(track);
		const std::optional<InstanceView> instance =
		    output != nullptr ? model::instance_view(*currentSong, *output, id) : std::nullopt;
		if (!instance) {
			return;
		}
		if (instance->clip != nullptr) {
			currentSong->setCurrentClip(instance->clip);
		}
		// After the clip is current, so MIDI follow's feedback names the instance's clip
		view.setActiveModControllableTimelineCounter(instance->clip);
	}

	void end_hold() override { actionLogger.closeAction(ActionType::CLIP_INSTANCE_EDIT); }

	void select_turn_while_playing(int8_t offset) override {
		if (!playbackHandler.playbackState) {
			return;
		}
		if (currentPlaybackMode == &session) {
			if (session.launchEventAtSwungTickCount && session.switchToArrangementAtLaunchEvent) {
				sessionEditNumRepeatsTilLaunch(offset);
			}
		}
		else if (offset < 0 && playbackHandler.stopOutputRecordingAtLoopEnd) {
			playbackHandler.stopOutputRecordingAtLoopEnd = false;
			renderUIsForOled(); // the screen's resampling notice goes
		}
	}
};

} // namespace

bind::ArrangementEdits& arrangement_edits() {
	static constinit HostArrangementEdits edits;
	return edits;
}

} // namespace deluge::gui::shell_host
