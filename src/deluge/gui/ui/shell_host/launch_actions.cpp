/// @file
/// @brief The host's `LaunchActions`: the session playback mode's launch, solo, record-arm and section actions, which
///        legacy's session, arranger and clip views' status and section pads reach here too, so each has one copy;
///        and an arrangement track's mute, solo and record arm, which the arranger's own status pads reach here.

#include "gui/ui/shell_host/launch_actions.h"
#include "gui/ui/shell_host/arrangement_rows.h"
#include "gui/ui/shell_host/shell_host.h"
#include "model/clip/clip_array.h"
#include "model/edits/reversible_edit.h"
#include "modulation/action/action_type.h"
#include "playback/mode/launch_command.h"
#include "project/clip_address.h"
#include "project/lane_write_scope.h"

#include "definitions_cxx.hpp"
#include "gui/l10n/strings.h" // IWYU pragma: keep — it names String enumerators; notify.h declares the enum opaquely
#include "gui/ui/shell_host/clip_lookup.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/edits/edit.h"
#include "model/edits/set_clip_launch_style.h"
#include "model/edits/set_clip_section.h"
#include "model/edits/setting_edit.h"
#include "model/output.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "project/launch_style.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/launch_actions.h"
#include "util/notify.h"

#include "model/edits/reversible_edit.h"
#include "modulation/action/action_type.h"
#include "project/arrangement.h"
#include "project/clip_address.h"
#include "project/topology/ids.h"
#include "serialization/value.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace deluge::gui::shell_host {

namespace {

/// @brief Whether the song records to the arrangement, which refuses a section change (legacy's popup).
bool refused_while_recording_arrangement() {
	if (playbackHandler.recording != RecordingMode::ARRANGEMENT) {
		return false;
	}
	(void)deluge::base::notify::notice_popup(l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT, 0, false);
	return true;
}

using playback::LaunchCommand;

class HostLaunchActions final : public ui::scenes::bind::LaunchActions {
public:
	void toggle(project::ClipAddress address, bool immediate) override {
		session.apply({.kind = LaunchCommand::Kind::TOGGLE,
		               .clip = project::ClipId{address.clip_id},
		               .immediate = immediate,
		               .button_latency = kInternalButtonPressLatency});
	}

	void solo(project::ClipAddress address, bool immediate) override {
		session.apply({.kind = LaunchCommand::Kind::SOLO,
		               .clip = project::ClipId{address.clip_id},
		               .immediate = immediate,
		               .button_latency = kInternalButtonPressLatency});
	}

	void toggle_record_arm(project::ClipAddress address) override {
		if (const ::Clip* clip = clip_at(address)) {
			session.apply({.kind = LaunchCommand::Kind::SET_RECORD_ARM,
			               .clip = project::ClipId{address.clip_id},
			               .armed = !clip->armedForRecording});
		}
	}

	bool arming_view_press(project::ClipAddress address) override {
		::Clip* clip = clip_at(address);
		if (clip == nullptr) {
			return false;
		}
		const auto set_armed = [&](bool armed) {
			session.apply({.kind = LaunchCommand::Kind::SET_RECORD_ARM,
			               .clip = project::ClipId{address.clip_id},
			               .armed = armed});
		};
		if (!clip->armedForRecording) {
			set_armed(true);
			if (clip->type == ClipType::AUDIO) {
				edits::audioClipSettingFor(*static_cast<AudioClip*>(clip), "overdubsShouldCloneAudioTrack",
				                           serialization::Value::make_integer(0));
				currentSong->defaultAudioClipOverdubOutputCloning = 0;
			}
			return true;
		}
		if (clip->type == ClipType::AUDIO && !static_cast<AudioClip*>(clip)->overdubsShouldCloneOutput) {
			edits::audioClipSettingFor(*static_cast<AudioClip*>(clip), "overdubsShouldCloneAudioTrack",
			                           serialization::Value::make_integer(1));
			currentSong->defaultAudioClipOverdubOutputCloning = 1;
			return false;
		}
		set_armed(false);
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
		ClipArray& clips = currentSong->live.clips.session_clips;
		for (int32_t i = 0; i < std::ssize(clips); i++) {
			::Clip* clip = clips[i];
			const bool toggles = (clip->section() == section) != clip->activeIfNoSolo;
			session.apply({.kind = toggles ? LaunchCommand::Kind::TOGGLE : LaunchCommand::Kind::DISARM,
			               .clip = project::ClipId{clip->id()},
			               .immediate = true,
			               .button_latency = kInternalButtonPressLatency});
			// A launch can take a pending overdub out of the list, this clip too: go on after it, wherever it is now
			const int32_t at = clips.getIndexForClip(clip);
			i = at >= 0 ? at : i - 1;
		}
		session.launchSchedulingMightNeedCancelling();
	}

