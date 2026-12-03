/// @file
/// @brief The host's `LaunchActions`: the session playback mode's launch, solo, record-arm and section actions, which
///        legacy's session, arranger and clip views' status and section pads reach here too, so each has one copy;
///        and an arrangement track's mute, solo and record arm, which the arranger's own status pads reach here.

#include "gui/ui/shell_host/shell_host.h"

#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/ui/shell_host/clip_lookup.h"
#include "gui/ui/shell_host/instance_lookup.h"
#include "hid/display/display.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/edits/edit.h"
#include "model/edits/set_clip_launch_style.h"
#include "model/edits/set_clip_section.h"
#include "model/edits/setting_edit.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/topology/instance_list.h"
#include "model/topology/render_instances.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "ui/scenes/bind/ports/launch_actions.h"

#include <algorithm>
#include <array>
#include <optional>

namespace deluge::gui::shell_host {

namespace {

/// @brief Whether the song records to the arrangement, which refuses a section change (legacy's popup).
bool refused_while_recording_arrangement() {
	if (playbackHandler.recording != RecordingMode::ARRANGEMENT) {
		return false;
	}
	display->displayPopup(l10n::get(l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
	return true;
}

class HostLaunchActions final : public ui::scenes::bind::LaunchActions {
public:
	void toggle(project::ClipAddress address, bool immediate) override {
		if (::Clip* clip = clip_at(address)) {
			session.toggleClipStatus(clip, nullptr, immediate, kInternalButtonPressLatency);
		}
	}

	void solo(project::ClipAddress address, bool immediate) override {
		if (::Clip* clip = clip_at(address)) {
			session.soloClipAction(clip, immediate, kInternalButtonPressLatency);
		}
	}

	void toggle_record_arm(project::ClipAddress address) override {
		if (::Clip* clip = clip_at(address)) {
			clip->armedForRecording = !clip->armedForRecording;
		}
	}

	bool arming_view_press(project::ClipAddress address) override {
		::Clip* clip = clip_at(address);
		if (clip == nullptr) {
			return false;
		}
		if (!clip->armedForRecording) {
			clip->armedForRecording = true;
			if (clip->type == ClipType::AUDIO) {
				edits::audioClipSettingFor(*static_cast<AudioClip*>(clip), "overdubsShouldCloneAudioTrack",
				                           serialization::Value::makeNumber(0));
				currentSong->defaultAudioClipOverdubOutputCloning = 0;
			}
			return true;
		}
		if (clip->type == ClipType::AUDIO && !static_cast<AudioClip*>(clip)->overdubsShouldCloneOutput) {
			edits::audioClipSettingFor(*static_cast<AudioClip*>(clip), "overdubsShouldCloneAudioTrack",
			                           serialization::Value::makeNumber(1));
			currentSong->defaultAudioClipOverdubOutputCloning = 1;
			return false;
		}
		clip->armedForRecording = false;
		return true;
	}

	void arm_section(uint8_t section) override { session.armSection(section, kInternalButtonPressLatency); }

	void start_section(uint8_t section, bool immediate) override {
		if (!immediate) {
			arm_section(section);
			return;
		}
		currentSong->turnSoloingIntoJustPlaying(currentSong->project.arrangement.sections[section].num_repetitions
		                                        > -1);
		for (::Clip* clip : currentSong->live.clips.session_clips) {
			if ((clip->section() == section) != clip->activeIfNoSolo) {
				session.toggleClipStatus(clip, nullptr, true, kInternalButtonPressLatency);
			}
			else {
				clip->armState = ArmState::OFF;
			}
		}
		session.launchSchedulingMightNeedCancelling();
	}

	void cycle_clip_section(project::ClipAddress address) override {
		::Clip* clip = clip_at(address);
		if (clip == nullptr || refused_while_recording_arrangement()) {
			return;
		}
		actionLogger.deleteAllLogs();
		// The sections in use (this clip's own aside), and the first unused one, are where the clip may go next.
		std::array<bool, kMaxNumSections> used{};
		for (::Clip* other : currentSong->live.clips.session_clips) {
			if (other != clip && other->section() < kMaxNumSections) {
				used[other->section()] = true;
			}
		}
		if (auto first_free = std::ranges::find(used, false); first_free != used.end()) {
			*first_free = true;
		}
		uint8_t next = clip->section();
		do {
			next = next + 1 == kMaxNumSections ? 0 : next + 1;
		} while (!used[next]);
		edits::Context ctx{*currentSong, currentSong->project};
		edits::SetClipSection edit{clip, next};
		edits::apply(ctx, edit);
	}

	void set_section_repeats(uint8_t section, int32_t repeats) override {
		currentSong->project.arrangement.sections[section].num_repetitions =
		    static_cast<int16_t>(std::clamp<int32_t>(repeats, -2, 9999));
	}

	void next_section_command(int8_t offset) override {
		if (!session.hasPlaybackActive()) {
			return;
		}
		if (session.launchEventAtSwungTickCount != 0) {
			session.numRepeatsTilLaunch =
			    static_cast<int16_t>(std::clamp<int32_t>(session.numRepeatsTilLaunch + offset, 1, 9999));
		}
		else if (offset > 0) {
			session.userWantsToArmNextSection(1);
		}
	}

	void cancel_arming() override {
		session.cancelAllArming();
		session.cancelAllLaunchScheduling();
		session.lastSectionArmed = 255;
	}

	void set_launch_style(project::ClipAddress address, project::LaunchStyle style) override {
		if (::Clip* clip = clip_at(address)) {
			edits::Context ctx{*currentSong, currentSong->project};
			edits::SetClipLaunchStyle edit{clip, style};
			edits::apply(ctx, edit);
		}
	}

	void loop_command(bool layering) override {
		playbackHandler.tryLoopCommand(layering ? GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING
		                                        : GlobalMIDICommand::LOOP);
	}

	void disarm(project::ClipAddress address) override {
		if (::Clip* clip = clip_at(address)) {
			clip->armState = ArmState::OFF;
		}
	}

	void switch_to_session() override { playbackHandler.switchToSession(); }

	void mute_in_arrangement(project::TrackId track) override { (void)mute_track_in_arrangement(track); }
	void solo_in_arrangement(project::TrackId track) override { (void)solo_track_in_arrangement(track); }
	void arm_track(project::TrackId track) override { shell_host::arm_track(track); }
};

/// @brief @p output plays again in the arrangement, now: the instance under the playhead resumes from where the
///        render's tick has reached, unless the track is recording into the arrangement.
void output_activated(::Output& output) {
	if (output.recordingInArrangement) {
		return;
	}
	// Where the render's tick has reached and the clip's move to it, with the render held off between them
	playback::MoveSection section{"shell_host::output_activated"};
	const int32_t live_pos = arrangement.getLivePos();
	const std::optional<model::InstanceView> instance =
	    instance_at(output, model::instances_of(*currentSong, output).first_at_or_after(live_pos + 1) - 1);
	if (instance && instance->pos + instance->length > live_pos) {
		arrangement.resumeClipInstancePlayback(*instance);
	}
	playbackHandler.expectEvent(); // in case the resume did not ask for it
}

/// @brief @p output falls silent in the arrangement: its auditioning ends, and while the arrangement plays its active
///        clip expects no further ticks and stops (unless the track is recording into the arrangement).
void output_deactivated(::Output& output) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	output.stopAnyAuditioning(setupModelStackWithSong(memory, currentSong));
	if (arrangement.hasPlaybackActive() && output.getActiveClip() != nullptr && !output.recordingInArrangement) {
		output.getActiveClip()->expectNoFurtherTicks(currentSong);
		output.getActiveClip()->activeIfNoSolo = false;
	}
}

/// @brief @p step run on every unmuted output but @p except, in the song's order.
void every_other_output(const ::Output& except, void (*step)(::Output&)) {
	for (::Output* other = currentSong->live.media.first_output; other != nullptr; other = other->next) {
		if (other != &except && !other->mutedInArrangementMode) {
			step(*other);
		}
	}
}

} // namespace

bool mute_track_in_arrangement(project::TrackId track) {
	::Output* const output = output_for(track);
	if (output == nullptr) {
		return false;
	}
	if (output->soloingInArrangementMode) {
		// Unsolo: it falls silent if others still solo or it is muted, and with no solo left the others resume
		// while the arrangement plays.
		output->setSoloingInArrangement(false);
		currentSong->reassessWhetherAnyOutputsSoloingInArrangement();
		const bool ended = !currentSong->anyOutputsSoloingInArrangement;
		if (currentSong->getAnyOutputsSoloingInArrangement() || output->mutedInArrangementMode) {
			output_deactivated(*output);
		}
		if (arrangement.hasPlaybackActive() && !currentSong->getAnyOutputsSoloingInArrangement()) {
			every_other_output(*output, output_activated);
		}
		return ended;
	}
	if (output->mutedInArrangementMode) {
		output->setMutedInArrangement(false);
		if (arrangement.hasPlaybackActive() && !currentSong->getAnyOutputsSoloingInArrangement()) {
			output_activated(*output);
		}
	}
	else {
		if (!currentSong->getAnyOutputsSoloingInArrangement()) {
			output_deactivated(*output);
		}
		output->setMutedInArrangement(true);
	}
	return false;
}

bool solo_track_in_arrangement(project::TrackId track) {
	::Output* const output = output_for(track);
	if (output == nullptr) {
		return false;
	}
	if (output->soloingInArrangementMode) {
		return mute_track_in_arrangement(track); // a soloing track's mute pad unsolos it, as this pad does
	}
	// It plays now if others were soloing (it was silent) or it was muted.
	if (arrangement.hasPlaybackActive()
	    && (currentSong->getAnyOutputsSoloingInArrangement() || output->mutedInArrangementMode)) {
		output_activated(*output);
	}
	// The first to solo silences every other unmuted track.
	if (!currentSong->getAnyOutputsSoloingInArrangement()) {
		every_other_output(*output, output_deactivated);
	}
	const bool began = !currentSong->anyOutputsSoloingInArrangement;
	currentSong->anyOutputsSoloingInArrangement = true;
	output->setSoloingInArrangement(true);
	return began;
}

void arm_track(project::TrackId track) {
	if (::Output* output = output_for(track)) {
		output->setArmedForRecording(!output->armedForRecording);
	}
}

ui::scenes::bind::LaunchActions& launch_actions() {
	static constinit HostLaunchActions actions;
	return actions;
}

} // namespace deluge::gui::shell_host
