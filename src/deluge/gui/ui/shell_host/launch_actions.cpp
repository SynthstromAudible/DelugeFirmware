/// @file
/// @brief The host's `LaunchActions`: the session playback mode's launch, solo, record-arm and section actions, which
///        legacy's session, arranger and clip views' status and section pads reach here too, so each has one copy.

#include "gui/ui/shell_host/shell_host.h"

#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "hid/display/display.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/edits/edit.h"
#include "model/edits/set_clip_launch_style.h"
#include "model/edits/set_clip_section.h"
#include "model/edits/setting_edit.h"
#include "model/song/song.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "ui/scenes/bind/ports/launch_actions.h"

#include <algorithm>
#include <array>

namespace deluge::gui::shell_host {

namespace {

::Clip* clip_for(project::ClipAddress address) {
	return currentSong != nullptr ? currentSong->clipForId(address.clip_id) : nullptr;
}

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
		if (::Clip* clip = clip_for(address)) {
			session.toggleClipStatus(clip, nullptr, immediate, kInternalButtonPressLatency);
		}
	}

	void solo(project::ClipAddress address, bool immediate) override {
		if (::Clip* clip = clip_for(address)) {
			session.soloClipAction(clip, immediate, kInternalButtonPressLatency);
		}
	}

	void toggle_record_arm(project::ClipAddress address) override {
		if (::Clip* clip = clip_for(address)) {
			clip->armedForRecording = !clip->armedForRecording;
		}
	}

	bool arming_view_press(project::ClipAddress address) override {
		::Clip* clip = clip_for(address);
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
		::Clip* clip = clip_for(address);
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
		if (::Clip* clip = clip_for(address)) {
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
		if (::Clip* clip = clip_for(address)) {
			clip->armState = ArmState::OFF;
		}
	}

	void switch_to_session() override { playbackHandler.switchToSession(); }
};

} // namespace

ui::scenes::bind::LaunchActions& launch_actions() {
	static constinit HostLaunchActions actions;
	return actions;
}

} // namespace deluge::gui::shell_host