	void cycle_clip_section(project::ClipAddress address) override {
		::Clip* clip = clip_at(address);
		if (clip == nullptr || refused_while_recording_arrangement()) {
			return;
		}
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
		edits::SetClipSection edit{address, next};
		(void)edits::apply(ctx, edit,
		                   edits::StepOpening{.type = ActionType::CLIP_EDIT,
		                                      .addition = ActionAddition::ALLOWED,
		                                      .join_same_scope_only = true});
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
		if (clip_at(address) != nullptr) {
			edits::Context ctx{*currentSong, currentSong->project};
			edits::SetClipLaunchStyle edit{address, style};
			// The clip-mode menu's: it follows the cursor, so a run of its moves on one clip is one step
			(void)edits::apply(ctx, edit,
			                   edits::StepOpening{.type = ActionType::CLIP_EDIT,
			                                      .addition = ActionAddition::ALLOWED,
			                                      .join_same_scope_only = true,
			                                      .from_menu = true});
		}
	}

	void loop_command(bool layering) override {
		playbackHandler.tryLoopCommand(layering ? GlobalMIDICommand::LOOP_CONTINUOUS_LAYERING
		                                        : GlobalMIDICommand::LOOP);
	}

	void disarm(project::ClipAddress address) override {
		session.apply({.kind = LaunchCommand::Kind::DISARM, .clip = project::ClipId{address.clip_id}});
	}

	void switch_to_session() override { playbackHandler.switchToSession(); }

	void mute_in_arrangement(project::TrackId track) override { (void)mute_track_in_arrangement(track); }
	void solo_in_arrangement(project::TrackId track) override { (void)solo_track_in_arrangement(track); }
	void arm_track(project::TrackId track) override { shell_host::arm_track(track); }
};

/// @brief @p step run on every unmuted output but @p except, in the song's order.
void every_other_output(const ::Output& except, void (Arrangement::*step)(::Output&)) {
	for (::Output* other = currentSong->live.media.first_output; other != nullptr; other = other->next) {
		if (other != &except && !other->mutedInArrangementMode) {
			(arrangement.*step)(*other);
		}
	}
}

/// A track's mute, solo or arm flag in its record: no step holds it, and the history stays, as no Edit records it yet.
void set_arrangement_flag(::Output& output, void (::Output::*set)(bool), bool on) {
	const deluge::project::DefaultWriteScope record_scope{deluge::project::LaneWrite::Runtime};
	(output.*set)(on);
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
		set_arrangement_flag(*output, &::Output::setSoloingInArrangement, false);
		currentSong->reassessWhetherAnyOutputsSoloingInArrangement();
		const bool ended = !currentSong->anyOutputsSoloingInArrangement;
		if (currentSong->getAnyOutputsSoloingInArrangement() || output->mutedInArrangementMode) {
			arrangement.silence_output(*output);
		}
		if (arrangement.hasPlaybackActive() && !currentSong->getAnyOutputsSoloingInArrangement()) {
			every_other_output(*output, &Arrangement::resume_output);
		}
		return ended;
	}
	if (output->mutedInArrangementMode) {
		set_arrangement_flag(*output, &::Output::setMutedInArrangement, false);
		if (arrangement.hasPlaybackActive() && !currentSong->getAnyOutputsSoloingInArrangement()) {
			arrangement.resume_output(*output);
		}
	}
	else {
		if (!currentSong->getAnyOutputsSoloingInArrangement()) {
			arrangement.silence_output(*output);
		}
		set_arrangement_flag(*output, &::Output::setMutedInArrangement, true);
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
		arrangement.resume_output(*output);
	}
	// The first to solo silences every other unmuted track.
	if (!currentSong->getAnyOutputsSoloingInArrangement()) {
		every_other_output(*output, &Arrangement::silence_output);
	}
	const bool began = !currentSong->anyOutputsSoloingInArrangement;
	currentSong->anyOutputsSoloingInArrangement = true;
	set_arrangement_flag(*output, &::Output::setSoloingInArrangement, true);
	return began;
}

void arm_track(project::TrackId track) {
	if (::Output* output = output_for(track)) {
		set_arrangement_flag(*output, &::Output::setArmedForRecording, !output->armedForRecording);
	}
}

ui::scenes::bind::LaunchActions& launch_actions() {
	static constinit HostLaunchActions actions;
	return actions;
}

} // namespace deluge::gui::shell_host
